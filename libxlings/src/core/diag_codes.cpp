module xlings.core.diag.codes;

import std;
import luban.diag;

namespace xlings::diag::codes {

namespace {

constexpr auto Note = Level::Note;
constexpr auto Warn = Level::Warn;
constexpr auto Error = Level::Error;
constexpr auto Elsewhere = Reach::Elsewhere;

// A row's ways are every way its sites can offer; a site offers those its situation has.
const std::vector<Row>& rows_() {
    static const std::vector<Row> rows = [] {
        std::vector<Row> r {
            { "cli.bad_interactive", {Error}, "the value given to --interactive is not true or false",
              {{"set one", "xlings config --interactive false"}}, "DiagActions.Settings" },
            { "cli.bad_theme", {Error}, "the theme named is neither a theme of this home nor a file",
              {{"see them", "xlings config --theme list"}}, "DiagActions.Settings" },
            { "cli.bad_ui_mode", {Error}, "the value given to --ui-mode is not a UI mode",
              {{"set one", "xlings config --ui-mode tui"},
               {"for one command", "xlings --ui-mode tui list"}}, "DiagActions.Settings" },
            { "cli.setting_declared", {Error}, "a setting the home's xlings.toml declares; written by `config`, it would not take effect, so nothing changed",
              {{"see the settings in effect, and the file", "xlings config"}}, "DiagActions.Settings" },
            { "cli.setting_needs_value", {Error}, "a setting was given without a value, and nobody can choose one; nothing changed",
              {{"set one", "xlings config --{setting} {value}"},
               {"or choose from a list", "xlings config --interactive true"}}, "DiagActions.Settings" },
            { "cli.bad_update_notice", {Error}, "the value given to --update-notice is not true or false",
              {{"set one", "xlings config --update-notice false"}}, "DiagActions.Settings" },
            { "cli.bad_index_ttl", {Error}, "the value given to --index-ttl is not a number of seconds",
              {{"set one", "xlings config --index-ttl 600"}}, "DiagActions.Settings" },
            { "cli.needs_confirmation", {Error}, "a command that needs a yes was run where nobody can answer; nothing changed",
              {{"to proceed", "xlings remove {package} --subos {subos} -y"},
               {"to proceed", "xlings remove {package} --subos {subos} --force -y"},
               {"to proceed", "xlings remove {package} --older-than {version} -y"},
               {"to proceed", "xlings remove {package} --unused -y"}}, "DiagActions.Remove" },
            { "env.grant_not_allowed", {Error}, "a SubOS's [policy] asks for a grant its preset does not allow (`locked` allows none); the file is refused before anything changes",
              {{"see the SubOSes and their levels", "xlings subos list"}}, "DiagActions.Scope" },
            { "env.dependency_conflict", {Error}, "two files of a project (xlings.<name>.toml and the SubOS it is built on) hold a package or a variable to values that cannot both stand; nothing acts on that SubOS until its file says which",
              {{"see the project's SubOSes", "xlings subos list"}}, "DiagActions.Scope" },
            { "env.isolation_unavailable", {Error}, "a scope declares a [policy] and nothing on this machine can hold its programs to it; they do not start, never unconfined",
              {{"see what this machine can enforce", "xlings self doctor --isolation"},
               {"install a sandbox backend", "xlings install bwrap", Elsewhere}}, "DiagActions.Scope" },
            { "scope.declaration_pending", {Warn}, "a project's [envs] or [policy] changed since its last install; its programs run with what that install took until the next one",
              {{"take the declaration", "xlings install"}}, "DiagActions.Scope" },
            { "scope.declaration_unreadable", {Error}, "a project's or a home SubOS's xlings.toml cannot be used (not TOML, a key it does not have, a section this xlings does not apply); nothing acts on that scope",
              {{"act on the home's SubOS instead", "xlings {command} -g"},
               {"outside this project", "cd {directory}", Elsewhere}}, "DiagActions.Scope" },
            { "scope.state_rebuilt", {Note}, "a project's state (its .xlings/.xlings.json, what its installs registered) could not be read: it is kept beside itself as .unreadable and rebuilt, each install registering its package again from the store", {}, {} },
            { "scope.legacy_project_file", {Note}, "a project's .xlings.json: xlings.toml was written from it, or it is no longer read beside one, or a key of it has no place in xlings.toml", {}, {} },
            { "self.downgraded", {Note}, "the home was last upgraded by a newer xlings than this one",
              {{"back to it", "xlings use xlings {version}"},
               {"the newest", "xlings self update", Elsewhere}}, "DiagActions.Upgrade" },
            { "self.upgrade_pending", {Warn}, "the upgrade of the home left problems it could not fix by itself",
              {{"fix", "xlings self doctor --fix"},
               {"details", "xlings self doctor"},
               {"or go back", "xlings use xlings {version}"}}, "DiagActions.Upgrade" },
            { "subos.interactive_in_agent_mode", {Error}, "`subos use` would open an interactive shell, and agent mode never waits",
              {{"run a command in it", "xlings subos exec {subos} -- xlings list"},
               {"keep a session", "xlings subos start {subos}"}}, "DiagActions.AgentSession" },
            { "subos.luban_tier", {Error}, "a root's or a machine's operation is its owner's, Luban's: xlings does not make, present, roll back, export or boot a root",
              {{"with luban", "{command}", Elsewhere},
               {"install luban first", "xlings install luban"}}, "DiagActions.Scope" },
            { "subos.needs_admin", {Error}, "a user of a system asked for what changes it for every user; nothing changed",
              {{"as the administrator", "sudo xlings {command}", Elsewhere}}, "DiagActions.Situation" },
            { "subos.no_broker", {Error}, "the store is read-only here and the host has no broker to write it; nothing changed",
              {{"on the host, a newer luban", "luban upgrade", Elsewhere},
               {"for yourself, without sudo", "xlings {command}", Elsewhere}}, "DiagActions.Situation" },
            { "subos.owner_only", {Error}, "only the owner of the store, on the host, can do this",
              {{"as the owner, on the host", "xlings {command}", Elsewhere}}, "DiagActions.Situation" },
            { "theme.bad_color", {Warn}, "a colour in the theme file is not a colour; the rest of it is used",
              {{"go back to default", "xlings config --theme default"}}, "DiagActions.Theme" },
            { "theme.bad_json", {Warn}, "the theme file is not JSON; the default theme is used",
              {{"go back to default", "xlings config --theme default"}}, "DiagActions.Theme" },
            { "theme.not_found", {Warn}, "the configured theme file is not there; the default theme is used",
              {{"list what is available", "xlings config --theme list"},
               {"go back to default", "xlings config --theme default"}}, "DiagActions.Theme" },
            { "theme.unknown_slot", {Warn}, "the theme file names a colour slot there is not; the rest of it is used",
              {{"go back to default", "xlings config --theme default"}}, "DiagActions.Theme" },
            { "theme.unreadable", {Warn}, "the theme file could not be read; the default theme is used",
              {{"go back to default", "xlings config --theme default"}}, "DiagActions.Theme" },
            { "ui.interactive_first_run", {Note}, "the first question asked inline says how to turn questions off",
              {{"turn it off", "xlings config --interactive false"}}, "DiagActions.FirstRun" },
            { "ui.mode_degraded", {Note}, "the frontend asked for cannot run here; another one is used", {}, {} },
            { "xim.ambiguous_target", {Error}, "a name matches more than one package, and nobody can choose; nothing changed",
              {{"name one", "xlings install {package}"},
               {"name one", "xlings info {package}"},
               {"the rest", "xlings search {name}"}}, "DiagActions.Index" },
            { "xim.archives_unavailable", {Error}, "archives an offline install needs are in no source it may use",
              {{"write them on a machine with a network", "xlings download {packages} --to ./xlings-bundle --with-index", Elsewhere},
               {"then install from that directory here", "xlings install --from ./xlings-bundle {packages}"},
               {"or name a directory that holds them", "xlings config --add-archives ./xlings-bundle"}}, "DiagActions.Bundle" },
            { "xim.download_not_carried", {Warn}, "a bundle does not carry what an install takes from elsewhere",
              {{"install them where a network is", "xlings install {package}", Elsewhere}}, "DiagActions.Bundle" },
            { "xim.download_refused", {Error}, "a package cannot be downloaded for the host asked; nothing was written",
              {{"choose another version or host", "xlings info {package} --all-versions"}}, "DiagActions.Bundle" },
            { "xim.namespace_priority", {Note}, "a name several indexes provide was taken from the one ranked first",
              {{"pick the other", "xlings install {package}"}}, "DiagActions.Index" },
            { "xim.overlay_identical", {Note}, "a local recipe is the same as its index's; nothing was added",
              {{"install it", "xlings install {package}"}}, "DiagActions.Index" },
            { "xim.overlay_refused", {Error}, "a local recipe is not added",
              {{"install the index's", "xlings install {package}"}}, "DiagActions.Index" },
            { "xim.remove_absent", {Warn}, "the package is not installed in this subos; nothing to remove",
              {{"see what is here", "xlings list"},
               {"remove it there", "xlings remove {package} --subos {subos}"},
               {"remove it everywhere", "xlings remove {package} --all-subos"}}, "DiagActions.Remove" },
            { "xim.remove_system", {Warn}, "a user of a system asked to remove what the system provides",
              {{"remove it for every user", "sudo xlings remove {package}", Elsewhere}}, "DiagActions.SystemView" },
            { "xim.subos_absent", {Error}, "the subos named does not exist; nothing was installed",
              {{"see the subos there are", "xlings subos list"},
               {"make it", "xlings subos new {subos}"}}, "DiagActions.Remove" },
            { "xim.subos_unreadable", {Note}, "some subos could not be read and are left out of the list",
              {{"see why", "xlings self doctor"}}, "DiagActions.Index" },
            { "xim.uninstall_hook_failed", {Note, Warn}, "a package's uninstall hook failed; its state is withdrawn",
              {{"finish anyway", "xlings remove {package} --force -y"}}, "DiagActions.Remove" },
            { "xim.uninstall_recipe_unavailable", {Note}, "no index has the package's recipe; it was removed directly", {}, {} },
            { "xself.kept_existing", {Note}, "nobody could answer, so `self install` kept the existing data and subos",
              {{"to replace them, run it where you can answer", "xlings self install", Elsewhere}}, "DiagActions.SelfInstall" },
            { "xself.needs_confirmation", {Error}, "`self install` would overwrite an installation, and nobody can answer",
              {{"run it where you can answer", "xlings self install", Elsewhere}}, "DiagActions.SelfInstall" },
            { "xvm.no_active_version", {Error}, "a program is installed in this subos, and no version of it is active",
              {{"pick one", "xlings use {program} {version}"}}, "DiagActions.Versions" },
            { "xvm.not_in_subos", {Error, Warn}, "a program is not installed in this subos",
              {{"set this project up", "xlings install"},
               {"set this SubOS up", "xlings install"},
               {"use it there", "cd {directory}", Elsewhere},
               {"or install here", "xlings install -g {package}"},
               {"or find the package", "xlings search {program}"},
               {"install it here", "xlings install {package}"},
               {"find the package that provides it", "xlings search {program}"},
               {"see every subos", "xlings use {program} --all"}}, "DiagActions.Versions" },
            { "scope.not_in_subos", {Error}, "a program this SubOS does not declare is run while it takes nothing from the shell's SubOS (a declared [policy], XLINGS_CLOSED=1, an entered SubOS); the home has it",
              {{"declare it in this SubOS", "xlings install {package}"},
               {"or in the shell's home SubOS", "xlings install -g {package}"}}, "DiagActions.Scope" },
            { "xvm.constraint_unsatisfied", {Error}, "a constraint (a declared one, or one typed after `@`) that no version of an existing package meets; nothing changed",
              {{"refresh the index", "xlings update"},
               {"take the newest", "xlings install {package}@{version}"}}, "DiagActions.Scope" },
            { "scope.declaration_not_writable", {Error}, "an install or remove would write xlings.toml and cannot (the file or its directory is read-only, or the entry is written in a form a command does not rewrite); said before anything is installed",
              {{"install it without declaring it", "xlings install --no-declare {package}"}}, "DiagActions.Scope" },
            { "scope.lock_stale", {Error}, "--locked, or a program that reads the files without writing them (install_declared), and xlings.lock does not satisfy xlings.toml (a declared package without a row, a constraint the locked version no longer meets, or no rows for this platform); nothing resolves again",
              {{"resolve again and write the lock", "xlings install"}}, "DiagActions.Scope" },
            { "scope.lock_unreproducible", {Error}, "--locked, and a recipe now names another checksum than the one the lock recorded for an archive; the lock stays as it is",
              {{"take the current archive and write the lock again", "xlings update {package}"}}, "DiagActions.Scope" },
            { "scope.lock_created", {Note}, "xlings.lock is written for the first time; it goes into version control with xlings.toml",
              {}, "DiagActions.Scope" },
            { "xvm.pinned_version_missing", {Error, Warn}, "the version a declaration selects is not installed",
              {{"set this project up", "xlings install"},
               {"set this SubOS up", "xlings install"},
               {"install the pinned one", "xlings install {package}"},
               {"find the package that provides it", "xlings search {program}"},
               {"if the package shares the name", "xlings install {program}@{version}"}}, "DiagActions.Versions" },
            { "xvm.pinned_by_declaration", {Error}, "a use would select a version the declaration of its scope (the project's, or the SubOS's) does not pin; it would never run, so nothing changed",
              {{"change the declaration and install it", "xlings install {program}@{version}"},
               {"or in the shell's SubOS instead", "xlings use {program} {version} -g"}}, "DiagActions.Versions" },
            { "xvm.use_breaks_dependent", {Error}, "a use would leave a version that follows this package outside the range it requires; nothing changed",
              {{"use a version every dependent allows", "xlings use {program} {version}"},
               {"or switch anyway", "xlings use {program} {version} --force"},
               {"or switch in a new SubOS made from this one", "xlings subos new {name} --from {current}", Elsewhere}}, "DiagActions.Versions" },
            { "xvm.unknown_target", {Error}, "a name this home has no versions of",
              {{"install it", "xlings install {name}"},
               {"search", "xlings search {name}"}}, "DiagActions.Versions" },
        };
        std::ranges::sort(r, {}, &Row::code);
        return r;
    }();
    return rows;
}

}  // namespace

std::span<const Row> table() { return rows_(); }

const Row* find(std::string_view code) {
    const auto& rows = rows_();
    const auto it = std::ranges::find(rows, code, &Row::code);
    return it == rows.end() ? nullptr : &*it;
}

}  // namespace xlings::diag::codes
