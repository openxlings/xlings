module xlings.core.view.declaration;

import std;
import nlohmann.json;
import luban.platform;
import tomlplusplus;

namespace xlings::view {

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

// The keys of `xlings.toml` that are xlings' own, and the key `.xlings.json` gives each (the
// specification's "xlings' own keys").
constexpr std::array<std::pair<std::string_view, std::string_view>, 9> kOwn{{
    {"workspace", "workspace"},
    {"mirror", "mirror"},
    {"lang", "lang"},
    {"ui_mode", "uiMode"},
    {"theme", "theme"},
    {"tui", "tui"},
    {"index_repos", "index_repos"},
    {"resource_servers", "XLINGS_RES"},
    {"default_index", "xim"},
}};

Json to_json_(const toml::node& node) {
    if (const auto* table = node.as_table()) {
        Json out = Json::object();
        for (auto&& [key, value] : *table) out[std::string(key.str())] = to_json_(value);
        return out;
    }
    if (const auto* array = node.as_array()) {
        Json out = Json::array();
        for (auto&& value : *array) out.push_back(to_json_(value));
        return out;
    }
    if (auto s = node.value<std::string>(); s && node.is_string()) return *s;
    if (node.is_boolean()) return *node.value<bool>();
    if (node.is_integer()) return *node.value<std::int64_t>();
    if (node.is_floating_point()) return *node.value<double>();
    // A date or a time: its text, as TOML writes it.
    std::ostringstream text;
    node.visit([&](auto&& value) { text << value; });
    return text.str();
}

std::string where_(const fs::path& file, const toml::node& node) {
    return std::format("{}:{}", file.string(), node.source().begin.line);
}

// A workspace value: a version, or a table of versions by platform (XT-14).
bool workspace_value_(const toml::node& value) {
    if (value.is_string()) return true;
    const auto* table = value.as_table();
    if (!table) return false;
    for (auto&& [key, version] : *table) {
        const auto k = key.str();
        if (k != "linux" && k != "macosx" && k != "windows" && k != "default") return false;
        if (!version.is_string()) return false;
    }
    return true;
}

// A JSON value as toml++'s node of the same kind, put into a table or an array (toml++ writes the
// text: its quoting, its inline and array-of-tables forms). A null declares nothing.
void push_(toml::array& into, const Json& value);

void put_(toml::table& into, std::string_view key, const Json& value) {
    if (value.is_object()) {
        toml::table table;
        for (auto it = value.begin(); it != value.end(); ++it) put_(table, it.key(), *it);
        into.insert_or_assign(key, std::move(table));
    } else if (value.is_array()) {
        toml::array array;
        for (const auto& element : value) push_(array, element);
        into.insert_or_assign(key, std::move(array));
    } else if (value.is_string()) {
        into.insert_or_assign(key, value.get<std::string>());
    } else if (value.is_boolean()) {
        into.insert_or_assign(key, value.get<bool>());
    } else if (value.is_number_integer()) {
        into.insert_or_assign(key, value.get<std::int64_t>());
    } else if (value.is_number_float()) {
        into.insert_or_assign(key, value.get<double>());
    }
}

void push_(toml::array& into, const Json& value) {
    if (value.is_object()) {
        toml::table table;
        for (auto it = value.begin(); it != value.end(); ++it) put_(table, it.key(), *it);
        into.push_back(std::move(table));
    } else if (value.is_array()) {
        toml::array array;
        for (const auto& element : value) push_(array, element);
        into.push_back(std::move(array));
    } else if (value.is_string()) {
        into.push_back(value.get<std::string>());
    } else if (value.is_boolean()) {
        into.push_back(value.get<bool>());
    } else if (value.is_number_integer()) {
        into.push_back(value.get<std::int64_t>());
    } else if (value.is_number_float()) {
        into.push_back(value.get<double>());
    }
}

}  // namespace

