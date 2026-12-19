module xlings.core.view.isolation;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.kit;
import luban.subos.policy;
import luban.subos.door;
import luban.okelf;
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

}  // namespace

nlohmann::json resolve(const nlohmann::json& declared, const fs::path& dir, const fs::path& subosDir,
                       const fs::path& projectRoot) {
    if (!declared.is_object()) return nullptr;
    nlohmann::json out = nlohmann::json::object();
    out["extends"] = declared.value("extends", std::string("dev"));
    out["net"] = declared.value("net", std::string("host"));
    out["proxy"] = declared.value("proxy", std::string());
    out["no_degrade"] = declared.value("no_degrade", false);
    std::set<std::string> grants;
    if (const auto it = declared.find("grants"); it != declared.end() && it->is_array())
        for (const auto& g : *it)
            if (g.is_string()) grants.insert(g.get<std::string>());
    out["grants"] = grants;
    // The mounts, in the declaration's order, each as `--mount` reads it; none declared: the
    // declaring directory, writable (XT-20).
    auto mounts = nlohmann::json::array();
    const auto home = luban::platform::get_home_dir();
    if (const auto it = declared.find("mounts"); it != declared.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (!entry.is_string()) continue;
            const auto text = expand_(entry.get<std::string>(), subosDir, projectRoot);
            if (auto m = luban::subos::policy::parse_mount(text, home, dir.generic_string()))
                mounts.push_back({{"src", m->src}, {"dst", m->dst}, {"rw", m->rw}, {"mode_given", m->mode_given}});
        }
    } else {
        mounts.push_back({{"src", dir.lexically_normal().generic_string()}, {"dst", ""}, {"rw", true}, {"mode_given", true}});
    }
    out["mounts"] = std::move(mounts);
    return out;
}

fs::path state_file(const fs::path& projectRoot, const fs::path& subosDir) {
    return projectRoot.empty() ? subosDir / ".xlings.json" : Config::place_of(projectRoot).state_file();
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
    if (j.value("policy", nlohmann::json()) == resolved) return {};
    if (resolved.is_null()) j.erase("policy");
    else j["policy"] = resolved;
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
    const auto it = j.find("policy");
    if (it == j.end() || it->is_null()) return std::optional<luban::subos::kit::Environment>{};
    if (!it->is_object()) return std::unexpected(std::format("{}: policy is not a table", file.string()));
    luban::subos::kit::Environment environment;
    namespace policy = luban::subos::policy;
    auto& intent = environment.intent;
    if (scope.project.empty()) {
        environment.name = scope.name;
        environment.state = scope.root / "isolation";
        // What the environment's directory holds besides its people's files is its own state (its
        // shims, its content file, its generations): read-only even where it writes the directory.
        for (const auto& entry : luban::platform::dir_entries(scope.root)) {
            const auto name = entry.path().filename().string();
            if (name != "home" && name != "tmp" && name != "isolation") intent.keep.push_back(entry.path());
        }
    } else {
        const auto place = Config::place_of(scope.project);
        environment.name = scope.project.generic_string();
        environment.state = place.state() / "isolation";
        intent.keep = {place.state()};
    }
    const auto net = policy::net_from_string(it->value("net", std::string("host")));
    const auto preset = policy::preset_from_string(it->value("extends", std::string("dev")));
    if (!net || !preset) return std::unexpected(std::format("{}: policy names a net or a preset this xlings does not know", file.string()));
    intent.net = *net;
    intent.proxy = it->value("proxy", std::string());
    intent.preset = *preset;
    intent.no_degrade = it->value("no_degrade", false);
    if (const auto g = it->find("grants"); g != it->end() && g->is_array())
        for (const auto& grant : *g)
            if (grant.is_string()) intent.grants.insert(grant.get<std::string>());
    if (const auto m = it->find("mounts"); m != it->end() && m->is_array())
        for (const auto& mount : *m)
            intent.mounts.push_back({.src = mount.value("src", std::string()), .dst = mount.value("dst", std::string()),
                                     .rw = mount.value("rw", true), .mode_given = mount.value("mode_given", false)});
    // The host's GPU, as the host door gives it (H2): asked only when it is granted.
    if (intent.grants.contains("gpu")) {
        if (auto devices = luban::subos::door::devices("gpu")) {
            intent.gpu_nodes = std::move(devices->nodes);
            intent.gpu_views = std::move(devices->views);
        } else {
            intent.gpu_absent = devices.error();
        }
    }
    // What its shims run, this program, starts inside too: its loader and libraries where they lie
    // outside the home and the system's directories (a build that is not static).
    if (const auto self = luban::okelf::read(luban::platform::get_executable_path())) {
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
            intent.mounts.push_back({.src = dir.generic_string(), .dst = {}, .rw = false, .mode_given = true});
        }
    }
    return std::optional(std::move(environment));
}

}  // namespace xlings::view::isolation
