module xlings.core.view.declaration;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.policy;
import tomlplusplus;
import xlings.core.diag;
import xlings.core.semver;

namespace xlings::view {

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
namespace policy = luban::subos::policy;

constexpr std::array<std::string_view, 9> kTables{
    "subos", "dependencies", "envs", "policy", "runners", "bindings", "index", "xlings", "extensions"};

// The keys of `[xlings]` (a person's settings, the home's file only), and the key `.xlings.json`
// gives each.
constexpr std::array<std::pair<std::string_view, std::string_view>, 9> kSettings{{
    {"mirror", "mirror"},
    {"lang", "lang"},
    {"ui_mode", "uiMode"},
    {"theme", "theme"},
    {"icons", "icons"},
    {"hook_boundary", "hook_boundary"},
    {"tui", "tui"},
    {"resource_servers", "XLINGS_RES"},
    {"default_index", "xim"},
}};

constexpr std::array<std::string_view, 9> kSubosKeys{"name", "version", "description", "authors", "license", "kind", "from", "standalone", "platforms"};
constexpr std::string_view kSubosKeyList = "name, version, description, authors, license, kind, from, standalone, platforms";
constexpr std::array<std::string_view, 6> kPolicyKeys{"extends", "grants", "net", "proxy", "mounts", "no_degrade"};
constexpr std::array<std::string_view, 5> kPlatforms{"linux", "macosx", "windows", "openkal", "default"};
constexpr std::array<std::string_view, 5> kPackagesFrom{"host", "openkal", "linux", "macosx", "windows"};

// Names a client used before this vocabulary, with what each became: said where a person writes one.
std::string retired_(std::string_view key) {
    if (key == "workspace") return "[workspace] is [dependencies]";
    if (key == "vars") return "[vars] is [envs]";
    if (key == "isolation")
        return "[isolation] is [policy]: network = true|false is net = \"host\"|\"none\", write and read are mounts "
               "(\"<path>:rw\", \"<path>:ro\")";
    if (key == "base" || key == "project")
        return std::format("{} is gone: a file describes one environment, and a program it does not declare resolves "
                           "from the shell's environment, marked ambient (XLINGS_CLOSED=1 turns that off)", key);
    if (key == "index_repos") return "[[index_repos]] is [[index]]";
    for (const auto& [name, _] : kSettings)
        if (key == name) return std::format("{} is a person's setting: [xlings] in the home's xlings.toml, or `xlings config`", key);
    return {};
}

std::size_t distance_(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    std::iota(row.begin(), row.end(), std::size_t{0});
    for (std::size_t i = 1; i <= a.size(); ++i) {
        auto diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const auto above = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = above;
        }
    }
    return row[b.size()];
}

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

// What the file says it holds, as the reader needs it to fail: a message with where and what to do.
struct Reader {
    const fs::path& file;

    int line(const toml::node& node) const { return static_cast<int>(node.source().begin.line); }
    std::string where(const toml::node& node) const { return std::format("{}:{}", file.string(), line(node)); }

    ReadError fail(const toml::node& node, std::string key, std::string text, std::string nearest_name = {}) const {
        auto message = std::format("{}: {}", where(node), text);
        if (!nearest_name.empty()) message += std::format("; did you mean {}", nearest_name);
        return {.message = std::move(message), .text = std::move(text), .file = file.string(), .line = line(node),
                .key = std::move(key), .did_you_mean = std::move(nearest_name)};
    }
};

using Fail = std::optional<ReadError>;

bool all_strings_(const toml::array& array) {
    return std::ranges::all_of(array, [](const toml::node& n) { return n.is_string(); });
}

