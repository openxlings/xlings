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
import xlings.core.subos.root;
import luban.subos.roles;
import luban.subos.home_view;
import xlings.core.view.declaration;
import xlings.core.view.scope;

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
    if (const auto& why = Config::project_declaration_error(); !why.empty()) {
        std::vector<diag::Action> ways;
        // -g: the home's environment, which the project is not (install, remove, use take it).
        if ((words.front() == "install" || words.front() == "remove" || words.front() == "use") && words.size() > 1)
            ways.push_back({ "act on the home's environment instead", line + " -g" });
        ways.push_back(outside);
        diag::emit({
            .code    = "scope.declaration_unreadable",
            .summary = "this project's xlings.toml cannot be used, so nothing acts on the project",
            .source  = Config::display_path(Config::project_declaration()),
            .facts   = { { "why", why } },
            .actions = std::move(ways),
            .nothingChanged = true,
        });
        return 1;
    }
    const auto& base = Config::project_base();
    if (base.kind != view::Base::Kind::Named) return -1;
    std::error_code ec;
    if (!std::filesystem::is_directory(luban::subos::HomeView{Config::paths().homeDir}.instance(base.name), ec)) {
        diag::emit({
            .code    = "xim.subos_absent",
            .summary = std::format("subos '{}', this project's base, does not exist", base.name),
            .source  = Config::display_path(Config::project_declaration()),
            .actions = { { "see the subos there are", "xlings subos list" },
                         { "make it", std::format("xlings subos new {}", base.name) } },
            .nothingChanged = true,
        });
        return 1;
    }
    if (::xlings::subos_root::kind_of(Config::paths().homeDir, base.name) == ::luban::subos::roles::Kind::Rootfs) {
        diag::emit({
            .code    = "scope.base_not_overlay",
            .summary = std::format("'{}' is a Luban system; a project stacks only on an overlay environment", base.name),
            .source  = Config::display_path(Config::project_declaration()),
            .actions = { { "work in the system with luban", owner::command("enter", base.name) } },
            .nothingChanged = true,
        });
        return 1;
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
    diag::emit({
        .code    = "scope.declaration_unreadable",
        .summary = "this environment's xlings.toml cannot be used, so nothing acts on it",
        .source  = Config::display_path(broken->file),
        .facts   = { { "why", broken->why } },
        .nothingChanged = true,
    });
    return 1;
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
        diag::emit({
            .level   = diag::Level::Note,
            .code    = "scope.legacy_project_file",
            .summary = std::format("xlings.toml is not written: '{}' in .xlings.json has no place in it, so "
                                   ".xlings.json stays this project's declaration", text.error()),
            .source  = Config::display_path(legacy),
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

}  // namespace xlings::cli
