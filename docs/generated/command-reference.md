# Generated Command Reference

<!-- Generated from `xlings --command-reference-json`; do not edit by hand.
     Regenerate with:
       python3 tests/unit/scripts/test_generated_command_reference.py \
         --xlings <path-to-xlings> --write
-->

`xlings --help` lists the common commands; `(more)` marks what `xlings --help --all` adds.
Effect is what a command may do to the world (`read`, `reversible`, `irreversible`,
`external`), scope where (`home`, `subos`, `host`). Every command answers `--agent-skill-doc`.

## `xlings`

Universal package management with SubOS isolation

Options: `-h, --help` — Show help for the selected command; `--version` — Show version; `--agent-skill-doc` — Print how an agent uses the selected command; `-y, --yes` — Skip confirmation prompts; `--agent` — Use stable plain-text output; `-v, --verbose` — Enable verbose output; `-q, --quiet` — Suppress non-essential output; `--ui-mode <MODE>` — Frontend for this run (cli/tui/auto); `--home <DIR>` — Use this home for this run only, as XLINGS_HOME does; `--system <OS-ARCH>` — Act on the home of another system beneath this one (linux-aarch64, linux-x86_64, macosx-arm64, windows-x86_64); `--at <DIR>` — With --system, when that home is made: where it lies in its own system

## `xlings install [packages]...`

Install packages

Effect: `reversible`; scope: `subos`

Options: `-g, --global` — Install into the shell's home SubOS, not into this project; `-u, --use` — Activate installed version; `--locked` — Install what xlings.lock says and refuse when it does not satisfy xlings.toml, resolving nothing again; `--no-declare` — Install without writing xlings.toml or xlings.lock; `--platform <NAME>` — Take it from this platform: openkal, host, linux, macosx or windows; default the order of the environment; `--reconfig` — Run the configuration step again, even where it already ran; `--subos <NAME>` — Install into this subos instead of the current one; `--system` — Install into the system layer (/xlings): every user of this machine gets it; `--from <DIR>` — Take archives from DIR first and resolve with the index snapshots it carries (xlings download --to)

## `xlings download [packages]...` (more)

Write the archives packages need, and the indexes that name them, to a directory

Effect: `external`; scope: `host`

Options: `--to <DIR>` — The directory they are written to (required); `--with-index` — Also write a snapshot of every index that resolved them; `--platform <NAME>` — Take them from this platform: openkal, host, linux, macosx or windows; default the host's own, then openkal; `--host <OS-ARCH>` — The host they are for (linux-x86_64, macosx-arm64, windows-x86_64); default this one

## `xlings remove <package> [version]`

Remove a package

Effect: `irreversible`; scope: `subos`

Options: `-g, --global` — Act on the shell's home SubOS, not on this project; `--no-declare` — Remove it without taking it out of xlings.toml and xlings.lock; `--platform <NAME>` — The release of this platform (openkal, host, linux, macosx, windows), where a version is here of several; `--force` — Remove even if packages depend on it, the recipe is gone, or its uninstall hook fails; `--all` — Remove every installed version, not just the active one; `--all-subos` — Remove from every subos that has it installed; `--subos <NAME>` — Act on this SubOS only, instead of the current one (in a project: its xlings.<name>.toml, before a home SubOS of that name); `--unused` — Remove every installed version that no SubOS or project uses; `--older-than <VERSION>` — Remove every installed version older than VERSION that nothing uses; `--dry-run` — With --unused or --older-than: list what would be removed, and change nothing

## `xlings update [package] [version]`

Update package index or package

Effect: `reversible`; scope: `home`

Options: `--platform <NAME>` — Move it to this platform: openkal, host, linux, macosx or windows; default the one it is of

## `xlings search [keyword]`

Search for packages

Effect: `read`; scope: `home`

Options: `--category <NAME>` — Only packages in this category (luban-desktop: the desktops); `--json` — Print the result as JSON on stdout (packages)

## `xlings list [filter]`

List installed packages

Effect: `read`; scope: `subos`

Options: `-a, --all` — Show every subos; `--subos <NAME>` — List this SubOS's packages, instead of the current one's; `--json` — Print the result as JSON on stdout (installed_packages)