// `[subos]`: the identity (D114).
std::expected<Identity, ReadError> subos_(const Reader& r, const toml::node& node) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "subos", std::format("[subos] is a table: {}", kSubosKeyList)));
    Identity id;
    for (auto&& [key, value] : *table) {
        const auto k = std::string(key.str());
        const auto text = [&](std::string& into) -> Fail {
            if (!value.is_string()) return r.fail(value, "subos." + k, std::format("{} is a string", k));
            into = *value.value<std::string>();
            return std::nullopt;
        };
        Fail f;
        if (k == "name") {
            f = text(id.name);
            if (!f && (id.name.empty() || !std::isalnum(static_cast<unsigned char>(id.name.front()))
                       || !std::ranges::all_of(id.name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-'; })))
                f = r.fail(value, "subos.name", "name is letters, digits, '.', '_' and '-', and starts with a letter or a digit");
        } else if (k == "version") f = text(id.version);
        else if (k == "description") f = text(id.description);
        else if (k == "license") f = text(id.license);
        else if (k == "from") f = text(id.from);
        else if (k == "standalone") {
            if (!value.is_boolean()) f = r.fail(value, "subos.standalone", "standalone is true or false: a variant built on nothing, not even xlings.toml");
            else id.standalone = *value.value<bool>();
        }
        else if (k == "kind") {
            f = text(id.kind);
            if (!f && id.kind != "view" && id.kind != "rootfs") f = r.fail(value, "subos.kind", "kind is `view` or `rootfs`");
        } else if (k == "authors") {
            const auto* array = value.as_array();
            if (!array || !all_strings_(*array)) f = r.fail(value, "subos.authors", "authors is a list of names");
            else for (auto&& a : *array) id.authors.push_back(*a.value<std::string>());
        } else if (k == "platforms") {
            const auto* array = value.as_array();
            if (!array || array->empty() || !all_strings_(*array))
                f = r.fail(value, "subos.platforms", "platforms is the order packages are taken from: [\"openkal\", \"host\"]");
            else for (auto&& p : *array) {
                const auto name = *p.value<std::string>();
                if (!std::ranges::contains(kPackagesFrom, name))
                    f = r.fail(p, "subos.platforms", std::format("'{}' is not a platform (host, openkal, linux, macosx, windows)", name), nearest(name, kPackagesFrom));
                else if (std::ranges::contains(id.platforms, name))
                    f = r.fail(p, "subos.platforms", std::format("{} is in platforms twice", name));
                if (f) break;
                id.platforms.push_back(name);
            }
        } else {
            f = r.fail(value, "subos." + k, std::format("'{}' is not a key of [subos] ({})", k, kSubosKeyList), nearest(k, kSubosKeys));
        }
        if (f) return std::unexpected(*f);
    }
    if (!id.from.empty() && id.kind != "rootfs")
        return std::unexpected(r.fail(node, "subos.from", "from is the base of a `rootfs` environment; set kind = \"rootfs\" with it"));
    return id;
}

// `[dependencies]`: a package to a constraint, or to a table of constraints by platform (D115).
std::expected<Json, ReadError> dependencies_(const Reader& r, const toml::node& node, std::vector<Basis>& bases) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "dependencies", "[dependencies] is a table of packages"));
    Json out = Json::object();
    for (auto&& [target, value] : *table) {
        const auto name = std::string(target.str());
        if (!valid_dependency_key(name))
            return std::unexpected(r.fail(value, name, std::format(
                "'{}' is not a package: write a name (gcc), or \"index:name\" in quotes for a package of another index", name)));
        if (value.is_string()) {
            const auto text = *value.value<std::string>();
            if (!valid_constraint(text))
                return std::unexpected(r.fail(value, name, std::format(
                    "{}'s value \"{}\" is not a version or a constraint (\"16.1.0\", \"16\", \"^16.1\", \">=16 <17\")", name, text)));
            out[name] = text;
            continue;
        }
        const auto* inner = value.as_table();
        if (!inner)
            return std::unexpected(r.fail(value, name, std::format(
                "{}'s value is a constraint, {{ version = \"...\", platform = \"...\" }}, or a table of constraints by platform "
                "(linux, macosx, windows, openkal, default)", name)));
        if (inner->contains("path")) {
            // A SubOS this one is built on (D123): a file beside this one, and nothing else in the table.
            const auto path = (*inner)["path"].value<std::string>();
            if (inner->size() != 1 || !(*inner)["path"].is_string() || !path)
                return std::unexpected(r.fail(value, name, std::format(
                    "{} names a SubOS by {{ path = \"xlings.toml\" }}, and nothing else", name)));
            const auto file_name = fs::path(*path).filename().string();
            if (*path != file_name || (file_name != "xlings.toml" && !variant_of(file_name)))
                return std::unexpected(r.fail(value, name, std::format(
                    "{}'s path \"{}\" is a file beside this one: xlings.toml or xlings.<name>.toml", name, *path)));
            if (file_name == r.file.filename().string())
                return std::unexpected(r.fail(value, name, std::format("{} names the file it is in", name)));
            bases.push_back({.key = name, .file = file_name, .line = r.line(value)});
            continue;
        }
        if (inner->contains("version") || inner->contains("platform")) {
            // The version and the platform it is taken from, as one text (xlings.core.platforms): `23.1.3+openkal`.
            const auto version = (*inner)["version"].value<std::string>(), platform = (*inner)["platform"].value<std::string>();
            const bool others = std::ranges::any_of(*inner, [](auto&& kv) { return kv.first.str() != "version" && kv.first.str() != "platform"; });
            if (others || !version || !(*inner)["version"].is_string() || !valid_constraint(*version))
                return std::unexpected(r.fail(value, name, std::format(
                    "{} is {{ version = \"<version or constraint>\", platform = \"<platform>\" }}, and nothing else", name)));
            if (platform && !std::ranges::contains(kPackagesFrom, *platform))
                return std::unexpected(r.fail(value, name, std::format(
                    "{}'s platform '{}' is not host, openkal, linux, macosx or windows", name, *platform), nearest(*platform, kPackagesFrom)));
            out[name] = platforms::with(*version, platform.value_or(""));
            continue;
        }
        Json byPlatform = Json::object();
        for (auto&& [platform, constraint] : *inner) {
            const auto p = std::string(platform.str());
            if (std::ranges::find(kPlatforms, p) == kPlatforms.end())
                return std::unexpected(r.fail(constraint, name, std::format(
                    "{}'s platform '{}' is not linux, macosx, windows, openkal or default", name, p), nearest(p, kPlatforms)));
            const auto text = constraint.value<std::string>();
            if (!constraint.is_string() || !text || !valid_constraint(*text))
                return std::unexpected(r.fail(constraint, name, std::format(
                    "{} on {} is a version or a constraint (\"16.1.0\", \"^16.1\")", name, p)));
            byPlatform[p] = *text;
        }
        out[name] = std::move(byPlatform);
    }
    return out;
}

