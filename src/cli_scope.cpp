module xlings.cli;

// The command line, the part that is the project (design 2026-12-11 §5.3): the refusals of a
// command whose scope's declaration cannot be used, and a person's .xlings.json brought forward
// after a write. The rest of the command line is cli.cpp.

import std;
import xlings.core.owner_commands;
import nlohmann.json;
import xlings.core.config;
import xlings.core.log;
import xlings.core.diag;
import luban.platform;
import luban.platform.target;
import luban.journal;
import luban.sha.sha256;
import xlings.core.subos.root;
import luban.subos.roles;
import luban.subos.home_view;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import xlings.ui;

namespace xlings::cli {

// A project whose declaration cannot be used stops the commands that act on it (design 2026-12-11
// §5.3; XT-13, XT-23, XT-24): its xlings.toml could not be read, or its base is not an overlay
// environment of this home. -1: the caller goes on; else the exit code. `words` is the command
// without global flags.
int project_refusal_(const std::vector<std::string>& words) {
    static const std::set<std::string_view> acts{"install", "use", "remove", "list", "info",
                                                 "why", "update", "search", "download"};
    if (words.empty() || !Config::has_project_config() || !acts.contains(words.front())) return -1;
    if (std::ranges::any_of(words, [](const std::string& w) { return w == "-g" || w == "--global"; })) return -1;
    std::string line = "xlings";
    for (const auto& w : words) line += " " + w;
    const auto project = Config::project_dir();
    const diag::Action outside{ "outside this project", "cd " + project.parent_path().string() };
    if (const auto& failure = Config::project_declaration_failure(); !failure.message.empty()) {
        std::vector<diag::Action> ways;
        // -g: the home's environment, which the project is not (install, remove, use take it).
        if ((words.front() == "install" || words.front() == "remove" || words.front() == "use") && words.size() > 1)
            ways.push_back({ "act on the home's SubOS instead", line + " -g" });
        ways.push_back(outside);
        const auto file = Config::project_declaration().filename().string();
        diag::emit(view::unreadable(failure, failure.code == "env.dependency_conflict"
                                                 ? std::format("{} is built on files that cannot both hold, so nothing acts on it", file)
                                                 : std::format("this project's {} cannot be used, so nothing acts on the project", file),
                                    Config::display_path(Config::project_declaration()), std::move(ways)));
        return view::refusal_exit_code(failure);
    }
    return -1;
}

// A command that acts on a home environment whose xlings.toml cannot be used (XT-3, XT-24): the
// one it names with --subos, the shell's with -g, else the one its scope reads (the environment
// it acts on, or the project's base). -1: the caller goes on; else the exit code.
int environment_refusal_(const std::vector<std::string>& words) {
    static const std::set<std::string_view> acts{"install", "use", "remove", "list", "info",
                                                 "why", "update", "search", "download"};
    if (words.empty() || !acts.contains(words.front())) return -1;
    std::optional<std::filesystem::path> environment;
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i] == "--subos" && i + 1 < words.size()) environment = luban::subos::HomeView{Config::paths().homeDir}.instance(words[i + 1]);
        else if (words[i].starts_with("--subos=")) environment = luban::subos::HomeView{Config::paths().homeDir}.instance(words[i].substr(8));
        else if ((words[i] == "-g" || words[i] == "--global") && !environment) environment = Config::global_subos_dir();
    }
    const auto broken = Config::environment_declaration_error(environment);
    if (!broken) return -1;
    diag::emit(view::unreadable(broken->failure, "this SubOS's xlings.toml cannot be used, so nothing acts on it",
                                Config::display_path(broken->file)));
    return view::refusal_exit_code(broken->failure);
}