## `xlings info <package> [version]`

Show package information

Effect: `read`; scope: `home`

Options: `-a, --all` — Show everything: all versions, dependencies, paths and bindings; `--all-versions` — Show every available version; `--platform <NAME>` — What it has for this platform: openkal, host, linux, macosx or windows; `--json` — Print the result as JSON on stdout (package_info)

## `xlings why <package> [dep]` (more)

Show why a dependency resolved to the version it did

Effect: `read`; scope: `subos`

Options: `--json` — Print the result as JSON on stdout (resolutions)

## `xlings use <target> [version]`

Switch tool version

Effect: `reversible`; scope: `subos`

Options: `-a, --all` — Show every subos; `--strict` — Require a coherent release; `--platform <NAME>` — The release of this platform (openkal, host, linux, macosx, windows); the version stays unless one is named; `--force` — Switch although a version that follows this tool would be left outside its range; `-g, --global` — Switch in the shell's SubOS, not the project's

## `xlings config`

Show or modify configuration

Effect: `reversible`; scope: `home`

Options: `--lang <LANG>` — Set language; `--mirror <MIRROR>` — Set mirror; `--runtime <LIBC@VERSION>` — Pin this home's default runtime (glibc@2.44.3), or follow the newest installed (glibc@latest); `--ui-mode <MODE>` — Set UI mode (cli/tui/auto); `--theme <THEME>` — Set colour theme (name, path, or list); `--icons <SET>` — Set the icons a terminal shows: auto (the theme's), line, block or ascii; `--hook-boundary <WORD>` — What the hooks of packages write: held (what they are for) or off (what you may write); `--interactive <BOOL>` — Inline prompts in tui mode; `--update-notice <BOOL>` — Say when a newer xlings is published; `--index-ttl <SECONDS>` — How long after a check `update <package>` takes the index as current (default 600; 0: always check); `--add-xpkg <FILE>` — Add package recipe; `--list-xpkg` — List local recipes and how they relate to the synced index; `--remove-xpkg <NAME>` — Remove one local recipe; `--clear-xpkg <all|stale|refused>` — Remove local recipes (all; stale = identical/behind the synced index; refused = the catalog does not take them); `--index-repo <NS:URL>` — Add index repository; `--rm-index-repo <NAME>` — Remove index repository; `--add-archives <DIR>` — Add a directory whose files are taken by content before the network; `--rm-archives <DIR>` — Remove an archive directory; `--env <NAME=VALUE>` — Set a variable of the SubOS for every program run in it; `--prepend-env <NAME=VALUE>` — Put VALUE in front of a list variable (PATH-like) for every program run in the SubOS; `--unset-env <NAME>` — Remove a variable the SubOS sets; `--envs` — List the SubOS's variables: its own and its packages'; `--subos <NAME>` — With the --env options: this SubOS instead of the current one; `-g, --global` — With the --env options: the SubOS the shell is in, not the project's

## `xlings subos`

Manage SubOSes

Effect: `irreversible`; scope: `home`

## `xlings subos new [name]`

Create a SubOS; with --project a project's xlings.toml, or with a name a SubOS of the project beside it (xlings.<name>.toml)

Effect: `reversible`; scope: `home`

Options: `--project [DIR]` — Make this directory (or DIR) a project: write its xlings.toml; with a name, write xlings.<name>.toml, built on it; `--sandbox [PRESET]` — Declare its isolation once: dev (default), private or locked; `--storage <MODE>` — shared, tmpfs or image; `--image-size <SIZE>` — Image size; `--from <SOURCE>` — Fork source; `--runtime <SPEC>` — Runtime binding, e.g. glibc@2.44; `--rootfs` — A root, with --owner: its owner declares it; `--owner <JSON>` — The instance's owner file, as its owner wrote it; placed where the instance lives before its template's packages; `--proxy <URL>` — Its network goes only through this SOCKS5h proxy, from the first entry; `--domain <HOME>` — Build a rootfs at this logical home prefix in an owned namespace; `--domain-if-possible <HOME>` — As --domain where this host can build in a private namespace; otherwise in this home's prefix, said once; `--carrier <NAME>` — Where it runs: local, wsl2 (Windows) or vz (macOS); default chosen by what it is; `--abi <ABI>` — native (this machine's programs) or linux; `--dry-run` — With --from: what it would be made of (each layer, its index, its manifest), nothing made; `--offline-from <DIR>` — Payloads and an index to make it from first (DIR/payloads, DIR/index): no network for what they hold