// `[envs]`: a value, or { prepend = "..." } (XT-16).
std::expected<Json, ReadError> envs_(const Reader& r, const toml::node& node) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "envs", "[envs] is a table of names"));
    for (auto&& [name, v] : *table) {
        const auto* inner = v.as_table();
        const bool prepend = inner && inner->size() == 1 && inner->contains("prepend") && (*inner)["prepend"].is_string();
        if (!v.is_string() && !prepend)
            return std::unexpected(r.fail(v, std::string(name.str()), std::format(
                "{} is a value, or {{ prepend = \"...\" }}", name.str())));
    }
    return to_json_(node);
}

// `[runners]`: `native`, or a package with an optional version (design 2026-12-11 §7.4); its command
// is the installed package's own declaration, never the scope's.
std::expected<Json, ReadError> runners_(const Reader& r, const toml::node& node) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "runners", "[runners] is a table of formats"));
    for (auto&& [format, runner] : *table) {
        const auto named = runner.value<std::string>();
        if (!runner.is_string() || !named || named->empty() || named->find_first_of(" \t") != std::string::npos)
            return std::unexpected(r.fail(runner, std::string(format.str()), std::format(
                "{} is `native` or a runner's package and version (\"xim:okrun@0.8.0\"); its command is the package's own",
                format.str())));
    }
    return to_json_(node);
}