std::expected<Declaration, std::string> read(const fs::path& file, Declares of) {
    std::string content;
    try {
        content = luban::platform::read_file_to_string(file.string());
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{} could not be read: {}", file.string(), e.what()));
    }
    toml::table root;
    try {
        root = toml::parse(content, file.string());
    } catch (const toml::parse_error& e) {
        return std::unexpected(std::format("{}:{} is not TOML: {}; fix that line", file.string(),
                                           e.source().begin.line, e.description()));
    }
    Declaration d{.file = file};
    for (auto&& [key, value] : root) {
        const auto k = key.str();
        // A key of another layer is not this file's: said with where it goes.
        if (of != Declares::Project && (k == "base" || k == "project"))
            return std::unexpected(std::format("{}: {} is a project's key; {} stacks on nothing", where_(file, value), k,
                                               of == Declares::Home ? "the home" : "an environment of the home"));
        if (of == Declares::Home && k == "workspace")
            return std::unexpected(std::format(
                "{}: the home's tools are declared per environment, in subos/<name>/xlings.toml; move [workspace] there",
                where_(file, value)));
        if (of == Declares::Environment && k != "workspace"
            && std::ranges::find(kOwn, k, &std::pair<std::string_view, std::string_view>::first) != kOwn.end())
            return std::unexpected(std::format(
                "{}: {} is the home's setting, in the home's xlings.toml (or `xlings config`); move it there",
                where_(file, value), k));
        if (k == "base") {
            const auto name = value.value<std::string>();
            if (!name || !value.is_string() || name->empty())
                return std::unexpected(std::format("{}: base is a home environment's name, or \"none\"", where_(file, value)));
            d.base = *name == "none" ? Base{Base::Kind::None, {}} : Base{Base::Kind::Named, *name};
            continue;
        }
        if (k == "project") {
            if (!value.is_boolean())
                return std::unexpected(std::format("{}: project is true or false", where_(file, value)));
            d.project = *value.value<bool>();
            continue;
        }
        // A project's variables (XT-16): a value, or { prepend = "..." }; taken by `xlings install`.
        if (k == "vars") {
            if (of != Declares::Project)
                return std::unexpected(std::format(
                    "{}: an environment's variables are set with `xlings config --var`; [vars] is a project's",
                    where_(file, value)));
            const auto* table = value.as_table();
            if (!table) return std::unexpected(std::format("{}: [vars] is a table of names", where_(file, value)));
            for (auto&& [name, v] : *table) {
                const auto* inner = v.as_table();
                const bool prepend = inner && inner->size() == 1 && inner->contains("prepend")
                                     && (*inner)["prepend"].is_string();
                if (!v.is_string() && !prepend)
                    return std::unexpected(std::format("{}: {} is a value, or {{ prepend = \"...\" }}",
                                                       where_(file, v), name.str()));
            }
            d.settings["vars"] = to_json_(value);
            continue;
        }
        // A format's runner (design 2026-12-11 §7.4): `native`, or a package with an optional
        // version; its command is the installed package's own declaration, never the scope's.
        if (k == "runners") {
            const auto* table = value.as_table();
            if (!table) return std::unexpected(std::format("{}: [runners] is a table of formats", where_(file, value)));
            for (auto&& [format, runner] : *table) {
                const auto named = runner.value<std::string>();
                if (!runner.is_string() || !named || named->empty()
                    || named->find_first_of(" \t") != std::string::npos)
                    return std::unexpected(std::format(
                        "{}: {} is `native` or a runner's package and version (\"xim:okrun@0.8.0\"); its command is "
                        "the package's own", where_(file, runner), format.str()));
            }
            d.settings["runners"] = to_json_(value);
            continue;
        }
        // How a version that depends on another is bound to it (XT-30): `<package>.<dependency>` to
        // `bound` or `follow`, over what the package's recipe wrote.
        if (k == "bindings") {
            const auto* table = value.as_table();
            if (!table) return std::unexpected(std::format("{}: [bindings] is a table of dependencies", where_(file, value)));
            for (auto&& [name, v] : *table) {
                const auto key = std::string(name.str());
                const auto dot = key.find('.');
                if (dot == std::string::npos || dot == 0 || dot + 1 == key.size())
                    return std::unexpected(std::format(
                        "{}: '{}' names a dependency as <package>.<dependency>, the package that depends and the one it depends on",
                        where_(file, v), key));
                const auto how = v.value<std::string>();
                if (!v.is_string() || !how || (*how != "bound" && *how != "follow"))
                    return std::unexpected(std::format("{}: {} is `bound` or `follow`", where_(file, v), key));
            }
            d.settings["bindings"] = to_json_(value);
            continue;
        }
        // A declared isolation (XT-20): the paths its programs write and read, and whether they have
        // the network; taken by `xlings install`, applied by the dispatch through the kit.
        if (k == "isolation") {
            const auto* table = value.as_table();
            if (!table) return std::unexpected(std::format("{}: [isolation] is a table", where_(file, value)));
            for (auto&& [name, v] : *table) {
                const auto key = name.str();
                if (key == "network") {
                    if (!v.is_boolean())
                        return std::unexpected(std::format("{}: network is true or false", where_(file, v)));
                } else if (key == "write" || key == "read") {
                    const auto* paths = v.as_array();
                    if (!paths || !std::ranges::all_of(*paths, [](const toml::node& p) { return p.is_string(); }))
                        return std::unexpected(std::format("{}: {} is a list of paths", where_(file, v), key));
                } else {
                    return std::unexpected(std::format("{}: '{}' is not a key of [isolation] (network, write, read)",
                                                       where_(file, v), key));
                }
            }
            d.settings["isolation"] = to_json_(value);
            continue;
        }
        if (const auto own = std::ranges::find(kOwn, k, &std::pair<std::string_view, std::string_view>::first);
            own != kOwn.end()) {
            if (k == "workspace") {
                const auto* table = value.as_table();
                if (!table) return std::unexpected(std::format("{}: [workspace] is a table of targets", where_(file, value)));
                for (auto&& [target, version] : *table)
                    if (!workspace_value_(version))
                        return std::unexpected(std::format(
                            "{}: {}'s value is a version, or a table of versions by platform (linux, macosx, windows, default)",
                            where_(file, version), target.str()));
            }
            d.settings[std::string(own->second)] = to_json_(value);
            continue;
        }
        return std::unexpected(std::format("{}: '{}' is not a key xlings.toml has (docs/specs/xlings-toml.md)",
                                           where_(file, value), k));
    }
    if (d.settings.contains("workspace") == false) d.settings["workspace"] = Json::object();
    return d;
}