## `xlings subos use [name]`

Enter a SubOS, or in a project its SubOS

Effect: `external`; scope: `subos`

Options: `--global` — Persist the active SubOS; `--shell [KIND]` — Emit shell activation code; `--sandbox [BACKEND]` — Enable sandbox (by openkal, bwrap, proot or landlock on Linux); --sandbox=dev|private|locked picks a preset; `--net <MODE>` — This call only: host, nat, none or proxy (may only tighten); `--proxy <URL>` — SOCKS5h endpoint for net=proxy; `--observe <LEVEL>` — This call only: off, basic, standard or full; `--fetch <ACTION>` — This call only: auto, ask or deny (may only tighten); `--allow <GRANT>` — This call only: grant from the policy's grants_allowed; `--no-degrade` — Refuse to enter when anything asked for is missing; `--mount <HOST[:INSIDE][:ro|rw]>` — This call only: map a host path into the SubOS; repeatable; `--cmd <COMMAND>` — Run one command; `--keep` — Keep the session after the shell exits; `--no-keep` — End the session with the shell; `--ttl <SECONDS>` — Session idle timeout; `--gpu` — Expose GPU devices (bwrap only); `--persist <MODE>` — A root's state after this session: all, home (only /home stays) or none; `--user <NAME>` — A root: log in as this user this once (root, or one of its users)

## `xlings subos list`

List SubOSes, and the project's own

Effect: `read`; scope: `home`

Options: `--all` — Also list the Luban systems (luban ls lists them as systems); `--json` — Print the result as JSON on stdout (subos_list)

## `xlings subos remove <name>`

Remove a SubOS

Effect: `irreversible`; scope: `home`

## `xlings subos info [name]`

Show SubOS details

Effect: `read`; scope: `subos`

## `xlings subos stop <name>`

End a SubOS's running session with every program in it; asks first (-y: without asking)

Effect: `reversible`; scope: `subos`

## `xlings subos exec [name] [command]...`

Run a command in a SubOS from outside it

Effect: `external`; scope: `subos`

Options: `--sandbox [BACKEND]` — Run in the SubOS's sandbox (by openkal, bwrap, proot or landlock on Linux); --sandbox=dev|private|locked picks a preset; `--net <MODE>` — This call only: host, nat, none or proxy (may only tighten); `--proxy <URL>` — SOCKS5h endpoint for net=proxy; `--observe <LEVEL>` — This call only: off, basic, standard or full; `--fetch <ACTION>` — This call only: auto, ask or deny (may only tighten); `--allow <GRANT>` — This call only: grant from the policy's grants_allowed; `--no-degrade` — Refuse to run when anything asked for is missing; `--publish <HOST:SANDBOX>` — With net=nat: publish a TCP port; repeatable; `--mount <HOST[:INSIDE][:ro|rw]>` — This call only: map a host path into the SubOS; repeatable; `--cwd <DIR>` — Working directory inside; `--user <NAME>` — A root: run as this user (root, or one of its users); `--env <K=V>` — Set a variable; repeatable; `--timeout <DURATION>` — End the command after DURATION (90, 30s, 10m, 2h); exits 124; `--json` — Print the result as JSON on stderr when the command ends; `--temp` — Use a throwaway SubOS, removed afterwards (its audit is kept); `--from <SOURCE>` — With --temp: fork it from this SubOS or package

## `xlings subos start <name>`

Start a SubOS session that runs without a terminal

Effect: `external`; scope: `subos`