// `[bindings."<package>"]`: `<dependency> = "bound" | "follow"` (XT-30), flattened to the loader's
// `<package>.<dependency>`.
std::expected<Json, ReadError> bindings_(const Reader& r, const toml::node& node) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "bindings", "[bindings] is a table of packages"));
    Json out = Json::object();
    for (auto&& [package, edges] : *table) {
        const auto* inner = edges.as_table();
        const auto p = std::string(package.str());
        if (!inner) {
            const auto dot = p.rfind('.');
            const auto how = edges.value<std::string>().value_or("follow");
            return std::unexpected(r.fail(edges, p, dot == std::string::npos || dot == 0 || dot + 1 == p.size()
                ? std::format("'{}' is a package's table: write [bindings.\"{}\"] with <dependency> = \"bound\" or \"follow\" under it", p, p)
                : std::format("'{0}' is not a package's table: write [bindings.\"{1}\"] with {2} = \"{3}\" under it",
                              p, p.substr(0, dot), p.substr(dot + 1), how)));
        }
        for (auto&& [dependency, how] : *inner) {
            const auto h = how.value<std::string>();
            if (!how.is_string() || !h || (*h != "bound" && *h != "follow"))
                return std::unexpected(r.fail(how, std::format("{}.{}", p, dependency.str()), std::format(
                    "{} of {} is `bound` or `follow`", dependency.str(), p)));
            out[std::format("{}.{}", p, dependency.str())] = *h;
        }
    }
    return out;
}

// `[policy]` (D120): the environment's boundary, in the words of an instance's policy.
std::expected<Json, ReadError> policy_(const Reader& r, const toml::node& node) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "policy", "[policy] is a table: extends, grants, net, proxy, mounts, no_degrade"));
    std::optional<policy::Preset> preset;
    const toml::node* extends = nullptr;
    const toml::node* grants = nullptr;
    std::string net;
    for (auto&& [key, v] : *table) {
        const auto k = std::string(key.str());
        if (k == "extends") {
            const auto text = v.value<std::string>();
            preset = text && v.is_string() ? policy::preset_from_string(*text) : std::nullopt;
            if (!preset || *preset == policy::Preset::Legacy)
                return std::unexpected(r.fail(v, "policy.extends", "extends is a preset: dev, private or locked"));
            extends = &v;
        } else if (k == "grants") {
            const auto* array = v.as_array();
            if (!array || !all_strings_(*array))
                return std::unexpected(r.fail(v, "policy.grants", "grants is a list of names"));
            for (auto&& g : *array) {
                const auto name = *g.value<std::string>();
                if (std::ranges::find(policy::kGrants, name) == policy::kGrants.end())
                    return std::unexpected(r.fail(g, "policy.grants", std::format("'{}' is not a grant", name),
                                                  nearest(name, std::span<const std::string_view>(policy::kGrants))));
            }
            grants = &v;
        } else if (k == "net") {
            const auto text = v.value<std::string>();
            if (!v.is_string() || !text || !policy::net_from_string(*text))
                return std::unexpected(r.fail(v, "policy.net", "net is `host`, `nat`, `none` or `proxy`"));
            net = *text;
        } else if (k == "proxy") {
            if (!v.is_string()) return std::unexpected(r.fail(v, "policy.proxy", "proxy is the endpoint of net = \"proxy\""));
        } else if (k == "mounts") {
            const auto* array = v.as_array();
            if (!array || !all_strings_(*array))
                return std::unexpected(r.fail(v, "policy.mounts", "mounts is a list of \"HOST[:INSIDE][:ro|rw]\""));
            for (auto&& m : *array)
                if (auto parsed = policy::parse_mount(*m.value<std::string>(), "/", "/"); !parsed)
                    return std::unexpected(r.fail(m, "policy.mounts", std::format("{}: {}", *m.value<std::string>(), parsed.error())));
        } else if (k == "no_degrade") {
            if (!v.is_boolean()) return std::unexpected(r.fail(v, "policy.no_degrade", "no_degrade is true or false"));
        } else {
            // The words of [isolation], which [policy] replaced, name where they went.
            const auto moved = k == "network" ? "net" : (k == "write" || k == "read") ? "mounts" : "";
            return std::unexpected(r.fail(v, "policy." + k, std::format(
                "'{}' is not a key of [policy] (extends, grants, net, proxy, mounts, no_degrade)", k),
                *moved ? std::string(moved) : nearest(k, kPolicyKeys)));
        }
    }
    if (net == "proxy" && !table->contains("proxy"))
        return std::unexpected(r.fail(node, "policy.proxy", "net = \"proxy\" needs proxy = \"<endpoint>\""));
    if (grants) {
        const auto allowed = policy::preset(preset.value_or(policy::Preset::Dev)).grants_allowed;
        for (auto&& g : *grants->as_array()) {
            const auto name = *g.value<std::string>();
            if (!allowed.contains(name)) {
                std::string list;
                for (const auto& a : allowed) list += (list.empty() ? "" : ", ") + a;
                auto error = r.fail(g, "policy.grants", std::format(
                    "grant {} is not within the {} preset's limit{}; it allows {}", name,
                    policy::to_string(preset.value_or(policy::Preset::Dev)),
                    extends ? std::format(" (extends, line {})", r.line(*extends)) : std::string(" (the default preset)"),
                    list.empty() ? std::string("no grant") : list));
                error.code = "env.grant_not_allowed";
                return std::unexpected(std::move(error));
            }
        }
    }
    return to_json_(node);
}

