# Diagnostic codes

<!-- Generated from `xlings --diagnostic-codes-json` (the code table,
     libxlings/src/core/diag_codes.cpp); do not edit by hand. Regenerate with:
       python3 tests/unit/scripts/test_generated_diagnostic_codes.py \
         --xlings <path-to-xlings> --write
-->

Every code a diagnostic of xlings carries ([Diagnostics](../specs/diagnostics.md)): its level, what it means, and its ways out. A way's command is shown with `{...}` where the diagnostic fills in what it knows. *Here* runs where the diagnostic was shown; *elsewhere* where its label says (the administrator, the host, a terminal someone answers, a machine with a network). `XLINGS_TRACE=diag` prints each diagnostic's whole record.

| Code | Level | Meaning | Ways out |
|---|---|---|---|
| `cli.bad_hook_boundary` | error | the value given to --hook-boundary is neither `held` nor `off` | set one: `xlings config --hook-boundary held` |
| `cli.bad_icons` | error | the value given to --icons is not an icon set | set one: `xlings config --icons auto` |
| `cli.bad_index_ttl` | error | the value given to --index-ttl is not a number of seconds | set one: `xlings config --index-ttl 600` |
| `cli.bad_interactive` | error | the value given to --interactive is not true or false | set one: `xlings config --interactive false` |
| `cli.bad_theme` | error | the theme named is neither a theme of this home nor a file | see them: `xlings config --theme list` |
| `cli.bad_ui_mode` | error | the value given to --ui-mode is not a UI mode | set one: `xlings config --ui-mode tui`<br>for one command: `xlings --ui-mode tui list` |
| `cli.bad_update_notice` | error | the value given to --update-notice is not true or false | set one: `xlings config --update-notice false` |
| `cli.needs_confirmation` | error | a command that needs a yes was run where nobody can answer; nothing changed | to proceed: `xlings remove {package} --subos {subos} -y`<br>to proceed: `xlings remove {package} --subos {subos} --force -y`<br>to proceed: `xlings remove {package} --older-than {version} -y`<br>to proceed: `xlings remove {package} --unused -y` |
| `cli.setting_declared` | error | a setting the home's xlings.toml declares; written by `config`, it would not take effect, so nothing changed | see the settings in effect, and the file: `xlings config` |
| `cli.setting_needs_value` | error | a setting was given without a value, and nobody can choose one; nothing changed | set one: `xlings config --{setting} {value}`<br>or choose from a list: `xlings config --interactive true` |
| `env.dependency_conflict` | error | two files of a project (xlings.<name>.toml and the SubOS it is built on) hold a package or a variable to values that cannot both stand; nothing acts on that SubOS until its file says which | see the project's SubOSes: `xlings subos list` |
| `env.grant_not_allowed` | error | a SubOS's [policy] asks for a grant its preset does not allow (`locked` allows none); the file is refused before anything changes | see the SubOSes and their levels: `xlings subos list` |
| `env.isolation_unavailable` | error | a scope declares a [policy] and nothing on this machine can hold its programs to it; they do not start, never unconfined | see what this machine can enforce: `xlings self doctor --isolation`<br>set this machine up for it, once: `xlings self doctor --isolation --fix` (elsewhere) |
| `scope.declaration_not_writable` | error | an install or remove would write xlings.toml and cannot (the file or its directory is read-only, or the entry is written in a form a command does not rewrite); said before anything is installed | install it without declaring it: `xlings install --no-declare {package}` |
| `scope.declaration_pending` | warn | a project's [envs] or [policy] changed since its last install; its programs run with what that install took until the next one | take the declaration: `xlings install` |
| `scope.declaration_unreadable` | error | a project's or a home SubOS's xlings.toml cannot be used (not TOML, a key it does not have, a section this xlings does not apply); nothing acts on that scope | act on the home's SubOS instead: `xlings {command} -g`<br>outside this project: `cd {directory}` (elsewhere) |
| `scope.legacy_project_file` | note | a project's .xlings.json: xlings.toml was written from it, or it is no longer read beside one, or a key of it has no place in xlings.toml | — |
| `scope.lock_created` | note | xlings.lock is written for the first time; it goes into version control with xlings.toml | — |
| `scope.lock_stale` | error | --locked, or a program that reads the files without writing them (install_declared), and xlings.lock does not satisfy xlings.toml (a declared package without a row, a constraint the locked version no longer meets, or no rows for this platform); nothing resolves again | resolve again and write the lock: `xlings install` |
| `scope.lock_unreproducible` | error | --locked, and a recipe now names another checksum than the one the lock recorded for an archive; the lock stays as it is | take the current archive and write the lock again: `xlings update {package}` |
| `scope.not_in_subos` | error | a program this SubOS does not declare is run while it takes nothing from the shell's SubOS (a declared [policy], XLINGS_CLOSED=1, an entered SubOS); the home has it | declare it in this SubOS: `xlings install {package}`<br>or in the shell's home SubOS: `xlings install -g {package}` |
| `scope.shell_elsewhere` | note | an install went into the project's SubOS from a shell that is in another one, whose PATH does not lead to it | enter it: `xlings subos use`<br>or install here: `xlings install {package} -g` |
| `scope.state_rebuilt` | note | a project's state (its .xlings/.xlings.json, what its installs registered) could not be read: it is kept beside itself as .unreadable and rebuilt, each install registering its package again from the store | — |
| `self.downgraded` | note | the home was last upgraded by a newer xlings than this one | back to it: `xlings use xlings {version}`<br>the newest: `xlings self update` (elsewhere) |
| `self.upgrade_pending` | warn | the upgrade of the home left problems it could not fix by itself | fix: `xlings self doctor --fix`<br>details: `xlings self doctor`<br>or go back: `xlings use xlings {version}` |
| `subos.interactive_in_agent_mode` | error | `subos use` would open an interactive shell, and agent mode never waits | run a command in it: `xlings subos exec {subos} -- xlings list`<br>keep a session: `xlings subos start {subos}` |
| `subos.luban_tier` | error | a root's or a machine's operation is its owner's, Luban's: xlings does not make, present, roll back, export or boot a root | with luban: `{command}` (elsewhere)<br>install luban first: `xlings install luban` |
| `subos.needs_admin` | error | a user of a system asked for what changes it for every user; nothing changed | as the administrator: `sudo xlings {command}` (elsewhere) |
| `subos.no_broker` | error | the store is read-only here and the host has no broker to write it; nothing changed | on the host, a newer luban: `luban upgrade` (elsewhere)<br>for yourself, without sudo: `xlings {command}` (elsewhere) |
| `subos.owner_only` | error | only the owner of the store, on the host, can do this | as the owner, on the host: `xlings {command}` (elsewhere) |
| `theme.bad_color` | warn | a colour in the theme file is not a colour; the rest of it is used | go back to default: `xlings config --theme default` |
| `theme.bad_json` | warn | the theme file is not JSON; the default theme is used | go back to default: `xlings config --theme default` |
| `theme.not_found` | warn | the configured theme file is not there; the default theme is used | list what is available: `xlings config --theme list`<br>go back to default: `xlings config --theme default` |
| `theme.unknown_slot` | warn | the theme file names a colour slot there is not; the rest of it is used | go back to default: `xlings config --theme default` |
| `theme.unreadable` | warn | the theme file could not be read; the default theme is used | go back to default: `xlings config --theme default` |
| `ui.interactive_first_run` | note | the first question asked inline says how to turn questions off | turn it off: `xlings config --interactive false` |
| `ui.mode_degraded` | note | the frontend asked for cannot run here; another one is used | — |
| `xim.ambiguous_target` | error | a name matches more than one package, and nobody can choose; nothing changed | name one: `xlings install {package}`<br>name one: `xlings info {package}`<br>the rest: `xlings search {name}` |
| `xim.archives_unavailable` | error | archives an offline install needs are in no source it may use | write them on a machine with a network: `xlings download {packages} --to ./xlings-bundle --with-index` (elsewhere)<br>then install from that directory here: `xlings install --from ./xlings-bundle {packages}`<br>or name a directory that holds them: `xlings config --add-archives ./xlings-bundle` |
| `xim.download_not_carried` | warn | a bundle does not carry what an install takes from elsewhere | install them where a network is: `xlings install {package}` (elsewhere) |
| `xim.download_refused` | error | a package cannot be downloaded for the host asked; nothing was written | choose another version or host: `xlings info {package} --all-versions` |
| `xim.namespace_priority` | note | a name several indexes provide was taken from the one ranked first | pick the other: `xlings install {package}` |
| `xim.overlay_identical` | note | a local recipe is the same as its index's; nothing was added | install it: `xlings install {package}` |
| `xim.overlay_refused` | error | a local recipe is not added | install the index's: `xlings install {package}` |
| `xim.project_index_in_view` | error | in a sandbox or a system over this computer's store, a package of an index the project names itself: its recipes are not run outside, where the store is written | outside, in the project's directory: `xlings install` (elsewhere) |
| `xim.remove_absent` | warn | the package is not installed in this subos; nothing to remove | see what is here: `xlings list`<br>remove it there: `xlings remove {package} --subos {subos}`<br>remove it everywhere: `xlings remove {package} --all-subos` |
| `xim.remove_system` | warn | a user of a system asked to remove what the system provides | remove it for every user: `sudo xlings remove {package}` (elsewhere) |
| `xim.subos_absent` | error | the subos named does not exist; nothing was installed | see the subos there are: `xlings subos list`<br>make it: `xlings subos new {subos}` |
| `xim.subos_unreadable` | note | some subos could not be read and are left out of the list | see why: `xlings self doctor` |
| `xim.uninstall_hook_failed` | note, warn | a package's uninstall hook failed; its state is withdrawn | finish anyway: `xlings remove {package} --force -y` |
| `xim.uninstall_recipe_unavailable` | note | no index has the package's recipe; it was removed directly | — |
| `xself.kept_existing` | note | nobody could answer, so `self install` kept the existing data and subos | to replace them, run it where you can answer: `xlings self install` (elsewhere) |
| `xself.needs_confirmation` | error | `self install` would overwrite an installation, and nobody can answer | run it where you can answer: `xlings self install` (elsewhere) |
| `xself.no_release_here` | error | `self install` was started from a program that is in no release package | make a home with this program, in the directory XLINGS_HOME names: `xlings self init` |
| `xvm.constraint_unsatisfied` | error | a constraint (a declared one, or one typed after `@`) that no version of an existing package meets; nothing changed | fetch the newest index: `xlings update`<br>take the newest: `xlings install {package}@{version}` |
| `xvm.no_active_version` | error | a program is installed in this subos, and no version of it is active | pick one: `xlings use {program} {version}` |
| `xvm.not_in_subos` | error, warn | a program is not installed in this subos | set this project up: `xlings install`<br>set this SubOS up: `xlings install`<br>use it there: `cd {directory}` (elsewhere)<br>or install here: `xlings install -g {package}`<br>or find the package: `xlings search {program}`<br>install it here: `xlings install {package}`<br>find the package that provides it: `xlings search {program}`<br>see every subos: `xlings use {program} --all` |
| `xvm.pinned_by_declaration` | error | a use would select a version the declaration of its scope (the project's, or the SubOS's) does not pin; it would never run, so nothing changed | change the declaration and install it: `xlings install {program}@{version}`<br>or in the shell's SubOS instead: `xlings use {program} {version} -g` |
| `xvm.pinned_version_missing` | error, warn | the version a declaration selects is not installed | set this project up: `xlings install`<br>set this SubOS up: `xlings install`<br>install the pinned one: `xlings install {package}`<br>find the package that provides it: `xlings search {program}`<br>if the package shares the name: `xlings install {program}@{version}` |
| `xvm.unknown_target` | error | a name this home has no versions of | install it: `xlings install {name}`<br>search: `xlings search {name}` |
| `xvm.use_breaks_dependent` | error | a use would leave a version that follows this package outside the range it requires; nothing changed | use a version every dependent allows: `xlings use {program} {version}`<br>or switch anyway: `xlings use {program} {version} --force`<br>or switch in a new SubOS made from this one: `xlings subos new {name} --from {current}` (elsewhere) |
| `xvm.version_not_installed` | error | a program is asked for in a version this home does not have; nothing changed | install it: `xlings install {program}@{version}`<br>every version there is: `xlings info {program} --all` |