Options: `--sandbox [BACKEND]` — Sandbox backend (openkal, bwrap, proot or landlock); --sandbox=dev|private|locked picks a preset; `--net <MODE>` — host, nat, none or proxy (may only tighten); `--proxy <URL>` — SOCKS5h endpoint for net=proxy; `--observe <LEVEL>` — This call only: off, basic, standard or full; `--allow <GRANT>` — Grant from the policy's grants_allowed; `--no-degrade` — Refuse to start when anything asked for is missing; `--publish <HOST:SANDBOX>` — With net=nat: publish a TCP port; repeatable; `--mount <HOST[:INSIDE][:ro|rw]>` — This call only: map a host path into the SubOS; repeatable; `--ttl <DURATION>` — End after DURATION idle (90, 30s, 10m, 2h); default: until stop

## `xlings subos cp <src> <dst>`

Copy files into or out of a SubOS

Effect: `irreversible`; scope: `subos`

## `xlings subos config <name>`

Show or change what a SubOS may do (its policy)

Effect: `reversible`; scope: `subos`

Options: `--sandbox <PRESET>` — Start from a preset (dev, private, locked) or a policy package (ns:name[@version]); `--policy-upgrade` — Move to the newest version of the selected policy package; `--net <MODE>` — host, nat, none or proxy; `--proxy <URL>` — SOCKS5h endpoint for net=proxy; `--tz <ZONE>` — A neutral identity's time zone: utc, proxy (the proxy's exit) or a name such as Asia/Tokyo; `--fetch <ACTION>` — Installing a missing package from inside: auto, ask or deny; `--index-update <ACTION>` — Updating the index from inside: auto, ask or deny; `--observe <LEVEL>` — off, basic, standard or full; `--allow <GRANT>` — Grant display, audio, camera, gpu, ssh-agent, dbus or host-loopback; `--disallow <GRANT>` — Withdraw a grant; `--grants-allowed <LIST>` — Grants a single call may add; `--env-pass <NAME>` — Let this host variable in; NAME* for a prefix; `--mount <HOST[:INSIDE][:ro|rw]>` — Map a host path into the SubOS, every time it is entered; `--unmount <PATH>` — Stop mapping it; `--no-degrade` — Refuse to enter when anything asked for is missing; `--degrade` — Enter and report what is missing; `--reset` — Remove the policy file; `--json` — Machine-readable output

## `xlings subos status [name]`

Show what a SubOS asks for and what this host gives it

Effect: `read`; scope: `subos`

Options: `--json` — Machine-readable output

## `xlings subos doctor [name]`

Check each SubOS: policy, entry on this host, policy package, sessions

Effect: `reversible`; scope: `subos`

Options: `--json` — Machine-readable output; `--fix` — Re-install a selected policy package whose payload is missing

## `xlings subos requests <name>`

List what a SubOS's sandbox asked for and is waiting on

Effect: `read`; scope: `subos`

Options: `--json` — One JSON object per request

## `xlings subos approve <name> <id>`

Run a request a SubOS's sandbox is waiting on

Effect: `external`; scope: `subos`

## `xlings subos deny <name> <id>`

Refuse a request a SubOS's sandbox is waiting on

Effect: `reversible`; scope: `subos`

## `xlings subos report [name]`

Summarise what happened in a SubOS: sessions, programs, permissions, files

Effect: `read`; scope: `subos`

Options: `--session <ID>` — Only this session; `--json` — Machine-readable output

## `xlings subos ps [name]`

List running SubOS sessions

Effect: `read`; scope: `home`

Options: `--json` — One JSON object per session

## `xlings subos log [name]`

Show a SubOS's audit events

Effect: `read`; scope: `subos`

Options: `--kind <KIND>` — Only this kind (ops, lifecycle, perm, exec, net, fs); repeatable; `--session <ID>` — Only this session; `-n, --lines <N>` — Show the last N events (default 50); `-f, --follow` — Keep printing new events; `--json` — One JSON object per event

## `xlings subos upgrade <name>`

Move a SubOS made from an edition to its newest version (your packages stay yours)

Effect: `reversible`; scope: `subos`

Options: `--to <VERSION>` — This version of the edition, or the package that replaces it (ns:name[@version]); `--dry-run` — Show the plan only

## `xlings subos diff <a> <b>`

Compare the packages of two SubOS