// `[[index]]`: the recipe sources of an environment, in the shape `index_repos` has.
std::expected<Json, ReadError> index_(const Reader& r, const toml::node& node) {
    const auto* array = node.as_array();
    if (!array || !std::ranges::all_of(*array, [](const toml::node& n) { return n.is_table(); }))
        return std::unexpected(r.fail(node, "index", "[[index]] is a list of tables: name and url"));
    return to_json_(node);
}

// `[xlings]`: a person's settings, the home's file only.
std::expected<Json, ReadError> xlings_(const Reader& r, const toml::node& node) {
    const auto* table = node.as_table();
    if (!table) return std::unexpected(r.fail(node, "xlings", "[xlings] is a table of settings"));
    Json out = Json::object();
    for (auto&& [key, value] : *table) {
        const auto k = std::string(key.str());
        const auto own = std::ranges::find(kSettings, k, &std::pair<std::string_view, std::string_view>::first);
        if (own == kSettings.end()) {
            std::array<std::string_view, kSettings.size()> names;
            std::ranges::transform(kSettings, names.begin(), &std::pair<std::string_view, std::string_view>::first);
            return std::unexpected(r.fail(value, "xlings." + k, std::format(
                "'{}' is not a setting of [xlings] (mirror, lang, ui_mode, theme, icons, tui, resource_servers, default_index)", k),
                nearest(k, names)));
        }
        out[std::string(own->second)] = to_json_(value);
    }
    return out;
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

diag::Diagnostic unreadable(const ReadError& error, std::string summary, std::string source,
                            std::vector<diag::Action> actions) {
    std::vector<diag::Fact> facts;
    facts.push_back({"why", error.text.empty() ? error.message : error.text});
    if (!error.did_you_mean.empty()) facts.push_back({"did you mean", error.did_you_mean});
    // The file and its line: where the person looks.
    if (error.line > 0) source += std::format(":{}", error.line);
    diag::Diagnostic d{
        .code    = "scope.declaration_unreadable",
        .summary = std::move(summary),
        .source  = std::move(source),
        .facts   = std::move(facts),
        .actions = std::move(actions),
        .nothingChanged = true,
    };
    // A grant over the preset's limit is the policy's refusal, and its way is to read what the preset allows.
    if (error.code != d.code) {
        d.code = error.code;
        d.actions = {{error.code == "env.dependency_conflict" ? "see the project's SubOSes" : "see the SubOSes and their levels", "xlings subos list"}};
    }
    return d;
}

int refusal_exit_code(const ReadError& error) { return error.code == "env.grant_not_allowed" ? 13 : 1; }

std::span<const std::string_view> tables() { return kTables; }

std::string nearest(std::string_view word, std::span<const std::string_view> names) {
    std::string best;
    std::size_t bestDistance = 3;
    for (const auto name : names) {
        const auto d = distance_(word, name);
        if (d < bestDistance) { bestDistance = d; best = std::string(name); }
    }
    return best;
}

bool valid_dependency_key(std::string_view key) {
    const auto plain = [](std::string_view part) {
        return !part.empty() && std::isalnum(static_cast<unsigned char>(part.front()))
               && std::ranges::all_of(part, [](char c) {
                      return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-' || c == '+';
                  });
    };
    const auto colon = key.find(':');
    if (colon == std::string_view::npos) return plain(key);
    return plain(key.substr(0, colon)) && plain(key.substr(colon + 1));
}

std::filesystem::path declaration_file(const fs::path& root, std::string_view variant) {
    return root / (variant.empty() ? std::string("xlings.toml") : std::format("xlings.{}.toml", variant));
}

std::filesystem::path lock_file(const fs::path& declaration) {
    auto lock = declaration;
    return lock.replace_extension(".lock");
}

bool valid_variant_name(std::string_view name) {
    return !name.empty() && std::isalnum(static_cast<unsigned char>(name.front()))
           && std::ranges::all_of(name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; });
}