std::string legacy_local_name(const Json& legacy) {
    for (const auto* key : {"subos", "projectSubos"})
        if (const auto it = legacy.find(key); it != legacy.end() && it->is_string() && !it->get<std::string>().empty())
            return it->get<std::string>();
    return {};
}

std::expected<std::string, std::string> from_legacy(const Json& legacy) {
    if (!legacy.is_object()) return std::unexpected("the file is not a JSON object");
    toml::table root;
    for (auto it = legacy.begin(); it != legacy.end(); ++it) {
        const auto& key = it.key();
        if (key == "subos" || key == "projectSubos") {
            if (!legacy_local_name(legacy).empty()) root.insert_or_assign("base", "none");
            continue;
        }
        if (key == "projectScope") {
            if (it->is_boolean() && !it->get<bool>()) root.insert_or_assign("project", false);
            continue;
        }
        if (key == "versions") continue;   // an older client's state, not a declaration: carried to .xlings/
        const auto own = std::ranges::find(kOwn, key, &std::pair<std::string_view, std::string_view>::second);
        if (own == kOwn.end()) return std::unexpected(key);
        put_(root, own->first, *it);
    }
    std::ostringstream text;
    text << "# This project's tools (docs/specs/xlings-toml.md); written from its .xlings.json\n\n"
         << toml::toml_formatter{root} << "\n";
    return text.str();
}

}  // namespace xlings::view
