module xlings.cli.spec;

import std;
import nlohmann.json;

namespace xlings::cli::spec {

namespace {

// What each command does to the world (openas: read, reversible,
// irreversible, external; the strongest any of its forms does) and where
// (home, subos, host), by its path. An agent reads them before it runs
// anything (design 2026-11-27 §22.3 item 5); the agent-skill check fails for
// a visible command missing from this table.
struct Facts {
    std::string_view effect;
    std::string_view scope;
    // A read's records (interface-ndjson-v1 §7): what `--json` prints (D10). A read command that
    // declares records takes --json from this table.
    std::vector<std::string_view> records {};
};
const std::map<std::string_view, Facts>& facts_() {
    static const std::map<std::string_view, Facts> value{
        {"install", {"reversible", "subos"}},     {"download", {"external", "host"}},
        {"remove", {"irreversible", "subos"}},    {"update", {"reversible", "home"}},
        {"search", {"read", "home", {"packages"}}},             {"list", {"read", "subos", {"installed_packages"}}},
        {"info", {"read", "home", {"package_info"}}},               {"why", {"read", "subos", {"resolutions"}}},
        {"use", {"reversible", "subos"}},         {"config", {"reversible", "home"}},
        {"subos", {"irreversible", "home"}},
        {"subos new", {"reversible", "home"}},    {"subos use", {"external", "subos"}},
        {"subos list", {"read", "home", {"subos_list"}}},         {"subos remove", {"irreversible", "home"}},
        {"subos info", {"read", "subos"}},        {"subos stop", {"reversible", "subos"}},
        {"subos exec", {"external", "subos"}},    {"subos start", {"external", "subos"}},
        {"subos cp", {"irreversible", "subos"}},  {"subos config", {"reversible", "subos"}},
        {"subos status", {"read", "subos"}},      {"subos doctor", {"reversible", "subos"}},
        {"subos requests", {"read", "subos"}},    {"subos approve", {"external", "subos"}},
        {"subos deny", {"reversible", "subos"}},  {"subos report", {"read", "subos"}},
        {"subos ps", {"read", "home"}},           {"subos log", {"read", "subos"}},
        {"subos upgrade", {"reversible", "subos"}}, {"subos rollback", {"reversible", "subos"}},
        {"subos export", {"external", "host"}},   {"subos diff", {"read", "home"}},
        {"subos pack", {"external", "host"}},     {"subos runtime", {"reversible", "subos"}},
        {"self", {"irreversible", "home"}},
        {"self install", {"reversible", "home"}}, {"self uninstall", {"irreversible", "home"}},
        {"self init", {"reversible", "home"}},    {"self update", {"external", "home"}},
        {"self config", {"read", "home", {"home_config"}}},        {"self clean", {"irreversible", "home"}},
        {"self migrate", {"reversible", "home"}}, {"self log", {"read", "home"}},
        {"self doctor", {"reversible", "home"}},
        {"script", {"external", "host"}},         {"interface", {"external", "home"}},
        {"index", {"reversible", "home"}},
        {"index list", {"read", "home"}},         {"index use", {"reversible", "home"}},
        {"index check", {"read", "host"}},
        {"profile", {"reversible", "home"}},
        {"profile list", {"read", "home", {"profile_generations"}}},       {"profile commit", {"reversible", "home"}},
        {"profile rollback", {"reversible", "home"}},
    };
    return value;
}

CommandSpec with_facts_(CommandSpec command, const std::string& path = {}) {
    if (const auto found = facts_().find(path); found != facts_().end()) {
        command.effect = found->second.effect;
        command.scope = found->second.scope;
        if (!found->second.records.empty()
            && std::ranges::none_of(command.options, [](const OptionSpec& o) { return o.syntax == "--json"; })) {
            std::string kinds;
            for (const auto kind : found->second.records) kinds += (kinds.empty() ? "" : ", ") + std::string(kind);
            command.options.push_back({"--json", std::format("Print the result as JSON on stdout ({})", kinds)});
        }
    }
    for (auto& child : command.children) {
        const auto childPath = path.empty() ? child.name : path + " " + child.name;
        child = with_facts_(std::move(child), childPath);
    }
    return command;
}

}  // namespace

std::vector<std::string> records_of(std::string_view path) {
    std::vector<std::string> out;
    if (const auto found = facts_().find(path); found != facts_().end())
        for (const auto kind : found->second.records) out.emplace_back(kind);
    return out;
}

const CommandSpec& root() {
    static const CommandSpec value = with_facts_(CommandSpec{
        .name = "xlings",
        .description = "Universal package management with SubOS isolation",
        .options = {
            {"-h, --help", "Show help for the selected command"},
            {"--version", "Show version"},
            {"--agent-skill-doc", "Print how an agent uses the selected command"},
            {"-y, --yes", "Skip confirmation prompts", true},
            {"--agent", "Use stable plain-text output", true},
            {"-v, --verbose", "Enable verbose output", true},
            {"-q, --quiet", "Suppress non-essential output", true},
            {"--ui-mode <MODE>", "Frontend for this run (cli/tui/auto)", true},
            {"--home <DIR>", "Use this home for this run only, as XLINGS_HOME does"},
            {"--system <OS-ARCH>", "Act on the home of another system beneath this one (linux-aarch64, linux-x86_64, macosx-arm64, windows-x86_64)"},
            {"--at <DIR>", "With --system, when that home is made: where it lies in its own system"},
        },
        .children = {
            {"install", "Install packages", {}, {{"packages", "Package names", false, true}},
                {{"-g, --global", "Install into the shell's home SubOS, not into this project"}, {"-u, --use", "Activate installed version"}, {"--locked", "Install what xlings.lock says and refuse when it does not satisfy xlings.toml, resolving nothing again"}, {"--no-declare", "Install without writing xlings.toml or xlings.lock"}, {"--platform <NAME>", "Take it from this platform: openkal, host, linux, macosx or windows; default the order of the environment"}, {"--reconfig", "Run the configuration step again, even where it already ran"}, {"--subos <NAME>", "Install into this subos instead of the current one"}, {"--system", "Install into the system layer (/xlings): every user of this machine gets it"}, {"--from <DIR>", "Take archives from DIR first and resolve with the index snapshots it carries (xlings download --to)"}}, {}},
            {"download", "Write the archives packages need, and the indexes that name them, to a directory", {}, {{"packages", "Package names", false, true}},
                {{"--to <DIR>", "The directory they are written to (required)"},
                 {"--with-index", "Also write a snapshot of every index that resolved them"},
                 {"--platform <NAME>", "Take them from this platform: openkal, host, linux, macosx or windows; default the host's own, then openkal"},
                 {"--host <OS-ARCH>", "The host they are for (linux-x86_64, macosx-arm64, windows-x86_64); default this one"}}, {}, Level::More},
            {"remove", "Remove a package", {}, {{"package", "Package name", true}, {"version", "One of its versions (one package: a second is a usage error)", false}},
                {{"-g, --global", "Act on the shell's home SubOS, not on this project"},
                 {"--no-declare", "Remove it without taking it out of xlings.toml and xlings.lock"},
                 {"--platform <NAME>", "The release of this platform (openkal, host, linux, macosx, windows), where a version is here of several"},
                 {"--force", "Remove even if packages depend on it, the recipe is gone, or its uninstall hook fails"},
                 {"--all", "Remove every installed version, not just the active one"},
                 {"--all-subos", "Remove from every subos that has it installed"},
                 {"--subos <NAME>", "Act on this SubOS only, instead of the current one (in a project: its xlings.<name>.toml, before a home SubOS of that name)"},
                 {"--unused", "Remove every installed version that no SubOS or project uses"},
                 {"--older-than <VERSION>", "Remove every installed version older than VERSION that nothing uses"},
                 {"--dry-run", "With --unused or --older-than: list what would be removed, and change nothing"}}, {}},
            {"update", "Update package index or package", {}, {{"package", "Optional package", false}, {"version", "Optional version", false}},
                {{"--platform <NAME>", "Move it to this platform: openkal, host, linux, macosx or windows; default the one it is of"}}, {}},
            {"search", "Search for packages", {}, {{"keyword", "Search keyword", false}},
                {{"--category <NAME>", "Only packages in this category (luban-desktop: the desktops)"}}, {}},
            {"list", "List installed packages", {}, {{"filter", "Filter pattern", false}},
                {{"-a, --all", "Show every subos"},
                 {"--subos <NAME>", "List this SubOS's packages, instead of the current one's"}}, {}},
            {"info", "Show package information", {}, {{"package", "Package name", true}, {"version", "Optional version", false}},
                {{"-a, --all", "Show everything: all versions, dependencies, paths and bindings"}, {"--all-versions", "Show every available version"},
                 {"--platform <NAME>", "What it has for this platform: openkal, host, linux, macosx or windows"}}, {}},
            {"why", "Show why a dependency resolved to the version it did", {},
                {{"package", "Installed package name", true}, {"dep", "Optional dependency name", false}}, {}, {}, Level::More},
            {"use", "Switch tool version", {}, {{"target", "Tool name", true}, {"version", "Optional version", false}},
                {{"-a, --all", "Show every subos"}, {"--strict", "Require a coherent release"},
                 {"--platform <NAME>", "The release of this platform (openkal, host, linux, macosx, windows); the version stays unless one is named"},
                 {"--force", "Switch although a version that follows this tool would be left outside its range"},
                 {"-g, --global", "Switch in the shell's SubOS, not the project's"}}, {}},
            {"config", "Show or modify configuration", {}, {},
                {{"--lang <LANG>", "Set language"}, {"--mirror <MIRROR>", "Set mirror"}, {"--runtime <LIBC@VERSION>", "Pin this home's default runtime (glibc@2.44.3), or follow the newest installed (glibc@latest)"}, {"--ui-mode <MODE>", "Set UI mode (cli/tui/auto)"}, {"--theme <THEME>", "Set colour theme (name, path, or list)"}, {"--icons <SET>", "Set the icons a terminal shows: auto (the theme's), line, block or ascii"}, {"--hook-boundary <WORD>", "What the hooks of packages write: held (what they are for) or off (what you may write)"}, {"--interactive <BOOL>", "Inline prompts in tui mode"}, {"--update-notice <BOOL>", "Say when a newer xlings is published"}, {"--index-ttl <SECONDS>", "How long after a check `update <package>` takes the index as current (default 600; 0: always check)"}, {"--add-xpkg <FILE>", "Add package recipe"}, {"--list-xpkg", "List local recipes and how they relate to the synced index"}, {"--remove-xpkg <NAME>", "Remove one local recipe"}, {"--clear-xpkg <all|stale|refused>", "Remove local recipes (all; stale = identical/behind the synced index; refused = the catalog does not take them)"}, {"--index-repo <NS:URL>", "Add index repository"}, {"--rm-index-repo <NAME>", "Remove index repository"}, {"--add-archives <DIR>", "Add a directory whose files are taken by content before the network"}, {"--rm-archives <DIR>", "Remove an archive directory"}, {"--env <NAME=VALUE>", "Set a variable of the SubOS for every program run in it"}, {"--prepend-env <NAME=VALUE>", "Put VALUE in front of a list variable (PATH-like) for every program run in the SubOS"}, {"--unset-env <NAME>", "Remove a variable the SubOS sets"}, {"--envs", "List the SubOS's variables: its own and its packages'"}, {"--subos <NAME>", "With the --env options: this SubOS instead of the current one"}, {"-g, --global", "With the --env options: the SubOS the shell is in, not the project's"}}, {}},
            {"subos", "Manage SubOSes", {}, {}, {}, {
                {"new", "Create a SubOS; with --project a project's xlings.toml, or with a name a SubOS of the project beside it (xlings.<name>.toml)", {}, {{"name", "SubOS name (with --project: the project's SubOS to begin; omit for the default xlings.toml)", false}}, {{"--project [DIR]", "Make this directory (or DIR) a project: write its xlings.toml; with a name, write xlings.<name>.toml, built on it"}, {"--sandbox [PRESET]", "Declare its isolation once: dev (default), private or locked"}, {"--storage <MODE>", "shared, tmpfs or image"}, {"--image-size <SIZE>", "Image size"}, {"--from <SOURCE>", "Fork source"}, {"--runtime <SPEC>", "Runtime binding, e.g. glibc@2.44"}, {"--rootfs", "A root, with --owner: its owner declares it"}, {"--owner <JSON>", "The instance's owner file, as its owner wrote it; placed where the instance lives before its template's packages"}, {"--proxy <URL>", "Its network goes only through this SOCKS5h proxy, from the first entry"}, {"--domain <HOME>", "Build a rootfs at this logical home prefix in an owned namespace"}, {"--domain-if-possible <HOME>", "As --domain where this host can build in a private namespace; otherwise in this home's prefix, said once"}, {"--carrier <NAME>", "Where it runs: local, wsl2 (Windows) or vz (macOS); default chosen by what it is"}, {"--abi <ABI>", "native (this machine's programs) or linux"}, {"--dry-run", "With --from: what it would be made of (each layer, its index, its manifest), nothing made"}, {"--offline-from <DIR>", "Payloads and an index to make it from first (DIR/payloads, DIR/index): no network for what they hold"}}, {}},
                {"use", "Enter a SubOS, or in a project its SubOS", {}, {{"name", "Optional SubOS name; omit to list candidates (in a project: enter the project's SubOS; the name of its xlings.<name>.toml enters that one)", false}}, {{"--global", "Persist the active SubOS"}, {"--shell [KIND]", "Emit shell activation code"}, {"--sandbox [BACKEND]", "Enable sandbox (by openkal, bwrap, proot or landlock on Linux); --sandbox=dev|private|locked picks a preset"}, {"--net <MODE>", "This call only: host, nat, none or proxy (may only tighten)"}, {"--proxy <URL>", "SOCKS5h endpoint for net=proxy"}, {"--observe <LEVEL>", "This call only: off, basic, standard or full"}, {"--fetch <ACTION>", "This call only: auto, ask or deny (may only tighten)"}, {"--allow <GRANT>", "This call only: grant from the policy's grants_allowed"}, {"--no-degrade", "Refuse to enter when anything asked for is missing"}, {"--mount <HOST[:INSIDE][:ro|rw]>", "This call only: map a host path into the SubOS; repeatable"}, {"--cmd <COMMAND>", "Run one command"}, {"--keep", "Keep the session after the shell exits"}, {"--no-keep", "End the session with the shell"}, {"--ttl <SECONDS>", "Session idle timeout"}, {"--gpu", "Expose GPU devices (bwrap only)"}, {"--persist <MODE>", "A root's state after this session: all, home (only /home stays) or none"}, {"--user <NAME>", "A root: log in as this user this once (root, or one of its users)"}}, {}},
                {"list", "List SubOSes, and the project's own", {"ls"}, {}, {{"--all", "Also list the Luban systems (luban ls lists them as systems)"}}, {}},
                {"remove", "Remove a SubOS", {"rm"}, {{"name", "SubOS name", true}}, {}, {}},
                {"info", "Show SubOS details", {"i"}, {{"name", "Optional SubOS (a project's xlings.<name>.toml included)", false}}, {}, {}},
                {"stop", "End a SubOS's running session with every program in it; asks first (-y: without asking)", {}, {{"name", "SubOS name", true}}, {}, {}},
                {"exec", "Run a command in a SubOS from outside it", {},
                    {{"name", "SubOS name (omit with --temp)", false},
                     {"command", "The command and its arguments (after --, or from its first word)", false, true, true}},
                    {{"--sandbox [BACKEND]", "Run in the SubOS's sandbox (by openkal, bwrap, proot or landlock on Linux); --sandbox=dev|private|locked picks a preset"},
                     {"--net <MODE>", "This call only: host, nat, none or proxy (may only tighten)"}, {"--proxy <URL>", "SOCKS5h endpoint for net=proxy"}, {"--observe <LEVEL>", "This call only: off, basic, standard or full"},
                     {"--fetch <ACTION>", "This call only: auto, ask or deny (may only tighten)"},
                     {"--allow <GRANT>", "This call only: grant from the policy's grants_allowed"},
                     {"--no-degrade", "Refuse to run when anything asked for is missing"},
                     {"--publish <HOST:SANDBOX>", "With net=nat: publish a TCP port; repeatable"},
                     {"--mount <HOST[:INSIDE][:ro|rw]>", "This call only: map a host path into the SubOS; repeatable"},
                     {"--cwd <DIR>", "Working directory inside"},
                     {"--user <NAME>", "A root: run as this user (root, or one of its users)"},
                     {"--env <K=V>", "Set a variable; repeatable"},
                     {"--timeout <DURATION>", "End the command after DURATION (90, 30s, 10m, 2h); exits 124"},
                     {"--json", "Print the result as JSON on stderr when the command ends"},
                     {"--temp", "Use a throwaway SubOS, removed afterwards (its audit is kept)"},
                     {"--from <SOURCE>", "With --temp: fork it from this SubOS or package"}}, {}},
                {"start", "Start a SubOS session that runs without a terminal", {},
                    {{"name", "SubOS name", true}},
                    {{"--sandbox [BACKEND]", "Sandbox backend (openkal, bwrap, proot or landlock); --sandbox=dev|private|locked picks a preset"},
                     {"--net <MODE>", "host, nat, none or proxy (may only tighten)"}, {"--proxy <URL>", "SOCKS5h endpoint for net=proxy"}, {"--observe <LEVEL>", "This call only: off, basic, standard or full"},
                     {"--allow <GRANT>", "Grant from the policy's grants_allowed"},
                     {"--no-degrade", "Refuse to start when anything asked for is missing"},
                     {"--publish <HOST:SANDBOX>", "With net=nat: publish a TCP port; repeatable"},
                     {"--mount <HOST[:INSIDE][:ro|rw]>", "This call only: map a host path into the SubOS; repeatable"},
                     {"--ttl <DURATION>", "End after DURATION idle (90, 30s, 10m, 2h); default: until stop"}}, {}},
                {"cp", "Copy files into or out of a SubOS", {},
                    {{"src", "Host path, or <name>:<path>", true}, {"dst", "Host path, or <name>:<path>", true}}, {}, {}},
                {"config", "Show or change what a SubOS may do (its policy)", {},
                    {{"name", "SubOS name", true}},
                    {{"--sandbox <PRESET>", "Start from a preset (dev, private, locked) or a policy package (ns:name[@version])"},
                     {"--policy-upgrade", "Move to the newest version of the selected policy package"},
                     {"--net <MODE>", "host, nat, none or proxy"},
                     {"--proxy <URL>", "SOCKS5h endpoint for net=proxy"},
                     {"--tz <ZONE>", "A neutral identity's time zone: utc, proxy (the proxy's exit) or a name such as Asia/Tokyo"},
                     {"--fetch <ACTION>", "Installing a missing package from inside: auto, ask or deny"},
                     {"--index-update <ACTION>", "Updating the index from inside: auto, ask or deny"},
                     {"--observe <LEVEL>", "off, basic, standard or full"},
                     {"--allow <GRANT>", "Grant display, audio, camera, gpu, ssh-agent, dbus or host-loopback"},
                     {"--disallow <GRANT>", "Withdraw a grant"},
                     {"--grants-allowed <LIST>", "Grants a single call may add"},
                     {"--env-pass <NAME>", "Let this host variable in; NAME* for a prefix"},
                     {"--mount <HOST[:INSIDE][:ro|rw]>", "Map a host path into the SubOS, every time it is entered"},
                     {"--unmount <PATH>", "Stop mapping it"},
                     {"--no-degrade", "Refuse to enter when anything asked for is missing"},
                     {"--degrade", "Enter and report what is missing"},
                     {"--reset", "Remove the policy file"},
                     {"--json", "Machine-readable output"}}, {}},
                {"status", "Show what a SubOS asks for and what this host gives it", {},
                    {{"name", "SubOS name", false}}, {{"--json", "Machine-readable output"}}, {}},
                {"doctor", "Check each SubOS: policy, entry on this host, policy package, sessions", {},
                    {{"name", "SubOS name; omit for all", false}},
                    {{"--json", "Machine-readable output"},
                     {"--fix", "Re-install a selected policy package whose payload is missing"}}, {}},
                {"requests", "List what a SubOS's sandbox asked for and is waiting on", {},
                    {{"name", "SubOS name", true}}, {{"--json", "One JSON object per request"}}, {}},
                {"approve", "Run a request a SubOS's sandbox is waiting on", {},
                    {{"name", "SubOS name", true}, {"id", "Request id", true}}, {}, {}},
                {"deny", "Refuse a request a SubOS's sandbox is waiting on", {},
                    {{"name", "SubOS name", true}, {"id", "Request id", true}}, {}, {}},
                {"report", "Summarise what happened in a SubOS: sessions, programs, permissions, files", {},
                    {{"name", "SubOS name", false}},
                    {{"--session <ID>", "Only this session"}, {"--json", "Machine-readable output"}}, {}},
                {"ps", "List running SubOS sessions", {}, {{"name", "Optional SubOS name; omit to list this home's sessions", false}}, {{"--json", "One JSON object per session"}}, {}},
                {"log", "Show a SubOS's audit events", {}, {{"name", "SubOS name", false}},
                    {{"--kind <KIND>", "Only this kind (ops, lifecycle, perm, exec, net, fs); repeatable"},
                     {"--session <ID>", "Only this session"},
                     {"-n, --lines <N>", "Show the last N events (default 50)"},
                     {"-f, --follow", "Keep printing new events"},
                     {"--json", "One JSON object per event"}}, {}},
                {"upgrade", "Move a SubOS made from an edition to its newest version (your packages stay yours)", {}, {{"name", "SubOS name", true}},
                    {{"--to <VERSION>", "This version of the edition, or the package that replaces it (ns:name[@version])"}, {"--dry-run", "Show the plan only"}}, {}},
                {"diff", "Compare the packages of two SubOS", {}, {{"a", "SubOS", true}, {"b", "SubOS", true}}, {}, {}},
                {"pack", "Pack a SubOS's declaration as a subos-type xpkg", {}, {{"name", "SubOS name", true}},
                    {{"--as <NS:NAME@VERSION>", "The package it becomes"}, {"--out <DIR>", "Where the tarball goes"}}, {}},
                {"runtime", "Rebind a SubOS to another runtime", {}, {{"binding", "Runtime binding, e.g. glibc@2.39", true}, {"name", "Optional SubOS; omit for the current one", false}}, {}, {}},
            }},
            {"self", "Manage xlings itself", {}, {}, {}, {
                {"install", "Install xlings", {}, {}, {}, {}},
                {"uninstall", "Uninstall xlings", {}, {}, {{"-y, --yes", "Skip confirmation"}, {"--keep-data", "Keep data"}, {"--dry-run", "Preview"}}, {}},
                {"init", "Initialize directories", {}, {}, {{"--home <DIR>", "Initialize DIR and select it as this user's home"}, {"--force", "Replace a home already selected (nothing is moved or deleted)"}}, {}},
                {"update", "Update xlings", {}, {}, {{"--user", "Install into this home even when xlings is a system package's"}, {"--check", "Say whether a newer xlings or an advisory for this one exists; install nothing"}}, {}},
                {"config", "Show configuration", {}, {}, {}, {}},
                {"clean", "Clean cache", {}, {}, {{"--dry-run", "Preview"}}, {}},
                {"migrate", "Bring this home to this client's format now", {}, {}, {{"--dry-run", "Name the steps due and the files they would rewrite"}}, {}},
                {"log", "What an operation did: the latest ones, or one by its trace", {}, {{"trace", "An operation's trace (a prefix is enough)", false}},
                    {{"--bundle [FILE]", "The operation and its side files in one file, the home's paths and the user's name taken out"},
                     {"--json", "The journal's lines as they are"},
                     {"--subos <NAME>", "The latest operation on this subos (a system's own record followed where it links)"}}, {}},
                {"doctor", "Verify installation", {}, {}, {{"--deep", "Audit package payloads and runtime functionality"}, {"--scope <PACKAGE[@VERSION]>", "Limit deep payload/runtime audit to one local package coordinate"}, {"--subos <NAME>", "Check/repair one specific subos instead of the active one"}, {"--fix", "Repair (implies --deep; walks every subos that owns a finding)"}, {"--dry-run", "Preview repairs without changing detection depth"}, {"--show-ok", "Show all findings, including non-defects"}, {"--all", "Deprecated alias for --show-ok"}, {"--reset-metadata", "Discard unreadable metadata"}, {"--isolation", "Check what this host can isolate SubOS sandboxes with; with --fix, install a root-owned bwrap and its AppArmor profile"}, {"--json", "Machine-readable output (with --isolation)"}}, {}},
            }},
            {"script", "Run an xlings script", {}, {{"script-file", "Script path", true, false, true}, {"args", "Script arguments", false, true}}, {}, {}},
            {"interface", "Use the NDJSON interface", {}, {{"capability", "Capability name", false}}, {{"--args <JSON>", "Capability arguments"}, {"--args-file <PATH>", "Read capability arguments from a file"}, {"--list", "List capabilities"}, {"--version", "Show protocol version"}}, {}, Level::More},
            {"index", "Inspect, select and check package indexes", {}, {}, {}, {
                {"list", "List published index snapshots", {"ls"}, {{"name", "Optional index source", false}},
                    {{"--json", "Machine-readable output"}}, {}},
                {"use", "Pin an index source to a snapshot", {}, {{"name", "Index source", true}, {"version", "Snapshot version, or 'latest'", true}}, {}, {}},
                {"check", "Check recipes against the xpkg format", {}, {{"path", "A recipe, or an index directory (default: the current directory)", false}},
                    {{"--json", "Every finding, machine-readable"}}, {}},
            }, Level::More},
            {"profile", "Manage profile configuration", {}, {}, {}, {
                {"list", "List recorded generations", {}, {}, {}, {}},
                {"commit", "Record the active generation", {}, {{"reason", "Optional reason", false}}, {}, {}},
                {"rollback", "Restore a recorded generation", {}, {{"generation", "Generation number", true}}, {}, {}},
            }, Level::More},
        },
        // Another package manager's verbs, and the old `xlings agent`: said,
        // never run (design 2026-11-27 §22.3 item 6, R2). `rm`, `ls` and `i`
        // are aliases only where they are declared (`subos rm`).
        .synonyms = {
            {"uninstall", "remove"}, {"rm", "remove"}, {"del", "remove"}, {"delete", "remove"},
            {"add", "install"}, {"i", "install"}, {"upgrade", "update"}, {"show", "info"},
            {"find", "search"}, {"switch", "use"}, {"ls", "list"}, {"agent", "--agent-skill-doc"},
        },
    });
    return value;
}

const CommandSpec* find(std::span<const std::string_view> path) { return find_in(root(), path); }

const std::vector<const OptionSpec*>& global_options() {
    static const std::vector<const OptionSpec*> value = global_options_of(root());
    return value;
}

bool is_global_option(std::string_view token) {
    const auto name = token.substr(0, token.find('='));
    for (const auto* option : global_options())
        for (const auto alias : option_aliases(*option))
            if (alias == name) return true;
    return false;
}

std::expected<ParsedManualArgs, CliError> validate_manual_argv(
    const CommandSpec& command,
    std::span<const std::string_view> argv) {
    return validate_in(root(), command, argv, "xlings " + command.name);
}

nlohmann::json reference_json() { return help_json(root()); }

std::string agent_reference() {
    // The global options come first and on their own. They used to be spelled
    // out in every hand-written example (`xlings install <pkg> --yes --agent`);
    // a per-command listing that skips the root node drops them entirely, and
    // an agent reading only this section would never learn the two flags the
    // rules above tell it to always pass.
    std::string output = "GLOBAL OPTIONS — valid on every command\n";
    for (const auto* option : global_options()) {
        output += "  " + option->syntax + "\n    " + option->description + "\n";
    }
    output += "\n";

    const auto append = [&](this const auto& self, const CommandSpec& command,
                            std::string path) -> void {
        if (command.name != "xlings") {
            if (!path.empty()) path += " ";
            path += command.name;
            output += "  xlings " + path;
            for (const auto& argument : command.arguments) {
                output += argument.required ? " <" : " [";
                output += argument.name;
                output += argument.required ? ">" : "]";
                if (argument.variadic) output += "...";
            }
            output += "\n    " + command.description + "\n";
            if (!command.options.empty()) {
                output += "    options: ";
                for (std::size_t i = 0; i < command.options.size(); ++i) {
                    if (i != 0) output += "; ";
                    output += command.options[i].syntax;
                }
                output += "\n";
            }
        }
        for (const auto& child : command.children) self(child, path);
    };
    append(root(), {});
    return output;
}

}