std::optional<std::string> variant_of(std::string_view file_name) {
    constexpr std::string_view head = "xlings.", tail = ".toml";
    if (file_name.size() <= head.size() + tail.size() || !file_name.starts_with(head) || !file_name.ends_with(tail)) return std::nullopt;
    const auto name = file_name.substr(head.size(), file_name.size() - head.size() - tail.size());
    if (!valid_variant_name(name)) return std::nullopt;
    return std::string(name);
}

bool valid_constraint(std::string_view text) {
    if (semver::parse_range(text)) return true;
    // A version the index keys by name (`latest`, a tag), not an expression.
    return !text.empty() && std::isalnum(static_cast<unsigned char>(text.front()))
           && std::ranges::all_of(text, [](char c) {
                  return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-' || c == '+';
              });
}

std::expected<Declaration, ReadError> read(const fs::path& file, Declares of) {
    std::string content;
    try {
        content = luban::platform::read_file_to_string(file.string());
    } catch (const std::exception& e) {
        return std::unexpected(ReadError{.message = std::format("{} could not be read: {}", file.string(), e.what()),
                                         .text = std::format("could not be read: {}", e.what()), .file = file.string()});
    }
    toml::table root;
    try {
        root = toml::parse(content, file.string());
    } catch (const toml::parse_error& e) {
        const auto line = static_cast<int>(e.source().begin.line);
        return std::unexpected(ReadError{
            .message = std::format("{}:{} is not TOML: {}; fix that line", file.string(), line, e.description()),
            .text = std::format("is not TOML: {}; fix that line", e.description()), .file = file.string(), .line = line});
    }
    const Reader r{file};
    const auto layer = of == Declares::Project ? "a project's" : of == Declares::Environment ? "a home environment's" : "the home's";
    // Which tables each file may hold: a table of another file is named with where it goes (D113).
    const auto allowed = [&](std::string_view table) {
        switch (of) {
        case Declares::Project: return table != "xlings";
        case Declares::Environment: return table == "subos" || table == "dependencies" || table == "policy" || table == "runners"
                                           || table == "bindings" || table == "extensions";
        case Declares::Home: return table == "xlings" || table == "index" || table == "runners" || table == "bindings" || table == "extensions";
        }
        return false;
    };
    Declaration d{.file = file};
    for (auto&& [key, value] : root) {
        const auto k = std::string(key.str());
        if (std::ranges::find(kTables, k) == kTables.end()) {
            auto hint = retired_(k);
            const auto near = nearest(k, kTables);
            return std::unexpected(r.fail(value, k, std::format("'{}' is not a table xlings.toml has{}", k,
                                                               hint.empty() ? std::string() : "; " + hint), hint.empty() ? near : std::string()));
        }
        if (!allowed(k)) {
            std::string said;
            if (k == "xlings") said = "[xlings] is a person's settings: the home's xlings.toml ($XLINGS_HOME/xlings.toml), or `xlings config`";
            else if (k == "envs") said = "an environment's variables are set with `xlings config --env`; [envs] is a project's";
            else if (k == "index") said = "[[index]] is a project's or the home's";
            else if (of == Declares::Home) said = std::format("[{}] is declared per environment, in subos/<name>/xlings.toml", k);
            else said = std::format("[{}] is not read from {} file", k, layer);
            return std::unexpected(r.fail(value, k, std::move(said)));
        }
        std::expected<Json, ReadError> table{Json()};
        if (k == "subos") {
            auto id = subos_(r, value);
            if (!id) return std::unexpected(id.error());
            d.subos = std::move(*id);
            if (!d.subos->platforms.empty()) d.settings["platforms"] = d.subos->platforms;
            continue;
        }
        if (k == "extensions") {
            const auto* inner = value.as_table();
            if (!inner || !std::ranges::all_of(*inner, [](auto&& kv) { return kv.second.is_table(); }))
                return std::unexpected(r.fail(value, k, "[extensions] holds one table per owner: [extensions.<owner>]"));
            d.extensions = to_json_(value);
            continue;
        }
        if (k == "dependencies") { table = dependencies_(r, value, d.bases); if (table) d.settings["workspace"] = *table; }
        else if (k == "envs") { table = envs_(r, value); if (table) d.settings["envs"] = *table; }
        else if (k == "runners") { table = runners_(r, value); if (table) d.settings["runners"] = *table; }
        else if (k == "bindings") { table = bindings_(r, value); if (table) d.settings["bindings"] = *table; }
        else if (k == "policy") { table = policy_(r, value); if (table) d.settings["policy"] = *table; }
        else if (k == "index") { table = index_(r, value); if (table) d.settings["index_repos"] = *table; }
        else if (k == "xlings") {
            table = xlings_(r, value);
            if (table) for (auto it = table->begin(); it != table->end(); ++it) d.settings[it.key()] = *it;
        }
        if (!table) return std::unexpected(table.error());
    }
    if (!d.settings.contains("workspace")) d.settings["workspace"] = Json::object();
    if (of != Declares::Project && !d.bases.empty()) {
        const auto& b = d.bases.front();
        return std::unexpected(ReadError{
            .message = std::format("{}:{}: {} names a SubOS by path; only a project's files do (xlings.toml, xlings.<name>.toml)", file.string(), b.line, b.key),
            .text = std::format("{} names a SubOS by path; only a project's files do (xlings.toml, xlings.<name>.toml)", b.key),
            .file = file.string(), .line = b.line, .key = b.key});
    }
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
            if (const auto name = legacy_local_name(legacy); !name.empty()) {
                toml::table subos;
                subos.insert_or_assign("name", name);
                root.insert_or_assign("subos", std::move(subos));
            }
            continue;
        }
        if (key == "versions") continue;   // an older client's state, not a declaration: carried to .xlings/
        if (key == "workspace") {
            put_(root, "dependencies", *it);
            // An entry declared by platform is one line, `node = { linux = "24.21.0" }`: the form
            // the declaration's editor reads (declaration_edit.cpp), so a command that declares
            // another package into the project can still write the file. toml++ would write it as
            // a `[dependencies.node]` table.
            if (auto* deps = root["dependencies"].as_table())
                for (auto&& [name, value] : *deps)
                    if (auto* platforms = value.as_table()) platforms->is_inline(true);
            continue;
        }
        if (key == "index_repos") { put_(root, "index", *it); continue; }
        // Anything else (projectScope, a person's settings) has no table in a project's file: named, nothing converted.
        return std::unexpected(key);
    }
    std::ostringstream text;
    text << "# This project's tools (docs/specs/xlings-toml.md); written from its .xlings.json\n\n"
         << toml::toml_formatter{root} << "\n";
    return text.str();
}

}  // namespace xlings::view
