module xlings.compat.companions;

import std;
import luban.platform;

// COMPAT(2026.12.5 -> drop in 2027.4): see companions.cppm for what each function serves.
namespace xlings::compat::companions::v2026_12 {

std::vector<std::string> beside_the_entry(const fs::path& bin_dir) {
    std::vector<std::string> out;
    std::error_code ec;
    const auto suffix = std::string(luban::platform::exe_suffix());
    for (fs::directory_iterator it(bin_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code sec;
        if (!it->is_regular_file(sec) && !fs::is_symlink(it->symlink_status(sec))) continue;
        auto name = it->path().filename().string();
        if (name == "xlings" + suffix || name.starts_with('.')) continue;
        out.push_back(std::move(name));
    }
    std::ranges::sort(out);
    return out;
}

std::expected<void, std::string> carry_into_domain(const fs::path& owner_bin, const fs::path& domain_bin) {
    std::error_code ec;
    for (const auto& name : beside_the_entry(owner_bin)) {
        const auto source = owner_bin / name, target = domain_bin / name;
        if (!fs::is_regular_file(source, ec)) continue;
        if (fs::is_regular_file(target, ec) && fs::file_size(source, ec) == fs::file_size(target, ec)
            && luban::platform::read_file_to_string(source.string()) == luban::platform::read_file_to_string(target.string()))
            continue;
        // Hidden while staged: a name that starts with a dot is not a program beside the entry.
        const auto staged = domain_bin / ("." + name + ".new");
        fs::remove(staged, ec);
        if (!fs::copy_file(source, staged, ec) || ec)
            return std::unexpected(std::format("cannot place {}: {}", target.string(), ec.message()));
        fs::permissions(staged, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                                | fs::perms::others_read | fs::perms::others_exec, ec);
        fs::rename(staged, target, ec);
        if (ec) {
            fs::remove(staged, ec);
            return std::unexpected(std::format("cannot place {}: {}", target.string(), ec.message()));
        }
    }
    return {};
}

bool is_older_presenter(std::string_view name) { return name == "luban"; }

std::vector<std::pair<std::string, fs::path>> stage0_programs(const fs::path& home, const fs::path& entry) {
    std::error_code ec;
    if (const auto init = home / "bin" / std::string(stage0); fs::exists(init, ec))
        return {{std::string(stage0), init}, {std::string(stage0_older_name), init}};
    return {{std::string(stage0_older_name), entry}};
}

bool place_boot_links(const fs::path& image_home, std::error_code& ec) {
    const bool have = fs::exists(image_home / "bin" / std::string(stage0));
    fs::create_symlink(have ? "../bin/" + std::string(stage0) : "../bin/xlings",
                       image_home / "boot" / std::string(stage0_older_name), ec);
    if (!ec && have)
        fs::create_symlink("../bin/" + std::string(stage0), image_home / "boot" / std::string(stage0), ec);
    return have;
}

bool boot_link_stale(const fs::path& home) {
    std::error_code ec;
    const auto link = home / "boot" / std::string(stage0_older_name);
    if (!fs::is_symlink(link, ec) || !fs::exists(home / "bin" / std::string(stage0), ec)) return false;
    return fs::read_symlink(link, ec).filename() != std::string(stage0);
}

std::expected<std::string, std::string> repoint_boot_link(const fs::path& home) {
    std::error_code ec;
    const auto link = home / "boot" / std::string(stage0_older_name);
    const auto staged = home / "boot" / ("." + std::string(stage0_older_name) + ".new");
    fs::remove(staged, ec);
    fs::create_symlink("../bin/" + std::string(stage0), staged, ec);
    if (!ec) fs::rename(staged, link, ec);
    if (ec) return std::unexpected(std::format("boot/{} could not be pointed at {}: {}", stage0_older_name, stage0, ec.message()));
    return std::format("boot/{} is {}", stage0_older_name, stage0);
}

std::optional<int> hand_to_stage0(int argc, char* argv[]) {
    if (argc < 1 || !argv[0] || fs::path(argv[0]).filename() != std::string(stage0_older_name)) return std::nullopt;
    const auto here = fs::path(argv[0]).parent_path();
    for (const auto& candidate : {here / std::string(stage0), here.parent_path() / "bin" / std::string(stage0)}) {
        std::error_code ec;
        // By path: /proc is not mounted yet.
        if (fs::exists(candidate, ec)) (void)luban::platform::handoff_exec(candidate, argc, argv);
    }
    std::println(std::cerr, "{}: stage-0 is {}, and there is none beside {}", stage0_older_name, stage0, argv[0]);
    return 1;
}

}  // namespace xlings::compat::companions::v2026_12