Effect: `read`; scope: `home`

## `xlings subos pack <name>`

Pack a SubOS's declaration as a subos-type xpkg

Effect: `external`; scope: `host`

Options: `--as <NS:NAME@VERSION>` — The package it becomes; `--out <DIR>` — Where the tarball goes

## `xlings subos runtime <binding> [name]`

Rebind a SubOS to another runtime

Effect: `reversible`; scope: `subos`

## `xlings self`

Manage xlings itself

Effect: `irreversible`; scope: `home`

## `xlings self install`

Install xlings

Effect: `reversible`; scope: `home`

## `xlings self uninstall`

Uninstall xlings

Effect: `irreversible`; scope: `home`

Options: `-y, --yes` — Skip confirmation; `--keep-data` — Keep data; `--dry-run` — Preview

## `xlings self init`

Initialize directories

Effect: `reversible`; scope: `home`

Options: `--home <DIR>` — Initialize DIR and select it as this user's home; `--force` — Replace a home already selected (nothing is moved or deleted)

## `xlings self update`

Update xlings

Effect: `external`; scope: `home`

Options: `--user` — Install into this home even when xlings is a system package's; `--check` — Say whether a newer xlings or an advisory for this one exists; install nothing

## `xlings self config`

Show configuration

Effect: `read`; scope: `home`

Options: `--json` — Print the result as JSON on stdout (home_config)

## `xlings self clean`

Clean cache

Effect: `irreversible`; scope: `home`

Options: `--dry-run` — Preview

## `xlings self migrate`

Bring this home to this client's format now

Effect: `reversible`; scope: `home`

Options: `--dry-run` — Name the steps due and the files they would rewrite

## `xlings self log [trace]`

What an operation did: the latest ones, or one by its trace

Effect: `read`; scope: `home`

Options: `--bundle [FILE]` — The operation and its side files in one file, the home's paths and the user's name taken out; `--json` — The journal's lines as they are; `--subos <NAME>` — The latest operation on this subos (a system's own record followed where it links)

## `xlings self doctor`

Verify installation

Effect: `reversible`; scope: `home`

Options: `--deep` — Audit package payloads and runtime functionality; `--scope <PACKAGE[@VERSION]>` — Limit deep payload/runtime audit to one local package coordinate; `--subos <NAME>` — Check/repair one specific subos instead of the active one; `--fix` — Repair (implies --deep; walks every subos that owns a finding); `--dry-run` — Preview repairs without changing detection depth; `--show-ok` — Show all findings, including non-defects; `--all` — Deprecated alias for --show-ok; `--reset-metadata` — Discard unreadable metadata; `--isolation` — Check what this host can isolate SubOS sandboxes with; with --fix, install a root-owned bwrap and its AppArmor profile; `--json` — Machine-readable output (with --isolation)

## `xlings script <script-file> [args]...`

Run an xlings script

Effect: `external`; scope: `host`

## `xlings interface [capability]` (more)

Use the NDJSON interface

Effect: `external`; scope: `home`

Options: `--args <JSON>` — Capability arguments; `--args-file <PATH>` — Read capability arguments from a file; `--list` — List capabilities; `--version` — Show protocol version

## `xlings index` (more)

Inspect, select and check package indexes

Effect: `reversible`; scope: `home`

## `xlings index list [name]`

List published index snapshots

Effect: `read`; scope: `home`

Options: `--json` — Machine-readable output

## `xlings index use <name> <version>`

Pin an index source to a snapshot

Effect: `reversible`; scope: `home`

## `xlings index check [path]`

Check recipes against the xpkg format

Effect: `read`; scope: `host`

Options: `--json` — Every finding, machine-readable

## `xlings profile` (more)

Manage profile configuration

Effect: `reversible`; scope: `home`

## `xlings profile list`

List recorded generations

Effect: `read`; scope: `home`

Options: `--json` — Print the result as JSON on stdout (profile_generations)

## `xlings profile commit [reason]`

Record the active generation

Effect: `reversible`; scope: `home`

## `xlings profile rollback <generation>`

Restore a recorded generation

Effect: `reversible`; scope: `home`
