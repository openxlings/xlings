module xlings.core.xvm.bound_view;

import std;
import nlohmann.json;
import luban.platform;

namespace xlings::xvm {

namespace {

namespace fs = std::filesystem;

// "<name>@<version>" of a record's identity, its package part bare ("xim:app@1.0" -> "app").
std::string bare_package(std::string_view identity) {
    const auto at = identity.rfind('@');
    if (at != std::string_view::npos) identity = identity.substr(0, at);
    const auto colon = identity.find(':');
    return std::string(colon == std::string_view::npos ? identity : identity.substr(colon + 1));
}

std::string bare_name(std::string_view name) {
    const auto colon = name.find(':');
    return std::string(colon == std::string_view::npos ? name : name.substr(colon + 1));
}

bool is_program(const fs::directory_entry& entry) {
    std::error_code ec;
    const auto status = fs::status(entry.path(), ec);   // through a link: what a start would run
    if (ec || !fs::is_regular_file(status)) return false;
    if (luban::platform::on_windows()) {
        const auto ext = entry.path().extension().string();
        return ext == ".exe" || ext == ".cmd" || ext == ".bat" || ext == ".com";
    }
    return (status.permissions() & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec)) != fs::perms::none;
}

std::string hex_of(std::string_view text) {
    // FNV-1a: the name of a directory that persists, so not std::hash.
    std::uint64_t hash = 1469598103934665603ull;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    return std::format("{:016x}", hash);
}

}  // namespace

std::vector<fs::path>
bound_bin_dirs(const nlohmann::json& record, const std::map<std::string, std::string>& bindings) {
    std::vector<fs::path> out;
    if (!record.is_object() || !record.contains("package") || !record["package"].is_string()) return out;
    const auto dependent = bare_package(record["package"].get<std::string>());
    const auto deps = record.find("deps");
    if (deps == record.end() || !deps->is_array()) return out;
    for (const auto& dep : *deps) {
        if (!dep.is_object()) continue;
        auto kind = dep.value("bind", std::string("bound"));
        if (const auto it = bindings.find(dependent + "." + bare_name(dep.value("name", std::string()))); it != bindings.end())
            kind = it->second;
        if (kind != "bound") continue;
        // A dependency with libraries is linked: its payload is in the program's search path.
        if (const auto libs = dep.find("libdirs"); libs != dep.end() && libs->is_array() && !libs->empty()) continue;
        const auto dir = dep.value("install_dir", std::string());
        if (dir.empty()) continue;
        const auto bin = fs::path(dir) / "bin";
        std::error_code ec;
        if (fs::is_directory(bin, ec) && std::ranges::find(out, bin) == out.end()) out.push_back(bin);
    }
    return out;
}

std::optional<fs::path>
bound_view(const fs::path& home, const fs::path& payload, const std::map<std::string, std::string>& bindings) {
    std::error_code ec;
    const auto file = payload / ".xlings-resolution.json";
    if (!fs::is_regular_file(file, ec)) return std::nullopt;
    std::ifstream in(file);
    const auto record = nlohmann::json::parse(in, nullptr, false);
    const auto dirs = bound_bin_dirs(record, bindings);
    if (dirs.empty()) return std::nullopt;

    // The view is named for what it holds: the same bound versions, the same directory.
    std::string identity;
    for (const auto& dir : dirs) identity += dir.generic_string() + "\n";
    const auto view = home / "data" / "bound" / hex_of(identity);
    if (fs::is_regular_file(view / ".complete", ec)) return view / "bin";

    // Made beside it and renamed in, so a start that finds a directory finds a whole one.
    const auto staging = home / "data" / "bound" / (hex_of(identity) + ".making-" + std::to_string(luban::platform::get_pid()));
    fs::remove_all(staging, ec);
    fs::create_directories(staging / "bin", ec);
    if (ec) return std::nullopt;
    for (const auto& dir : dirs) {
        std::error_code walk;
        for (fs::directory_iterator it(dir, walk); !walk && it != fs::directory_iterator(); it.increment(walk)) {
            if (!is_program(*it)) continue;
            const auto name = it->path().filename();
            if (fs::exists(fs::symlink_status(staging / "bin" / name, ec))) continue;   // the first dependency has the name
            if (luban::platform::on_windows()) {
                // No link without a privilege: a hard link, else a copy.
                if (!luban::platform::place_file(it->path(), staging / "bin" / name)) { fs::remove_all(staging, ec); return std::nullopt; }
            } else {
                fs::create_symlink(it->path(), staging / "bin" / name, ec);
                if (ec) { fs::remove_all(staging, ec); return std::nullopt; }
            }
        }
    }
    std::ofstream(staging / ".complete") << identity;
    fs::rename(staging, view, ec);
    if (ec) {
        // Another start made it first: its directory is as whole as this one.
        fs::remove_all(staging, ec);
        if (!fs::is_regular_file(view / ".complete", ec)) return std::nullopt;
    }
    return view / "bin";
}

}  // namespace xlings::xvm
