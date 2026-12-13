module xlings.core.view.present;

import std;
import nlohmann.json;
import mcpplibs.xpkg;
import luban.platform;
import luban.subos.home_view;
import xlings.core.xim.payload;
import xlings.core.xim.index;
import xlings.core.semver;

namespace xlings::view::present {

namespace {

std::expected<nlohmann::json, std::string> read_json_(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(file, ec))) return nlohmann::json::object();
    auto text = luban::platform::read_file(file);
    if (!text) return std::unexpected(std::format("{} could not be read: {}", file.string(), text.error().message()));
    auto j = nlohmann::json::parse(*text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
        return std::unexpected(std::format("{} is not a JSON object", file.string()));
    return j;
}

fs::path content_dir_(const fs::path& scope_dir) { return scope_dir / "content"; }

// A payload's program: <payload>/bin/<name>, else <payload>/<name> (with the system's suffix).
std::optional<fs::path> program_in_(const fs::path& payload, std::string_view name) {
    std::error_code ec;
    for (const auto& dir : {payload / "bin", payload}) {
        for (const auto& file : {std::string(name), std::string(name) + std::string(luban::platform::exe_suffix())}) {
            const auto p = dir / file;
            if (fs::is_regular_file(p, ec)) return p;
        }
    }
    return std::nullopt;
}

}  // namespace

std::expected<std::string, std::string> presenter_of(const fs::path& home, std::string_view instance) {
    const auto file = luban::subos::HomeView{home}.instance_file(instance);
    auto j = read_json_(file);
    if (!j) return std::unexpected(j.error());
    const auto it = j->find("presenter");
    if (it == j->end()) return std::string(kOverlay);
    if (!it->is_string() || it->get<std::string>().empty())
        return std::unexpected(std::format("{}: `presenter` is not a presenter's name", file.string()));
    return it->get<std::string>();
}

std::expected<Command, std::string> command_of(const fs::path& home, std::string_view presenter,
                                               const fs::path& scope_dir) {
    // The installed packages' kept recipes, the newest version of each first: the first that
    // declares the presenter answers.
    const auto store = home / "data" / "xpkgs";
    std::error_code ec;
    std::vector<std::string> unreadable;
    for (fs::directory_iterator pkgs(store, ec), end; !ec && pkgs != end; pkgs.increment(ec)) {
        if (!pkgs->is_directory(ec)) continue;
        std::vector<fs::path> versions;
        for (fs::directory_iterator v(pkgs->path(), ec), vend; !ec && v != vend; v.increment(ec))
            if (v->is_directory(ec)) versions.push_back(v->path());
        ec.clear();
        std::ranges::sort(versions, [](const fs::path& a, const fs::path& b) {
            return xlings::semver::compare(a.filename().string(), b.filename().string()) > 0;
        });
        for (const auto& payload : versions) {
            auto kept = xlings::xim::kept_recipe(payload);
            if (!kept) { unreadable.push_back(kept.error()); continue; }
            if (!*kept) continue;
            auto pkg = xlings::xim::load_native_recipe(**kept, {});
            if (!pkg) { unreadable.push_back(pkg.error()); continue; }
            const auto it = pkg->presents.find(std::string(presenter));
            if (it == pkg->presents.end()) continue;
            const auto program = program_in_(payload, it->second.program);
            if (!program)
                return std::unexpected(std::format("{} declares the presenter '{}', and its program '{}' is not in {}",
                                                   pkgs->path().filename().string(), presenter, it->second.program,
                                                   payload.string()));
            Command c;
            c.package = std::format("{}@{}", pkgs->path().filename().string(), payload.filename().string());
            for (auto word : it->second.command) {
                for (auto [key, value] : {std::pair<std::string_view, std::string>{"${program}", program->string()},
                                          {"${scope}", scope_dir.string()}}) {
                    for (auto at = word.find(key); at != std::string::npos; at = word.find(key, at + value.size()))
                        word.replace(at, key.size(), value);
                }
                c.argv.push_back(std::move(word));
            }
            return c;
        }
    }
    std::string why = std::format("no installed package presents '{}'", presenter);
    if (!unreadable.empty()) why += std::format(" ({} recipe(s) could not be read: {})", unreadable.size(), unreadable.front());
    return std::unexpected(why);
}

int current(const fs::path& scope_dir) {
    const auto text = luban::platform::read_file(content_dir_(scope_dir) / "current");
    if (!text) return 0;
    try { return std::stoi(*text); } catch (...) { return 0; }
}

std::expected<int, std::string> present(const fs::path& scope_dir, const nlohmann::json& table,
                                        const Command& command) {
    const auto dir = content_dir_(scope_dir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return std::unexpected(std::format("{}: {}", dir.string(), ec.message()));
    const int number = current(scope_dir) + 1;
    auto generation = table;
    generation["schema"] = 1;
    generation["generation"] = number;
    const auto next = dir / "next.json";
    try {
        luban::platform::write_file_atomic(next.string(), generation.dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(std::format("generation {} could not be written: {}", number, e.what()));
    }
    const int rc = luban::platform::run_argv(command.argv);
    if (rc != 0) {
        fs::remove(next, ec);
        return std::unexpected(std::format("the presenter of {} ({}) failed (exit {}); generation {} stays in effect",
                                           scope_dir.string(), command.package, rc, number - 1));
    }
    fs::rename(next, dir / std::format("{}.json", number), ec);
    if (ec) return std::unexpected(std::format("generation {} could not be kept: {}", number, ec.message()));
    try {
        luban::platform::write_file_atomic((dir / "current").string(), std::format("{}\n", number));
    } catch (const std::exception& e) {
        return std::unexpected(std::format("generation {} could not be made current: {}", number, e.what()));
    }
    return number;
}

}  // namespace xlings::view::present