// A project whose declaration is still the .xlings.json a person wrote, after a command wrote its
// scope (design 2026-12-11 §5.3; XT-27 to XT-29): xlings.toml is written from it, once, and the
// state of its local environment is brought to `<project>/.xlings/`; a key xlings.toml has no
// place for converts nothing and is named. With both files, the note that .xlings.json is no
// longer read, once per project and difference.
void bring_project_forward_() {
    namespace fs = std::filesystem;
    if (!Config::has_project_config()) return;
    const auto project = Config::project_dir();
    const view::ProjectPlace place{project};
    const auto legacy = place.legacy_declaration();
    const auto toml = place.declaration();
    std::error_code ec;
    if (!fs::is_regular_file(legacy, ec)) return;
    nlohmann::json person;
    try {
        person = nlohmann::json::parse(luban::platform::read_file_to_string(legacy.string()), nullptr, false);
    } catch (...) {
        return;
    }
    if (!person.is_object()) return;
    // Both files, said once per project and per difference of the two workspaces.
    const auto both_id = [&](const nlohmann::json& ours) {
        return std::format("legacy-project:{}:{}", project.string(),
                           std::hash<std::string>{}(person.value("workspace", nlohmann::json::object()).dump()
                                                    + "|" + ours.dump()));
    };
    if (!Config::project_declaration_legacy()) {
        auto declared = view::read(toml);
        if (!declared) return;
        const auto theirs = person.value("workspace", nlohmann::json::object());
        const auto ours = declared->settings.value("workspace", nlohmann::json::object());
        const auto id = both_id(ours);
        if (Config::hint_seen(id)) return;
        Config::mark_hint_seen(id);
        std::vector<diag::Fact> facts{ { "delete it", "once nobody on the project uses an xlings older than this one" } };
        if (theirs != ours) {
            std::string differ;
            for (auto it = theirs.begin(); it != theirs.end(); ++it)
                if (!ours.contains(it.key()) || ours[it.key()] != *it) differ += (differ.empty() ? "" : ", ") + it.key();
            for (auto it = ours.begin(); it != ours.end(); ++it)
                if (!theirs.contains(it.key())) differ += (differ.empty() ? "" : ", ") + it.key();
            facts.push_back({ "the two workspaces differ in", differ });
        }
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "scope.legacy_project_file",
            .summary = ".xlings.json is no longer read here: xlings.toml is this project's declaration",
            .source  = Config::display_path(legacy),
            .facts   = std::move(facts),
        });
        return;
    }
    auto text = view::from_legacy(person);
    if (!text) {
        const auto id = std::format("legacy-unmapped:{}:{}", project.string(), text.error());
        if (Config::hint_seen(id)) return;
        Config::mark_hint_seen(id);
        const auto& key = text.error();
        std::vector<diag::Fact> facts;
        if (key == "projectScope")
            facts.push_back({ "instead", "a list of tools that is not a project is a home SubOS's file: <home>/subos/<name>/xlings.toml" });
        else if (std::set<std::string>{"mirror", "lang", "uiMode", "theme", "icons", "hook_boundary", "tui", "XLINGS_RES", "xim"}.contains(key))
            facts.push_back({ "instead", "a person's setting: `xlings config`, or [xlings] in the home's xlings.toml" });
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "scope.legacy_project_file",
            .summary = std::format("xlings.toml is not written: '{}' in .xlings.json has no place in it, so "
                                   ".xlings.json stays this project's declaration", key),
            .source  = Config::display_path(legacy),
            .facts   = std::move(facts),
        });
        return;
    }
    // The local environment's state, at its place in the new layout (the one an unnamed project
    // has): the selections and records of .xlings/subos/<n>/.xlings.json, and an older client's
    // `versions`, are the project state's (.xlings/.xlings.json); the directory is the project's
    // own (.xlings/subos/_/).
    const auto local = view::legacy_local_name(person);
    const auto state = place.state();
    const auto read_object = [&](const fs::path& file) -> std::optional<nlohmann::json> {
        if (!fs::is_regular_file(file, ec)) return nlohmann::json::object();
        try {
            auto j = nlohmann::json::parse(luban::platform::read_file_to_string(file.string()), nullptr, false);
            if (j.is_object()) return j;
        } catch (...) {
        }
        return std::nullopt;   // could not read is never empty: left as it is
    };
    auto own = read_object(place.state_file());
    if (!own) return;
    bool changed = false;
    if (!local.empty() && local != "_" && fs::is_directory(place.environment(local), ec)) {
        // An unnamed environment already there: only its empty skeleton gives way (a command made
        // its directories); one with anything in it is the person's to decide, and nothing moves.
        if (fs::exists(place.environment("_"), ec)) {
            for (auto it = fs::recursive_directory_iterator(place.environment("_"), ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                if (!it->is_directory(ec)) return;
            if (ec) return;
            fs::remove_all(place.environment("_"), ec);   // subos-remove-all-ok: an empty skeleton, no file in it (checked above)
            if (ec) return;
        }
        auto named = read_object(place.environment(local) / ".xlings.json");
        if (!named) return;
        for (auto it = named->begin(); it != named->end(); ++it)
            if (!own->contains(it.key())) {
                (*own)[it.key()] = *it;
                changed = true;
            }
    }
    if (person.contains("versions") && person["versions"].is_object() && !own->contains("versions")) {
        (*own)["versions"] = person["versions"];
        changed = true;
    }
    if (changed) {
        fs::create_directories(state, ec);
        luban::platform::write_file_atomic(place.state_file().string(), own->dump(2) + "\n");
    }
    if (!local.empty() && local != "_" && fs::is_directory(place.environment(local), ec)) {
        fs::rename(place.environment(local), place.environment("_"), ec);
        if (ec) return;   // not brought forward: the next writing command tries again
    }
    luban::platform::write_file_atomic(toml.string(), *text);
    // Its programs are on PATH as every project's are (a named one's were not, #764).
    Config::reload_state();
    (void)xself::sync_shim_tables();
    // What it says now is what the note beside it would say next time.
    if (auto written = view::read(toml)) Config::mark_hint_seen(both_id(written->settings.value("workspace", nlohmann::json::object())));
    diag::emit({
        .level   = diag::Level::Note,
        .code    = "scope.legacy_project_file",
        .summary = "xlings.toml is written from .xlings.json; it is this project's declaration now",
        .source  = Config::display_path(toml),
        .facts   = { { ".xlings.json", "no longer read; delete it once nobody on the project uses an older xlings" } },
    });
}

void note_shell_elsewhere_(const std::vector<std::string>& packages) {
    if (!Config::has_project_config()) return;
    const auto environment = Config::workspace_config_path().parent_path();
    const auto stated = [](const char* name) { const char* v = std::getenv(name); return std::string(v ? v : ""); };
    const auto entered = stated("XLINGS_ENTERED_DIR"), shell = stated("XLINGS_ACTIVE_SUBOS");
    std::error_code ec;
    std::string where;
    if (!entered.empty()) {
        if (std::filesystem::equivalent(entered, environment, ec)) return;   // the project's own SubOS
        where = Config::display_path(entered);
    } else {
        // The home's current SubOS holds the shims of the projects' programs; another one does not.
        if (shell.empty() || shell == Config::recorded_active_subos()) return;
        where = std::format("SubOS {}", shell);
    }
    std::string line = "xlings install";
    for (const auto& p : packages) line += " " + p;
    std::vector<diag::Action> ways{{"enter it", "xlings subos use"}};
    if (!packages.empty()) ways.push_back({"or install here", line + " -g"});
    diag::emit({
        .level   = diag::Level::Note,
        .code    = "scope.shell_elsewhere",
        .summary = std::format("installed into this project's SubOS; this shell is in {}", where),
        .actions = std::move(ways),
    });
}

}  // namespace xlings::cli

