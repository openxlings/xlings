module xlings.core.view.isolation;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.kit;
import luban.elfread;
import xlings.core.config;
import xlings.core.view.scope;

namespace xlings::view::isolation {

namespace {

std::string expand_(std::string value, const fs::path& subosDir, const fs::path& projectRoot) {
    const std::array<std::pair<std::string_view, std::string>, 4> placeholders{{
        {"${home}", luban::platform::get_home_dir()},
        {"${xlings_home}", Config::paths().homeDir.string()},
        {"${subosdir}", subosDir.string()},
        {"${projectdir}", projectRoot.string()},
    }};
    for (const auto& [key, with] : placeholders) {
        if (with.empty()) continue;
        for (auto at = value.find(key); at != std::string::npos; at = value.find(key, at + with.size()))
            value.replace(at, key.size(), with);
    }
    return value;
}

nlohmann::json paths_(const nlohmann::json& declared, const fs::path& dir, const fs::path& subosDir,
                      const fs::path& projectRoot) {
    auto out = nlohmann::json::array();
    if (!declared.is_array()) return out;
    for (const auto& entry : declared) {
        if (!entry.is_string()) continue;
        fs::path path = expand_(entry.get<std::string>(), subosDir, projectRoot);
        if (path.is_relative()) path = dir / path;
        out.push_back(path.lexically_normal().generic_string());
    }
    return out;
}

std::vector<fs::path> list_(const nlohmann::json& j, std::string_view key) {
    std::vector<fs::path> out;
    if (const auto it = j.find(std::string(key)); it != j.end() && it->is_array())
        for (const auto& entry : *it)
            if (entry.is_string()) out.emplace_back(entry.get<std::string>());
    return out;
}

}  // namespace

nlohmann::json resolve(const nlohmann::json& declared, const fs::path& dir, const fs::path& subosDir,
                       const fs::path& projectRoot) {
    if (!declared.is_object()) return nullptr;
    nlohmann::json out = nlohmann::json::object();
    out["network"] = declared.value("network", true);
    out["write"] = declared.contains("write") ? paths_(declared["write"], dir, subosDir, projectRoot)
                                              : nlohmann::json::array({dir.lexically_normal().generic_string()});
    out["read"] = paths_(declared.value("read", nlohmann::json::array()), dir, subosDir, projectRoot);
    return out;
}

fs::path state_file(const fs::path& projectRoot, const fs::path& subosDir) {
    return projectRoot.empty() ? subosDir / ".xlings.json" : view::ProjectPlace{projectRoot}.state_file();
}

std::expected<void, std::string> take(const fs::path& stateFile, const nlohmann::json& resolved) {
    nlohmann::json j = nlohmann::json::object();
    std::error_code ec;
    if (fs::exists(fs::symlink_status(stateFile, ec))) {
        const auto text = luban::platform::read_file(stateFile);
        if (!text) return std::unexpected(std::format("{} could not be read: {}", stateFile.string(), text.error().message()));
        j = nlohmann::json::parse(*text, nullptr, false);
        if (!j.is_object()) return std::unexpected(std::format("{} is not a JSON object", stateFile.string()));
    }
    if (j.value("isolation", nlohmann::json()) == resolved) return {};
    if (resolved.is_null()) j.erase("isolation");
    else j["isolation"] = resolved;
    fs::create_directories(stateFile.parent_path(), ec);
    try {
        luban::platform::write_file_atomic(stateFile.string(), j.dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{} could not be written: {}", stateFile.string(), e.what()));
    }
    return {};
}

std::expected<std::optional<luban::subos::kit::Environment>, std::string> taken() {
    const auto scope = Config::subos_scope();
    const auto file = state_file(scope.project, scope.root);
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(file, ec))) return std::optional<luban::subos::kit::Environment>{};
    const auto text = luban::platform::read_file(file);
    if (!text) return std::unexpected(std::format("{} could not be read: {}", file.string(), text.error().message()));
    const auto j = nlohmann::json::parse(*text, nullptr, false);
    if (!j.is_object()) return std::unexpected(std::format("{} is not a JSON object", file.string()));
    const auto it = j.find("isolation");
    if (it == j.end() || it->is_null()) return std::optional<luban::subos::kit::Environment>{};
    if (!it->is_object()) return std::unexpected(std::format("{}: isolation is not a table", file.string()));
    luban::subos::kit::Environment environment;
    if (scope.project.empty()) {
        environment.name = scope.name;
        environment.state = scope.root / "isolation";
        // What the environment's directory holds besides its people's files is its own state (its
        // shims, its content file, its generations): read-only even where it writes the directory.
        for (const auto& entry : luban::platform::dir_entries(scope.root)) {
            const auto name = entry.path().filename().string();
            if (name != "home" && name != "tmp" && name != "isolation") environment.intent.keep.push_back(entry.path());
        }
    } else {
        const view::ProjectPlace place{scope.project};
        environment.name = scope.project.generic_string();
        environment.state = place.state() / "isolation";
        environment.intent.keep = {place.state()};
    }
    environment.intent.network = it->value("network", true);
    environment.intent.write = list_(*it, "write");
    environment.intent.read = list_(*it, "read");
    // What its shims run, this program, starts inside too: its loader and libraries where they lie
    // outside the home and the system's directories (a build that is not static).
    if (const auto self = luban::elfread::read(luban::platform::get_executable_path())) {
        std::set<fs::path> dirs;
        if (!self->interpreter.empty()) dirs.insert(fs::path(self->interpreter).parent_path());
        for (const auto& dir : self->searchPaths)
            if (!dir.empty() && dir.find('$') == std::string::npos) dirs.insert(fs::path(dir));
        const auto home = Config::paths().homeDir.lexically_normal().generic_string() + "/";
        for (const auto& dir : dirs) {
            const auto d = dir.lexically_normal().generic_string();
            const bool system = std::ranges::any_of(std::array{"/usr/", "/lib", "/bin/", "/sbin/", "/etc/"},
                                                    [&](std::string_view top) { return d.starts_with(top); });
            if (!dir.is_absolute() || system || (d + "/").starts_with(home) || !fs::is_directory(dir, ec)) continue;
            environment.intent.read.push_back(dir);
        }
    }
    return std::optional(std::move(environment));
}

}  // namespace xlings::view::isolation