// ─── What install and remove write into the declaration and the lock ──────────────────────────
// (design 2026-12-15 D117, D118, D119: the environment's file is the intent a command adds to and takes
// from; the lock beside it is the resolution; the words that say where the command acted are said once.)

namespace xlings::cli {

namespace {

namespace fs = std::filesystem;

// `fixture:tool@^1` as its parts; the constraint empty when none was typed.
struct Spelled {
    std::string ns;
    std::string name;
    std::string constraint;
};

Spelled spelled_(std::string_view request) {
    Spelled s;
    const auto at = request.find('@');
    if (at != std::string_view::npos) {
        s.constraint = std::string(request.substr(at + 1));
        request = request.substr(0, at);
    }
    const auto colon = request.find(':');
    if (colon != std::string_view::npos) {
        s.ns = std::string(request.substr(0, colon));
        request = request.substr(colon + 1);
    }
    s.name = std::string(request);
    return s;
}

// What a request asks of a package: a constraint, with the platform where it names one, or a platform alone. Empty for
// the name alone, and for a version the index keys by name.
std::string asked_for_(const std::string& constraint) {
    const auto version = platforms::bare(constraint);
    return version.empty() || view::valid_constraint(version) ? constraint : std::string();
}

// The key of `[dependencies]` for a package, and the other spelling of the same one.
struct Key {
    std::string spelling;
    std::vector<std::string> aliases;
};

Key key_of_(std::string_view ns, std::string_view name) {
    const bool plain = ns.empty() || ns == view::lock::kDefaultIndex;
    if (plain) return {std::string(name), {std::format("{}:{}", view::lock::kDefaultIndex, name)}};
    return {std::format("{}:{}", ns, name), {}};
}

std::string read_text_(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return {};
    try {
        return luban::platform::read_file_to_string(file.string());
    } catch (...) {
        return {};
    }
}

// The file as a person reads it in a line: a project's relative to its root, an environment's to the home.
// A file of the environment as a person is told it: a project's by its name, a home environment's under the home.
std::string shown_file_(const Declaring& d, const fs::path& file) {
    if (d.project) return file.filename().string();
    const auto rel = file.lexically_normal().lexically_relative(Config::paths().homeDir.lexically_normal());
    return rel.empty() || *rel.begin() == ".." ? file.string() : rel.generic_string();
}

std::string shown_(const Declaring& d) { return shown_file_(d, d.file); }

// The environment a command acted on, as ordinary output names it (never its files).
std::string place_(const Declaring& d) { return (d.project ? "project " : "subos ") + d.name; }

nlohmann::json scope_json_(const Declaring& d) {
    return {{"kind", d.project ? "project" : "subos"}, {"name", d.name}, {"label", d.label}};
}

// The install record of a payload: `ns:name@version`, its checksum and the payloads it needs.
std::optional<nlohmann::json> record_of_(const fs::path& payload) {
    try {
        auto j = nlohmann::json::parse(luban::platform::read_file_to_string((payload / ".xlings-resolution.json").string()), nullptr, false);
        if (j.is_object() && j.contains("package") && j["package"].is_string()) return j;
    } catch (...) {
    }
    return std::nullopt;
}

std::pair<std::string, std::string> id_and_version_(const std::string& identity) {
    const auto at = identity.rfind('@');
    return at == std::string::npos ? std::pair{identity, std::string()} : std::pair{identity.substr(0, at), identity.substr(at + 1)};
}

// The nodes a declared package's install reached, from the records the installs wrote: itself first, then each
// payload it needs, to the end.
std::vector<view::lock::Node> closure_of_(const fs::path& payload, const IndexOf& index_of) {
    std::vector<view::lock::Node> out;
    std::set<fs::path> seen;
    std::deque<fs::path> queue{payload};
    while (!queue.empty()) {
        const auto dir = queue.front();
        queue.pop_front();
        std::error_code ec;
        if (!seen.insert(fs::weakly_canonical(dir, ec)).second) continue;
        const auto record = record_of_(dir);
        if (!record) continue;
        auto [id, version] = id_and_version_((*record)["package"].get<std::string>());
        auto of = platforms::split(version);
        view::lock::Node node{.id = id, .version = std::move(of.version), .sha256 = record->value("sha256", std::string()),
                              .platform = std::move(of.platform)};
        const auto colon = id.find(':');
        node.index = index_of(colon == std::string::npos ? std::string(view::lock::kDefaultIndex) : id.substr(0, colon));
        if (const auto deps = record->find("deps"); deps != record->end() && deps->is_array())
            for (const auto& dep : *deps) {
                if (!dep.is_object()) continue;
                const fs::path at = dep.value("install_dir", std::string());
                std::string depId = dep.value("name", std::string());
                if (const auto r = record_of_(at)) depId = id_and_version_((*r)["package"].get<std::string>()).first;
                if (!depId.empty()) node.deps.push_back(depId);
                if (!at.empty()) queue.push_back(at);
            }
        out.push_back(std::move(node));
    }
    return out;
}

std::vector<std::string> ids_of_(std::span<const view::lock::Declared> declared) {
    std::vector<std::string> out;
    for (const auto& d : declared) out.push_back(d.key);
    return out;
}

// The declared packages of a file as its text says now.
std::vector<view::lock::Declared> declared_in_(const Declaring& d) {
    std::error_code ec;
    if (!fs::is_regular_file(d.file, ec)) return {};
    // A project's SubOS is what it and the SubOSes it is built on declare (D124).
    if (d.project) {
        const auto composed = view::compose(d.file);
        if (!composed) return {};
        return view::declared_on(composed->settings.value("workspace", nlohmann::json::object()), d.here);
    }
    auto read = view::read(d.file, view::Declares::Environment);
    if (!read) return {};
    return view::declared_on(read->settings.value("workspace", nlohmann::json::object()), d.here);
}


int refuse_write_(const Declaring& d, std::string why, std::vector<diag::Action> ways, bool installed) {
    diag::emit({
        .code    = "scope.declaration_not_writable",
        .summary = installed ? std::format("{} was not written, though the packages are installed", shown_(d))
                             : std::format("{} cannot be written, so nothing was installed", shown_(d)),
        .source  = Config::display_path(d.file),
        .facts   = { { "why", std::move(why) } },
        .actions = std::move(ways),
        .nothingChanged = !installed,
    });
    return 1;
}

// Rows of `declared` that the lock must hold: the closure of each, from its payload.
void record_closures_(view::lock::Lock& lock, const Declaring& d, std::span<const InstalledTarget> installed,
                      const IndexOf& index_of, std::span<const std::string> declared) {
    for (const auto& t : installed) {
        if (t.status == "failed" || t.payload.empty()) continue;
        const auto nodes = closure_of_(t.payload, index_of);
        if (nodes.empty()) continue;
        // The declaration's key that led here: the name as it was asked for, or the one a row was written with.
        auto key = view::lock::normalize(t.request.substr(0, t.request.find('@')));
        if (const auto* row = view::lock::find(lock, nodes.front().id, d.here); row && !row->declared_as.empty())
            key = row->declared_as;
        if (std::ranges::none_of(declared, [&](const std::string& k) { return view::lock::normalize(k) == key; })) key.clear();
        view::lock::record(lock, d.here, nodes, declared, key);
    }
}

}  // namespace

Declaring declaring_(bool global, const std::string& subos, bool no_declare, bool system) {
    Declaring d;
    d.here = Config::here();
    if (system) {
        d.label = "the system layer";
        d.phrase = "in the system layer";
        return d;
    }
    const bool project_here = Config::has_project_config();
    const bool in_project = project_here && !global && (subos.empty() || Config::names_project_subos(subos));
    if (in_project) {
        d.project = true;
        const auto& stated = Config::project_name();
        d.name = stated.empty() ? Config::project_dir().filename().string() : stated;
        d.file = view::declaration_file(Config::project_dir(), Config::project_variant());
        for (const auto& base : Config::project_files() | std::views::drop(1)) d.bases.push_back(base);
        d.label = "project " + d.name;
        d.phrase = "in project " + d.name;
    } else {
        const auto dir = !subos.empty() ? luban::subos::HomeView{Config::paths().homeDir}.instance(subos) : Config::global_subos_dir();
        d.name = dir.filename().string();
        d.file = view::environment_declaration(dir);
        d.label = "home SubOS " + d.name;
        d.phrase = "in subos " + d.name;
        if (global && subos.empty() && project_here) d.phrase += ", not in this project";
    }
    d.lock = view::lock_file(d.file);
    d.active = !no_declare;
    if (no_declare) d.phrase += " (not declared)";
    return d;
}

Declaring declaring_project_(const std::filesystem::path& root, bool no_declare) {
    Declaring d;
    d.here = Config::here();
    d.project = true;
    d.name = root.filename().string();
    if (Config::has_project_config() && Config::project_dir() == root && !Config::project_name().empty()) d.name = Config::project_name();
    const auto variant = Config::has_project_config() && Config::project_dir() == root ? Config::project_variant() : std::string{};
    d.file = view::declaration_file(root, variant);
    if (!variant.empty()) for (const auto& base : Config::project_files() | std::views::drop(1)) d.bases.push_back(base);
    d.lock = view::lock_file(d.file);
    d.label = "project " + d.name;
    d.phrase = "in project " + d.name;
    d.active = !no_declare;
    if (no_declare) d.phrase += " (not declared)";
    return d;
}

int declaration_writable_(const Declaring& d, std::span<const std::string> targets) {
    if (!d.active) return -1;
    std::error_code ec;
    // An environment that is not there is the install's to refuse (xim.subos_absent), not this check's.
    if (!fs::is_directory(d.file.parent_path(), ec)) return -1;
    std::string joined;
    for (const auto& t : targets) joined += (joined.empty() ? "" : " ") + t;
    const std::vector<diag::Action> ways{{ "install it without declaring it", "xlings install --no-declare " + joined }};
    if (fs::exists(d.file, ec)) {
        std::ofstream probe(d.file, std::ios::app);
        if (!probe) return refuse_write_(d, "the file is read-only", ways, false);
        return -1;
    }
    // A file to be made: its directory takes a new one.
    const auto dir = d.file.parent_path();
    const auto probe = dir / ".xlings-write-probe";
    {
        std::ofstream out(probe);
        if (!out) return refuse_write_(d, std::format("{} is not writable", Config::display_path(dir)), ways, false);
    }
    fs::remove(probe, ec);
    return -1;
}

// The versions the lock keeps, but for the packages in `moving`: an update, or a package named with a constraint
// of its own, moves it and what only it needs.
std::map<std::string, std::string> lock_pins_(const Declaring& d, std::span<const std::string> moving) {
    if (!d.active) return {};
    const auto kept = [&](const fs::path& file) -> std::map<std::string, std::string> {
        auto lock = view::lock::read(file);
        if (!lock) return {};
        for (const auto& name : moving) {
            const auto gone = view::lock::normalize(name);
            std::erase_if(lock->rows, [&](const view::lock::Row& r) {
                return view::lock::normalize(r.id) == gone || (!r.declared_as.empty() && r.declared_as == gone)
                    || (r.dependency_of.size() == 1 && view::lock::normalize(r.dependency_of.front()) == gone);
            });
        }
        return view::lock::pins(*lock, d.here);
    };
    // A SubOS built on others starts from the versions they keep (D124): its own lock's rows over theirs.
    std::map<std::string, std::string> pins;
    for (const auto& base : d.bases | std::views::reverse) for (const auto& [id, version] : kept(view::lock_file(base))) pins[id] = version;
    for (const auto& [id, version] : kept(d.lock)) pins[id] = version;
    return pins;
}

std::string full_name_(const Declaring& d, const std::string& name) { return d.full_name ? d.full_name(name) : name; }

// The package a command names, by its id (`duo`, `intel:duo`). A name without its index is the default index's
// package; the indexes are asked when the declaration or the lock has another index's of that name, which it may be
// (design 2026-12-27 §9.2, D245).
std::string id_of_(const Declaring& d, const Spelled& spelled) {
    if (!spelled.ns.empty()) return view::lock::normalize(spelled.ns + ":" + spelled.name);
    std::vector<std::string> known = ids_of_(declared_in_(d));
    if (const auto lock = view::lock::read(d.lock))
        for (const auto& row : lock->rows) known.push_back(row.id);
    const bool another = std::ranges::any_of(known, [&](const std::string& key) {
        const auto id = view::lock::normalize(key);
        return id.contains(':') && id.substr(id.find(':') + 1) == spelled.name;
    });
    return another ? view::lock::normalize(full_name_(d, spelled.name)) : spelled.name;
}

// The key a package is declared under: its own, or the bare name that led to it, where the lock says so -- or, with no
// row for that name, the indexes.
Key declared_key_(const Declaring& d, const Spelled& spelled) {
    const auto id = id_of_(d, spelled);
    const auto own = key_of_(id.contains(':') ? id.substr(0, id.find(':')) : std::string{}, spelled.name);
    if (!id.contains(':')) return own;
    const auto declared = ids_of_(declared_in_(d));
    const auto has = [&](std::string_view key) {
        return std::ranges::any_of(declared, [&](const std::string& k) { return view::lock::normalize(k) == key; });
    };
    if (has(id) || !has(spelled.name)) return own;
    const auto lock = view::lock::read(d.lock);
    const auto* row = lock ? view::lock::declared_row(*lock, spelled.name, d.here) : nullptr;
    const bool led = row ? view::lock::normalize(row->id) == id : view::lock::normalize(full_name_(d, spelled.name)) == id;
    return led ? key_of_({}, spelled.name) : own;
}

std::optional<std::string> declared_constraint_(const Declaring& d, std::string_view package) {
    const auto spelled = spelled_(package);
    const auto want = view::lock::normalize(declared_key_(d, spelled).spelling);
    for (const auto& declared : declared_in_(d))
        if (view::lock::normalize(declared.key) == want && !declared.constraint.empty()) return declared.constraint;
    return std::nullopt;
}

nlohmann::json declare_(const Declaring& d, std::span<const InstalledTarget> installed, const IndexOf& index_of,
                        bool verbose, bool edit_declaration, bool place_named, int* rc) {
    *rc = 0;
    nlohmann::json record{{"scope", scope_json_(d)}, {"declared", nullptr}, {"lock", nullptr}};
    if (!d.active) return record;
    // A legacy project is brought forward first: the file this writes is the one it converted.
    std::string text = read_text_(d.file);
    const bool existed = fs::exists(d.file);
    auto entries = nlohmann::json::array();
    bool changed = false;
    std::set<std::string> written;
    for (const auto& t : installed) {
        if (t.status == "failed" || !edit_declaration) continue;
        const auto spelled = spelled_(t.request);
        const auto key = declared_key_(d, {.ns = spelled.ns.empty() ? t.ns : spelled.ns, .name = t.name.empty() ? spelled.name : t.name});
        if (!written.insert(key.spelling).second) continue;   // named twice: the first version named stands
        // What the person typed is what is written: a constraint as typed, else the exact version resolved.
        // The platform is written where it was stated; the one the order gave is the order's (xpkg §4.10).
        const auto asked = platforms::bare(spelled.constraint);
        const auto value = platforms::with(!asked.empty() && view::valid_constraint(asked) ? asked : platforms::bare(t.version),
                                           platforms::word(spelled.constraint));
        auto edited = view::edit::apply(text, {.kind = view::edit::Change::Kind::Set, .key = key.spelling, .aliases = key.aliases, .value = value});
        if (!edited) {
            *rc = refuse_write_(d, edited.error(), {}, true);
            return nullptr;
        }
        const auto kind = edited->outcome.kind;
        if (kind != view::edit::Outcome::Kind::Unchanged) changed = true;
        text = std::move(edited->text);
        entries.push_back({{"file", shown_(d)}, {"key", key.spelling}, {"value", value},
                           {"change", kind == view::edit::Outcome::Kind::Added      ? "add"
                                      : kind == view::edit::Outcome::Kind::Replaced ? "set"
                                                                                    : "none"},
                           {"before", edited->outcome.before}});
    }
    if (changed) {
        std::error_code ec;
        const auto was = read_text_(d.file);
        fs::create_directories(d.file.parent_path(), ec);
        try {
            luban::platform::write_file_atomic(d.file.string(), text);
        } catch (const std::exception& e) {
            *rc = refuse_write_(d, e.what(), {}, true);
            return nullptr;
        }
        // The file a command wrote is an operation's line: what changed, from what, to what (design 2026-12-15 D129).
        for (const auto& e : entries)
            if (e.value("change", "") != "none")
                luban::journal::ops::event("declaration", {{"file", shown_(d)}, {"scope", d.label},
                                                           {"change", e.value("change", "")}, {"key", e.value("key", "")},
                                                           {"before", e.value("before", "")}, {"after", e.value("value", "")},
                                                           {"sha256_before", luban::sha256::hex(was)}, {"sha256_after", luban::sha256::hex(text)}});
    }
    // What was resolved, for each package the command named (design 2026-12-15 D129).
    for (const auto& t : installed) {
        if (t.status == "failed") continue;
        const auto spelled = spelled_(t.request);
        luban::journal::ops::event("resolution", {{"package", (t.ns.empty() ? "" : t.ns + ":") + t.name}, {"constraint", spelled.constraint},
                                                  {"version", t.version}, {"index", index_of(t.ns.empty() ? std::string(view::lock::kDefaultIndex) : t.ns)},
                                                  {"status", t.status}});
    }
    record["declared"] = entries;   // empty: the declaration was not touched (the packages were already declared)

    // The lock: the closure of each declared package, on this platform.
    const bool lockExisted = fs::exists(d.lock);
    auto lock = view::lock::read(d.lock);
    if (!lock) {
        // warn-ok: the lock is derived; it is said, and the command's own work stands
        log::warn("{}", lock.error());
        return record;
    }
    const auto before = *lock;
    // A SubOS built on others starts from what they locked (D124): the rows they hold on this platform that this lock lacks.
    for (const auto& base : d.bases)
        if (const auto held = view::lock::read(view::lock_file(base)))
            for (const auto& row : held->rows)
                if (d.here.has(row.platform) && std::ranges::none_of(lock->rows, [&](const view::lock::Row& r) {
                        return r.platform == row.platform && view::lock::normalize(r.id) == view::lock::normalize(row.id); }))
                    lock->rows.push_back(row);
    std::ranges::sort(lock->rows, [](const view::lock::Row& a, const view::lock::Row& b) { return std::tie(a.id, a.platform) < std::tie(b.id, b.platform); });
    const auto declared = declared_in_(d);
    auto ids = ids_of_(declared);
    record_closures_(*lock, d, installed, index_of, ids);
    const auto delta = view::lock::diff(before, *lock);
    const auto wrote = view::lock::write(d.lock, *lock);
    if (!wrote) {
        // warn-ok: the lock is derived; it is said, and the command's own work stands
        log::warn("{}", wrote.error());
        return record;
    }
    if (*wrote) {
        record["lock"] = {{"file", d.lock.filename().string()}, {"added", delta.added}, {"removed", delta.removed}, {"changed", delta.changed}};
        luban::journal::ops::event("lock", {{"file", shown_file_(d, d.lock)}, {"added", delta.added}, {"removed", delta.removed},
                                            {"changed", delta.changed}, {"reason", edit_declaration ? "install" : "install-from-declaration"}});
        // The lock is made once, and the file is to be committed with the declaration (Diagnostics: a Note).
        if (!lockExisted && d.project)
            diag::emit({
                .level   = diag::Level::Note,
                .code    = "scope.lock_created",
                .summary = std::format("{} is written: commit it with {}", d.lock.filename().string(), shown_(d)),
                .source  = Config::display_path(d.lock),
            });
    }
    // The lines a person reads: the file written, and with -v the lock.
    const bool wroteDeclaration = std::ranges::any_of(entries, [](const nlohmann::json& e) { return e.value("change", "") != "none"; });
    // Said where the conclusion did not say where: the declaration is at the place the run acted on.
    if (wroteDeclaration && !place_named) ui::print_note("declared in " + place_(d));
    if (verbose && record["lock"].is_object())
        ui::print_note(std::format("versions locked in {}{}{}{}", place_(d),
                             delta.added ? std::format(" +{}", delta.added) : "",
                             delta.removed ? std::format(" -{}", delta.removed) : "",
                             delta.changed ? std::format(" ~{}", delta.changed) : ""));
    return record;
}


nlohmann::json undeclare_(const Declaring& d, std::string_view package, bool verbose, bool place_named, int* rc) {
    *rc = 0;
    nlohmann::json record{{"scope", scope_json_(d)}, {"declared", nullptr}, {"lock", nullptr}};
    if (!d.active) return record;
    const auto spelled = spelled_(package);
    const auto key = declared_key_(d, spelled);
    const auto text = read_text_(d.file);
    if (text.empty()) return record;
    auto edited = view::edit::apply(text, {.kind = view::edit::Change::Kind::Remove, .key = key.spelling, .aliases = key.aliases});
    if (!edited) {
        *rc = refuse_write_(d, edited.error(), {}, true);
        return nullptr;
    }
    if (edited->text == text) return record;   // it declared nothing of this package
    try {
        luban::platform::write_file_atomic(d.file.string(), edited->text);
    } catch (const std::exception& e) {
        *rc = refuse_write_(d, e.what(), {}, true);
        return nullptr;
    }
    luban::journal::ops::event("declaration", {{"file", shown_(d)}, {"scope", d.label}, {"change", "remove"},
                                               {"key", key.spelling}, {"before", edited->outcome.before}, {"after", ""},
                                               {"sha256_before", luban::sha256::hex(text)}, {"sha256_after", luban::sha256::hex(edited->text)}});
    record["declared"] = nlohmann::json::array({{{"file", shown_(d)}, {"key", key.spelling}, {"value", edited->outcome.before},
                                                 {"change", "remove"}}});
    if (!place_named) ui::print_note("removed from " + place_(d));
    auto lock = view::lock::read(d.lock);
    if (!lock || lock->rows.empty()) return record;
    const auto before = *lock;
    view::lock::forget(*lock, d.here, key.spelling, ids_of_(declared_in_(d)));
    const auto delta = view::lock::diff(before, *lock);
    if (const auto wrote = view::lock::write(d.lock, *lock); wrote && *wrote) {
        record["lock"] = {{"file", d.lock.filename().string()}, {"added", delta.added}, {"removed", delta.removed}, {"changed", delta.changed}};
        luban::journal::ops::event("lock", {{"file", shown_file_(d, d.lock)}, {"added", delta.added}, {"removed", delta.removed},
                                            {"changed", delta.changed}, {"reason", "remove"}});
        if (verbose) ui::print_note(std::format("versions locked in {} -{}", place_(d), delta.removed));
    }
    return record;
}

int lock_refusal_(const Declaring& d, const nlohmann::json& workspace) {
    const auto lock = view::lock::read(d.lock);
    if (!lock) {
        diag::emit({
            .code    = "scope.lock_stale",
            .summary = "xlings.lock cannot be read, so --locked has nothing to install from",
            .source  = Config::display_path(d.lock),
            .facts   = { { "why", lock.error() } },
            .actions = { { "write the lock again", "xlings install" } },
            .nothingChanged = true,
        });
        return 1;
    }
    const auto declared = view::declared_on(workspace, d.here);
    const auto problems = view::lock::check(*lock, d.here, declared);
    if (problems.empty()) return -1;
    std::string why = problems.front().why;
    if (problems.size() > 1) why += std::format(" (and {} more)", problems.size() - 1);
    diag::emit({
        .code    = "scope.lock_stale",
        .summary = std::format("{} does not satisfy {}, and --locked does not resolve again", d.lock.filename().string(), shown_(d)),
        .source  = Config::display_path(d.lock),
        .facts   = { { "reason", why } },
        .actions = { { "resolve again and write the lock", "xlings install" } },
        .nothingChanged = true,
    });
    return 1;
}

int lock_verified_(const Declaring& d, std::span<const InstalledTarget> installed, const IndexOf& index_of) {
    const auto lock = view::lock::read(d.lock);
    if (!lock) return -1;
    for (const auto& t : installed) {
        if (t.status == "failed" || t.payload.empty()) continue;
        for (const auto& node : closure_of_(t.payload, index_of)) {
            const std::array of{node.platform};
            const auto* row = view::lock::find(*lock, node.id, {d.here.machine(), of});
            if (!row || row->sha256.empty() || node.sha256.empty() || row->sha256 == node.sha256) continue;
            diag::emit({
                .code    = "scope.lock_unreproducible",
                .summary = std::format("{} is not the archive {} locked: the recipe now names another checksum", node.id, d.lock.filename().string()),
                .source  = Config::display_path(d.lock),
                .facts   = { { "package", std::format("{}@{}", node.id, node.version) },
                             { "locked sha256", row->sha256 },
                             { "index sha256", node.sha256 },
                             { "locked snapshot", row->index.empty() ? "unknown" : row->index },
                             { "current snapshot", node.index.empty() ? "unknown" : node.index } },
                .actions = { { "take the current archive and write the lock again", "xlings update " + std::string(node.id.substr(node.id.find(':') + 1)) } },
                .nothingChanged = true,
            });
            return 1;
        }
    }
    return -1;
}


int install_declaring_(const Declaring& d, std::span<const std::string> targets, bool edit_declaration, bool locked,
                       const nlohmann::json* workspace, const RunInstall& run, const SetContext& set_context,
                       const IndexOf& index_of, const EmitRecord& emit, bool verbose, std::string_view unpin) {
    if (locked && workspace)
        if (const int refused = lock_refusal_(d, *workspace); refused >= 0) return refused;
    if (edit_declaration)
        if (const int refused = declaration_writable_(d, targets); refused >= 0) return refused;
    // A package the declaration already constrains, named without a version, is installed as the declaration says.
    std::vector<std::string> asked(targets.begin(), targets.end());
    std::set<std::string> by_name;
    if (edit_declaration)
        for (const auto& t : asked)
            if (platforms::bare(spelled_(t).constraint).empty()) by_name.insert(spelled_(t).name);
    if (d.active && edit_declaration)
        for (auto& t : asked) {
            const auto declared = declared_constraint_(d, t);
            if (!declared) continue;
            const auto said = spelled_(t).constraint;
            const auto platform = platforms::split(*declared).platform;
            if (said.empty()) t += "@" + *declared;
            // Of the platform it is declared for, where the command names a version alone.
            else if (!platform.empty() && platforms::split(said).platform.empty()) t = platforms::stated(t, platform);
        }
    // A package named with a constraint is asked for afresh: the lock does not keep it where it is.
    std::vector<std::string> moving;
    if (!unpin.empty()) moving.emplace_back(unpin);
    for (const auto& t : targets) {
        const auto spelled = spelled_(t);
        if (edit_declaration && !asked_for_(spelled.constraint).empty()) moving.push_back(id_of_(d, spelled));
    }
    set_context(d.phrase, d.active && edit_declaration, d.active ? lock_pins_(d, moving) : std::map<std::string, std::string>{}, std::move(by_name), !unpin.empty());
    if (d.active && edit_declaration) {
        // What each package will be declared as: a constraint typed after `@`; else whatever the install resolves.
        std::map<std::string, std::string> pending;
        std::map<std::string, std::set<std::string>> declarers;   // command -> the packages declared, and asked for
        for (const auto& declared : declared_in_(d)) {
            const auto id = view::lock::normalize(declared.key);
            declarers[id.substr(id.find(':') + 1)].insert(id);
        }
        for (const auto& t : asked) declarers[spelled_(t).name].insert(id_of_(d, spelled_(t)));
        // A package named twice is declared as the first version named: that is the one a version-less scope serves. A
        // command another declared package has is chosen between them by the scope's selection, not declared.
        for (const auto& t : asked) {
            const auto spelled = spelled_(t);
            const auto id = id_of_(d, spelled);
            const auto constraint = asked_for_(spelled.constraint);
            const auto colon = id.find(':');
            const auto value = constraint.empty() || colon == std::string::npos ? constraint : id.substr(0, colon + 1) + constraint;
            pending.try_emplace(spelled.name, declarers.at(spelled.name).size() == 1 ? value : std::string());
        }
        Config::set_declaring(std::move(pending));
    }
    std::vector<InstalledTarget> installed;
    ui::forget_place();
    const int rc = run(asked, installed);
    set_context({}, false, {}, {}, false);
    Config::set_declaring({});
    // The conclusion leaves its closing blank row to the declaration line that follows it.
    const bool concluded = std::ranges::any_of(installed, [](const InstalledTarget& t) { return t.status == "installed"; });
    const bool follows = d.active && edit_declaration;
    if (rc != 0) {
        if (concluded && follows) log::println("");
        return rc;
    }
    if (!d.active) {
        // Said to an agent too: where it landed, and that nothing was declared.
        emit({{"scope", scope_json_(d)}, {"declared", nullptr}, {"lock", nullptr}});
        return 0;
    }
    if (locked)
        if (const int refused = lock_verified_(d, installed, index_of); refused >= 0) return refused;
    bring_project_forward_();
    int wrote = 0;
    // With nothing left to install, each "is already installed" line said the place.
    const bool named = ui::place_said() || (!concluded && !installed.empty());
    const auto record = declare_(d, installed, index_of, verbose, edit_declaration, named, &wrote);
    if (concluded && follows) log::println("");
    if (!record.is_null()) emit(record);
    return wrote;
}

int update_declaring_(const Declaring& d, std::string_view package, const Updating& what,
                      const std::function<int(const std::string& target, bool edit_declaration)>& install) {
    const bool moves = !d.project && what.pinned && what.newer;
    const auto& to = moves ? what.newest : what.within;
    const bool again = what.revision && what.active == to;
    if (what.active != to || moves || again) {
        // A platform the declaration states goes on being stated; another one is kept without a word (InstallContext).
        if (const int rc = install(std::format("{}@{}", package, platforms::with(platforms::bare(to), platforms::word(what.constraint))), moves); rc != 0) return rc;
        if (what.active != to)
            log::changed(std::format("{}: {} -> {}", what.package, what.active.empty() ? "not installed" : what.active, to),
                         std::format("{}@{} in use", what.package, to), what.active.empty() ? "" : "was " + what.active);
        if (again)
            log::changed(std::format("{}@{}: revision {} -> {}", what.package, to, what.revision->first, what.revision->second), std::format("{}@{} in use", what.package, to), "");
        if (!what.active.empty() && what.active != to) log::next(std::format("xlings remove {}@{}", what.name, what.active), "the old version is still here");
    } else if (!what.newer) {
        log::result("{}@{} is already the latest", what.package, to);
    } else {
        log::result("{}@{} is the newest that {} admits ({})", what.package, to, shown_(d), what.constraint);
    }
    if (!moves && what.newer) log::next(std::format("xlings install {}@{}", package, what.newest), "declare and install the newest");
    if (!what.beside.empty()) log::next(std::format("xlings install {}@{}", package, what.beside), std::format("{} is there for {}", platforms::bare(what.beside), platforms::split(what.beside).platform));
    return 0;
}

namespace {

// The file a package is declared in when a SubOS this one is built on declares it and this one's own file does not: its
// removal is that file's to make (D124).
std::optional<std::string> declared_below_(const Declaring& d, std::string_view package) {
    if (!d.project || d.bases.empty()) return std::nullopt;
    const auto key = declared_key_(d, spelled_(package));
    const auto has = [&](const fs::path& file) {
        const auto read = view::read(file);
        if (!read) return false;
        const auto workspace = read->settings.value("workspace", nlohmann::json::object());
        return workspace.contains(key.spelling) || std::ranges::any_of(key.aliases, [&](const std::string& a) { return workspace.contains(a); });
    };
    if (has(d.file)) return std::nullopt;
    for (const auto& base : d.bases)
        if (has(base)) return base.filename().string();
    return std::nullopt;
}

}  // namespace

int remove_declaring_(const Declaring& d, std::string_view package, bool whole_package, const Admitted& admitted, const std::function<std::optional<int>()>& run,
                      const EmitRecord& emit, bool verbose) {
    if (d.active && whole_package)
        if (const auto below = declared_below_(d, package)) {
            diag::emit({
                .code    = "scope.declaration_not_writable",
                .summary = std::format("{} is declared by {}, which {} is built on, so it is not removed from here", package, *below, d.name),
                .source  = Config::display_path(d.file),
                .facts   = { { "why", std::format("a SubOS runs what the files it is built on declare; take {} out of {} (or remove it from the SubOS that declares it)", package, *below) } },
                .actions = {{ "remove it without touching a declaration", std::format("xlings remove --no-declare {}", package) }},
                .nothingChanged = true,
            });
            return 1;
        }
    // A version taken away can be the one the declaration names. A person's own SubOS then no longer declares the
    // package, as after a removal of the whole of it; a project's file is its people's to change, and is named.
    const auto declared = whole_package || !d.active ? std::nullopt : declared_constraint_(d, package);
    const auto met = [&] { return declared && admitted(std::string(package.substr(0, package.find('@'))), *declared); };
    const bool before = met();
    ui::forget_place();
    const auto rc = run();
    if (rc.value_or(0) != 0 || !rc || !d.active) return rc.value_or(0);
    if (!whole_package) {
        if (!before || met()) return 0;
        if (d.project) {
            ui::print_note("still declared in " + place_(d));
            return 0;
        }
    }
    int wrote = 0;
    const auto record = undeclare_(d, package, verbose, ui::place_said(), &wrote);
    if (!record.is_null()) emit(record);
    return wrote;
}

}  // namespace xlings::cli
