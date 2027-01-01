module xlings.cli;

import xlings.core.said;
import xlings.core.xim.lua_boundary;
import luban.subos.door.worker;
import xlings.core.xim.hook_context;
import std;
import xlings.core.owner_commands;
import xlings.core.view.envs;
import xlings.core.view.isolation;
import mcpplibs.mwrap.libc.macros;
import mcpplibs.cmdline;
import mcpplibs.mwrap.lua;
import mcpplibs.xpkg.executor;
import xlings.core.config;
import xlings.core.home;
import xlings.core.home_identity;
import xlings.core.abi;
import xlings.core.home.domain_producer;
import xlings.core.notice;
import xlings.core.update_notice;
import xlings.core.xself.upgrade;
import xlings.core.home_health;
import xlings.core.home_config;
import nlohmann.json;
import xlings.core.log;
import xlings.core.diag;
import xlings.core.diag.codes;
import xlings.terminal;
import xlings.runtime;
import xlings.ui;
import xlings.i18n;
import luban.platform;
import luban.subos.door;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import xlings.core.subos.ports;
import luban.journal;
import xlings.home.format;
import luban.subos.broker;
import luban.subos.policy;
import xlings.core.subos.sandbox;
import xlings.capabilities;
import xlings.agent.text_renderer;
import xlings.interface;
import xlings.core.subos;
import xlings.core.subos.root;
import xlings.entry.resolve;
import luban.subos.roles;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import luban.subos.home_view;
import xlings.core.xself;
import xlings.core.xself.init;
import xlings.core.xim.commands;
import xlings.core.xim.bundle;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.commands;
import xlings.core.profile;
import xlings.core.utf8;
import xlings.cli.spec;
import luban.climodel.cmdline;
import mcpplibs.cmdline.agent_skills;
import xlings.skills;
import xlings.cli.completion;
import xlings.core.xim.index_cmd;
import xlings.core.xim.repo;

using mcpplibs::mwrap::libc::macros::stdout;
using mcpplibs::mwrap::libc::macros::stderr;

namespace xlings::cli {

// ─── Tab completion: live values for the spec-driven engine ───
//
// The engine in xlings.cli.completion resolves the command, the option or the
// positional argument under the cursor; this turns that context into the
// values only the running home can answer (installed tools, subos names and
// the short enum option values). Deliberately local-only: a Tab press must
// not sync an index or build a package catalog, so remote package names are
// not offered here.
std::vector<completion::Candidate> completion_live_values_(
        const completion::Request& request) {
    using completion::Candidate;
    std::vector<Candidate> out;

    const auto add = [&out](std::string value, std::string description = {}) {
        if (value.empty()) return;
        const bool seen = std::ranges::any_of(out, [&](const Candidate& c) {
            return c.value == value;
        });
        if (!seen) out.push_back({std::move(value), std::move(description)});
    };

    // Option values first: the request names the option whose value is wanted.
    if (!request.option.empty()) {
        const std::string& option = request.option;
        if (option == "--lang") {
            for (auto value : {"auto", "en", "zh"}) add(value);
        } else if (option == "--mirror") {
            for (auto value : {"GLOBAL", "CN"}) add(value);
        } else if (option == "--ui-mode") {
            for (auto value : {"auto", "cli", "tui"}) add(value);
        } else if (option == "--icons") {
            for (auto value : {"auto", "line", "block", "ascii"}) add(value);
        } else if (option == "--hook-boundary") {
            for (auto value : {"held", "off"}) add(value);
        } else if (option == "--interactive" || option == "--update-notice") {
            for (auto value : {"true", "false"}) add(value);
        } else if (option == "--storage") {
            for (auto value : {"shared", "tmpfs", "image"}) add(value);
        } else if (option == "--sandbox") {
            // `subos config` takes a preset; everywhere else the word after
            // `--sandbox` is a backend (a preset there is `--sandbox=<preset>`).
            if (request.command == "subos config") {
                for (auto value : {"dev", "private", "locked"}) add(value);
            } else {
                for (auto value : {"openkal", "bwrap", "proot", "landlock"}) add(value);
            }
        } else if (option == "--net") {
            for (auto value : {"host", "nat", "none", "proxy"}) add(value);
        } else if (option == "--fetch") {
            for (auto value : {"auto", "ask", "deny"}) add(value);
        } else if (option == "--index-update") {
            for (auto value : {"auto", "ask", "deny"}) add(value);
        } else if (option == "--observe") {
            for (auto value : {"off", "basic", "standard", "full"}) add(value);
        } else if (option == "--allow" || option == "--disallow") {
            for (auto value : luban::subos::policy::kGrants) add(std::string(value));
        } else if (option == "--shell") {
            // Kept in step with what xvm::parse_shell accepts; aliases are
            // cheap to offer and the parser is the authority.
            for (auto value : {"sh", "bash", "zsh", "fish", "pwsh",
                               "powershell", "ps1", "ps", "nu"}) {
                add(value);
            }
        } else if (option == "--theme") {
            add("default", "built in");
            const auto dir = Config::paths().homeDir / "config" / "themes";
            std::error_code ec;
            if (std::filesystem::is_directory(dir, ec)) {
                for (const auto& entry : luban::platform::dir_entries(dir)) {
                    if (entry.path().extension() == ".json") {
                        add(entry.path().stem().string(), "theme");
                    }
                }
            }
        }
        return out;
    }

    // Installed tool / package names, from the version DB and the effective
    // workspace. Both are already resident in the Config singleton.
    const auto add_installed = [&] {
        for (const auto& entry : Config::versions()) add(entry.first);
        for (const auto& entry : Config::effective_workspace()) add(entry.first);
    };

    const std::string& command = request.command;
    const std::string& argument = request.argument;
    if (argument == "package" || argument == "packages" || argument == "target") {
        add_installed();
    } else if (argument == "filter" && command == "list") {
        add_installed();
    } else if (command.starts_with("subos ") && argument == "name"
               && command != "subos new") {
        // `new` names a subos that does not exist yet; every other `subos`
        // verb takes one that does.
        for (const auto& name : Config::list_subos_names()) add(name);
        add("current", "global current symlink");
    }

    return out;
}

// `xlings __complete <words...>` — the hidden entry point the shell profiles
// in profile_resources.cppm call on Tab. Prints one candidate per line as
// `value<TAB>description`, a shape bash, fish and PowerShell can all read.
// `first` is the argv index of `__complete`; words are everything after it.
int run_completion_(int argc, char* argv[], int first) {
    std::vector<std::string> words;
    for (int i = first + 1; i < argc; ++i) words.emplace_back(argv[i]);
    // fish passes `(commandline -opc)` verbatim, so the program name is the
    // first word. bash/zsh strip it themselves; dropping it here when present
    // makes all three callers agree.
    if (!words.empty()
        && (words.front() == "xlings" || words.front() == "xlings.exe")) {
        words.erase(words.begin());
    }

    for (const auto& candidate :
         completion::complete(words, completion_live_values_)) {
        if (candidate.description.empty()) {
            std::println("{}", candidate.value);
        } else {
            std::println("{}\t{}", candidate.value, candidate.description);
        }
    }
    return 0;
}

// Parse legacy config.xlings (Lua format) and extract workspace from the xim table.
// Returns empty workspace if file doesn't exist or has no xim/xlings_deps.
xvm::Workspace parse_legacy_config_(const std::filesystem::path& configFile) {
    namespace fs = std::filesystem;
    xvm::Workspace workspace;
    // The C API under its own names; its macros are the functions and constants of this namespace.
    using namespace mcpplibs::mwrap::lua::macros;

    if (!fs::exists(configFile)) return workspace;

    auto* L = luaL_newstate();
    if (!L) return workspace;
    luaL_openlibs(L);

    // Provide a no-op is_host() so Lua files with conditionals don't error
    luaL_dostring(L, "function is_host() return false end");

    if (luaL_dofile(L, configFile.string().c_str()) != LUA_OK) {
        log::warn("failed to parse legacy config: {}", lua_tostring(L, -1));
        lua_close(L);
        return workspace;
    }

    // Read xim table: { pkg_name = "version", ... }
    lua_getglobal(L, "xim");
    if (lua_type(L, -1) == LUA_TTABLE) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            if (lua_type(L, -2) == LUA_TSTRING) {
                std::string key = lua_tostring(L, -2);
                // Skip non-package entries
                if (key != "xppcmds") {
                    std::string version;
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        version = lua_tostring(L, -1);
                    }
                    workspace[key] = version;
                }
            }
            lua_pop(L, 1); // pop value, keep key for next iteration
        }
    }
    lua_pop(L, 1); // pop xim

    // Fallback: older format uses xlings_deps = "cpp, vscode, mdbook"
    if (workspace.empty()) {
        lua_getglobal(L, "xlings_deps");
        if (lua_type(L, -1) == LUA_TSTRING) {
            std::string deps = lua_tostring(L, -1);
            std::istringstream ss(deps);
            std::string token;
            while (std::getline(ss, token, ',')) {
                auto start = token.find_first_not_of(" \t");
                auto end = token.find_last_not_of(" \t");
                if (start != std::string::npos) {
                    workspace[token.substr(start, end - start + 1)] = "";
                }
            }
        }
        lua_pop(L, 1);
    }

    lua_close(L);
    return workspace;
}

// Generate .xlings.json from a workspace map
void generate_xlings_json_(const std::filesystem::path& dir, const xvm::Workspace& workspace) {
    nlohmann::json ws;
    for (auto& [name, version] : workspace) {
        ws[name] = version;
    }
    nlohmann::json root;
    root["workspace"] = ws;
    auto outPath = dir / ".xlings.json";
    luban::platform::write_string_to_file(outPath.string(), root.dump(2));
}

// Normalize a target-spec from positional args for the single-target
// commands (remove/update/info — `use` has its own list-versions
// semantic and parses inline).
//
// Accepted forms (equivalent):
//   1 positional, contains '@'   →  passed as-is  (e.g. "node@22.17.1")
//   1 positional, no '@'         →  passed as-is  (bare name; the cmd
//                                    decides what to do — typically
//                                    "use the active version")
//   2 positionals                →  folded into "<arg0>@<arg1>"
//
// Rejected:
//   3+ positionals
//   2 positionals where arg0 already contains '@' (ambiguous)
//
// Returns false (with a logged error) on bad input. Caller should
// `return 1` on false.
bool parse_target_spec_(const mcpplibs::cmdline::ParsedArgs& args,
                        std::string& out) {
    auto n = args.positional_count();
    if (n == 0) {
        log::error("missing target argument");
        return false;
    }
    if (n > 2) {
        log::error("too many positional arguments (expected 1 or 2, got {})", n);
        log::error("  hint: use `<name>@<version>` or `<name> <version>`");
        return false;
    }
    auto first = std::string(args.positional(0));
    if (n == 1) {
        out = std::move(first);
        return true;
    }
    // n == 2: "<name> <version>" form. The first arg must be a bare
    // name — if it already includes '@', the user gave us two version
    // hints and we can't reconcile.
    if (first.find('@') != std::string::npos) {
        auto bare = first.substr(0, first.find('@'));
        log::error("ambiguous target: '{}' already includes @<version>, "
                   "but a separate version '{}' was also given",
                   first, std::string(args.positional(1)));
        log::error("  hint: pick one of `{}` or `{} {}`",
                   first, bare, std::string(args.positional(1)));
        return false;
    }
    out = first + "@" + std::string(args.positional(1));
    return true;
}

// `--platform <word>` of a command, put to its targets. False, said, where it cannot be.
bool take_platform_(const mcpplibs::cmdline::ParsedArgs& args, std::span<std::string> targets, bool starts) {
    const auto taken = xim::take_platform(targets, std::string(args.value("platform").value_or("")), starts);
    if (!taken) log::error("--platform: {}", taken.error());
    return taken.has_value();
}

// Install packages from project .xlings.json workspace
// `install --system` (deployment M, SubOS design part 2 §10): the system
// layer is a home of its own -- root's, /xlings unless XLINGS_SYSTEM_LAYER
// names another -- and the install runs in it. Every user's profile puts its
// programs after their home's own, so a user's version wins and the system's
// is used without a copy; nobody but root can write it.
// A command for a Luban system in a prefix domain runs where it lives (part 3
// §3.4): in its domain's namespace, where /xlings is the home. nullopt: the
// subos is not in one, and the command goes on here.
std::optional<int> run_in_domain_(const std::string& name, const std::vector<std::string>& arguments) {
    auto scope = xlings::home::domain_producer::read_scope(Config::paths().homeDir, name);
    if (!scope) { log::error("{}", scope.error()); return 1; }
    if (!*scope) return std::nullopt;
    auto rc = xlings::home::domain_producer::run((**scope).domain, arguments, std::nullopt, true);
    if (!rc) { log::error("{}", rc.error()); return 1; }
    return *rc;
}

// Whether the SubOS `--subos` names is there; where it is not, that is said, and for a system of its owner's with
// the same command in it: `command` without the option that names it, and without the confirmation.
bool named_subos_there_(EventStream& stream, const std::string& name, const std::vector<std::string>& command) {
    if (!name.empty() && std::filesystem::is_directory(Config::subos_dir(name))) return true;
    std::string inside = "xlings";
    for (std::size_t i = 0; i < command.size(); ++i) {
        if (command[i] == "--subos") ++i;
        else if (command[i] != "-y") inside += " " + command[i];
    }
    subos::say_absent(name, stream, inside);
    return false;
}

// `--subos <name>` (design §9): the command acts on that SubOS, set the way `subos runtime` does -- the
// override recomputes the cached paths, the variable is what the activation path re-reads. The project's own
// (`--subos _` inside a project) is where a command already acts. `command` is the same command for a Luban
// system in a prefix domain, which answers where it lives (part 3 §3.4): in its domain's store, at its paths.
// nullopt: the command goes on here; else its exit code.
std::optional<int> act_on_subos_(EventStream& stream, const std::string& name, const std::vector<std::string>& command) {
    if (Config::names_project_subos(name)) return std::nullopt;
    if (!named_subos_there_(stream, name, command)) return 1;
    if (auto rc = run_in_domain_(name, command)) return rc;
    luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", name);
    (void)Config::set_active_subos_override(name);
    return std::nullopt;
}

int install_into_system_layer_(const std::vector<std::string>& targets, bool yes, bool reconfig,
                               const std::string& from) {
    namespace fs = std::filesystem;
    const char* named = std::getenv("XLINGS_SYSTEM_LAYER");
    const auto layer = fs::path(named && *named ? named : "/xlings");
    if (targets.empty()) {
        log::error("install --system needs the packages to install");
        return 2;
    }
    if (!luban::subos::door::is_admin()) {
        log::error("the system layer {} is root's: sudo xlings install --system ...", layer.string());
        return 13;
    }
    std::error_code ec;
    fs::create_directories(layer / "bin", ec);
    if (ec) {
        log::error("cannot initialize the system layer {}: {}", layer.string(), ec.message());
        return 1;
    }
    if (!fs::exists(layer / ".xlings-home", ec)) {
        std::ofstream(layer / ".xlings-home") << "{\n  \"layout\": 2,\n  \"mode\": \"multi\"\n}\n";
    }
    // Its entry: this binary when it is a system package's (the package
    // manager updates it), a copy of it otherwise.
    const auto exe = luban::platform::get_executable_path();
    const auto entry = layer / "bin" / "xlings";
    if (!fs::exists(entry, ec)) {
        std::string failure;
        if (home::describe_entry(exe, layer).system) {
            fs::create_symlink(exe, entry, ec);
            if (ec) failure = ec.message();
        } else if (auto copied = mcpplibs::os::fs::copy_file(exe, entry); !copied) {
            failure = copied.error().message();
        }
        if (!failure.empty()) {
            log::error("cannot place {}: {}", entry.string(), failure);
            return 1;
        }
    }
    luban::platform::set_env_variable("XLINGS_HOME", layer.string());
    luban::platform::unset_env_variable("XLINGS_ACTIVE_SUBOS");
    if (int rc = luban::platform::run_argv_with_timeout(std::vector<std::string>{entry.string(), "self", "init"},
                                                 std::chrono::hours(1));
        rc != 0)
        return rc;
    std::vector<std::string> argv{entry.string(), std::string("install")};
    if (yes) argv.push_back("-y");
    if (reconfig) argv.push_back("--reconfig");
    if (!from.empty()) argv.insert(argv.end(), {"--from", from});
    argv.insert(argv.end(), targets.begin(), targets.end());
    const int rc = luban::platform::run_argv_with_timeout(argv, std::chrono::hours(6));
    if (rc == 0)
        log::info("in the system layer {}: every user's shell finds it after their own "
                  "(their profile, from the next shell on)", layer.string());
    return rc;
}

// The declaration's [policy] is taken by `install` (XT-21): its programs start confined from now
// on, through the light environment's kit; a declaration without one takes none.
int take_isolation_(const nlohmann::json& settings, const std::filesystem::path& dir,
                    const std::filesystem::path& subosDir, const std::filesystem::path& projectRoot) {
    const auto resolved = view::isolation::resolve(settings.value("policy", nlohmann::json()), dir, subosDir,
                                                   projectRoot);
    if (auto taken = view::isolation::take(view::isolation::state_file(projectRoot, subosDir), resolved); !taken) {
        log::error("{}", taken.error());
        return 1;
    }
    if (resolved.is_object()) {
        std::string writes;
        for (const auto& m : resolved["mounts"])
            if (m.value("rw", true)) writes += (writes.empty() ? "" : ", ") + m.value("src", std::string());
        const auto net = resolved.value("net", std::string("host"));
        log::println("its programs start confined: they write {}{}", writes.empty() ? std::string("nothing") : writes,
                     net == "host" ? std::string() : std::format(", with net {}", net));
        // XT-22a: said where it is taken, and not first by the program that does not start.
        if (net == "nat" || net == "proxy")
            log::warn("none of them starts: net = \"{}\" is set up before a program runs, which a declared environment has no step for; "
                      "write net = \"none\" or \"host\"", net);
    }
    return 0;
}

// One install as the command line runs it, reporting each requested package (design 2026-12-15 D118).
int run_install_(EventStream& stream, std::span<const std::string> targets, bool yes, bool global, bool use_after, bool reconfig,
                 std::vector<InstalledTarget>& out) {
    std::vector<xim::InstallTargetReport_> report;
    const int rc = xim::cmd_install(targets, yes, false, stream, global, nullptr, false, use_after, nullptr, reconfig, &report);
    for (const auto& t : report) out.push_back({t.request, t.namespaceName, t.name, t.version, t.status, t.payloadDir});
    return rc;
}

// The scope, with the indexes to read a bare package name by.
Declaring naming_(Declaring d) {
    d.full_name = xim::full_name;
    // Selected by nobody here, it is in no SubOS: a payload its asker uses by its version.
    if (xim::selection_kept()) d.phrase = "in the store";
    return d;
}

void set_install_words_(const std::string& scope, bool follows, std::map<std::string, std::string> pins, std::set<std::string> by_name,
                        bool keeps_platform) {
    xim::set_install_context({.scope = scope, .declaration_follows = follows, .pins = std::move(pins), .by_name = std::move(by_name),
                              .keeps_platform = keeps_platform});
}

void emit_declaration_(EventStream& stream, const nlohmann::json& record) {
    stream.emit(DataEvent{"declaration", record.dump()});
}

bool verbose_() { return log::get_level() == log::Level::Debug; }

int install_from_project_config_(EventStream& stream, bool reconfig, bool locked, bool no_declare) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto cwd = fs::current_path(ec);
    if (ec) return 1;
    auto homeDir = Config::paths().homeDir;

    // Walk up from cwd looking for the project's declaration (xlings.toml, or .xlings.json)
    fs::path cur = cwd;
    while (!cur.empty()) {
        auto curNorm = fs::weakly_canonical(cur, ec);
        auto homeNorm = fs::weakly_canonical(homeDir, ec);
        // The home and its environments are not projects (an environment's xlings.toml is its own).
        if (curNorm == homeNorm || home_identity::is_subos_of_a_home(cur)) {
            auto parent = cur.parent_path();
            if (parent == cur) break;
            cur = parent;
            continue;
        }

        // The declaration a person writes (design 2026-12-11 §5.3): xlings.toml first; a
        // .xlings.json beside it is not read as one (XT-25).
        // Of the project's SubOS this command acts on (D123): the default's, or a variant's.
        const auto variant = Config::has_project_config() && Config::project_dir() == cur ? Config::project_variant() : std::string{};
        if (const auto toml = view::declaration_file(cur, variant); fs::is_regular_file(toml, ec)) {
            auto declared = view::compose(toml);
            if (!declared) {
                log::error("{}", declared.error().message);
                return 1;
            }
            const auto targets = xim::declared_targets(declared->settings.value("workspace", nlohmann::json::object()), toml,
                                                         declaring_project_(cur, no_declare).here);
            int rc = 0;
            if (targets.empty())
                log::println("project {} declares no packages", declaring_project_(cur, no_declare).name);
            else
                rc = install_declaring_(naming_(declaring_project_(cur, no_declare)), targets, /*edit_declaration=*/false, locked,
                                        &declared->settings["workspace"],
                                        [&](std::span<const std::string> asked, std::vector<InstalledTarget>& out) { return run_install_(stream, asked, true, false, true, reconfig, out); },
                                        set_install_words_, xim::index_here, [&](const nlohmann::json& r) { emit_declaration_(stream, r); },
                                        verbose_());
            // The declaration changes how programs run only through `install` (design 2026-12-11
            // §5.7, D3): its [envs] are taken now, and named (with -v, their values).
            if (rc == 0) {
                const auto vars = declared->settings.value("envs", nlohmann::json::object());
                if (auto taken = view::envs::take_project_envs(cur, vars); !taken) {
                    log::error("{}", taken.error());
                    return 1;
                }
                if (vars.is_object() && !vars.empty()) {
                    std::string names;
                    for (auto it = vars.begin(); it != vars.end(); ++it)
                        names += (names.empty() ? "" : ", ") + it.key()
                               + (log::get_level() == log::Level::Debug ? " = " + it.value().dump() : std::string{});
                    log::println("this project sets {}", names);
                }
                if (take_isolation_(declared->settings, cur, Config::subos_scope().root, cur) != 0) return 1;
            }
            return rc;
        }

        // Then a person's .xlings.json (XT-26)
        auto cfg = cur / ".xlings.json";
        if (fs::exists(cfg, ec) && fs::is_regular_file(cfg, ec)) {
            try {
                auto content = luban::platform::read_file_to_string(cfg.string());
                auto json = nlohmann::json::parse(content, nullptr, false);
                if (!json.is_discarded() && json.contains("workspace") && json["workspace"].is_object()) {
                    const auto targets = xim::declared_targets(json["workspace"], cfg, declaring_project_(cur, no_declare).here);
                    if (!targets.empty()) {
                        // Project-config install: the workspace file declares
                        // which versions should be active in this subos, so
                        // force-activate to keep workspace state in sync with
                        // the config.
                        return xim::cmd_install(targets, true, false, stream,
                                                /*forceGlobal=*/false,
                                                /*cancel=*/nullptr,
                                                /*dryRun=*/false,
                                                /*useAfterInstall=*/true,
                                                /*allInStore=*/nullptr,
                                                reconfig);
                    }
                }
            } catch (...) {
                log::error("failed to parse {}", cfg.string());
                return 1;
            }
        }

        // Fallback: try legacy config.xlings (Lua format)
        auto legacyCfg = cur / "config.xlings";
        if (fs::exists(legacyCfg, ec) && fs::is_regular_file(legacyCfg, ec)) {
            auto workspace = parse_legacy_config_(legacyCfg);
            if (!workspace.empty()) {
                log::println("detected legacy config: {}", legacyCfg.string());
                log::println("generating .xlings.json from config.xlings ...");
                generate_xlings_json_(cur, workspace);
                log::println("generated: {}", (cur / ".xlings.json").string());
                auto targets = Config::workspace_install_targets(workspace);
                return xim::cmd_install(targets, true, false, stream,
                                        /*forceGlobal=*/false,
                                        /*cancel=*/nullptr,
                                        /*dryRun=*/false,
                                        /*useAfterInstall=*/true,
                                        /*allInStore=*/nullptr,
                                        reconfig);
            }
        }

        auto parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }

    // Outside a project: what the environment the shell is in declares (<home>/subos/<n>/xlings.toml,
    // XT-3).
    if (const auto toml = view::environment_declaration(Config::global_subos_dir()); fs::is_regular_file(toml, ec)) {
        auto declared = view::read(toml, view::Declares::Environment);
        if (!declared) {
            log::error("{}", declared.error().message);
            return 1;
        }
        const auto targets = xim::declared_targets(declared->settings.value("workspace", nlohmann::json::object()), toml,
                                                     declaring_(false, "", no_declare, false).here);
        int rc = 0;
        if (!targets.empty())
            rc = install_declaring_(naming_(declaring_(false, "", no_declare, false)), targets, /*edit_declaration=*/false, locked,
                                    &declared->settings["workspace"],
                                    [&](std::span<const std::string> asked, std::vector<InstalledTarget>& out) { return run_install_(stream, asked, true, false, true, reconfig, out); },
                                    set_install_words_, xim::index_here, [&](const nlohmann::json& r) { emit_declaration_(stream, r); },
                                    verbose_());
        else
            log::println("subos {} declares no packages", Config::global_subos_dir().filename().string());
        if (rc == 0) {
            const auto dir = Config::global_subos_dir();
            rc = take_isolation_(declared->settings, dir, dir, {});
        }
        return rc;
    }

    ui::print_tip("`xlings subos new --project` makes this directory a project; `xlings install <package>` adds a package");
    return 0;
}

// Settings whose value may be OMITTED, meaning "show me the choices".
//
// cmdline 0.0.2 has no optional-value option: `takes_value()` makes the value
// mandatory and the parse fails before any of this program runs, with
// "option --theme requires a value". That is accurate and unhelpful -- the
// values are a short known list, and somebody typing the bare flag is usually
// asking to see it.
//
// So argv is rewritten before parsing: a flag from this set that is last, or
// followed by another option, gets a sentinel value. Everything downstream
// sees an ordinary value and decides what to do with it (see
// `choose_setting_value_`). This is the same heuristic every parser with real
// optional-value support uses; doing it here keeps it out of the shared
// library until that support exists.
std::vector<std::string> inject_omitted_values_(int argc, char* argv[]) {
    static constexpr std::string_view kOptional[] = {
        "--lang", "--mirror", "--ui-mode", "--theme", "--icons", "--hook-boundary", "--interactive", "--update-notice",
    };
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(argc) + 2);
    for (int i = 0; i < argc; ++i) {
        std::string_view tok(argv[i]);
        out.emplace_back(tok);
        if (tok.find('=') != std::string_view::npos) continue;
        if (std::ranges::find(kOptional, tok) == std::ranges::end(kOptional)) continue;
        // The value is missing when nothing follows, or when what follows is
        // another option rather than a value.
        const bool has_value = (i + 1 < argc) && argv[i + 1][0] != '-';
        if (!has_value) out.emplace_back(kValueOmitted);
    }
    return out;
}

// A command that changes nothing in the home: a read-only one, or a dry run
// (which says what would happen). It starts no journal and is not the first
// command of an upgrade.
bool changes_nothing_(std::span<const std::string_view> words) {
    // `interface --version` is a program asking which protocol this is.
    if (words.size() == 2 && words[0] == "interface" && words[1] == "--version") return true;
    return home::is_read_only_command(words) || std::ranges::find(words, std::string_view("--dry-run")) != words.end();
}

// The environment's names an operation's journal keeps: what changes how
// xlings behaves, never what a user's other programs keep there.
std::vector<std::string> journal_env_names_() {
    std::vector<std::string> out;
    for (const auto& name : luban::journal::redact_env(luban::platform::environment())) {
        const bool kept = name.starts_with("XLINGS_") || name.starts_with("LUBAN_") || name == "LANG"
            || name.starts_with("LC_") || name == "TERM" || name == "SHELL" || name == "DISPLAY"
            || name == "WAYLAND_DISPLAY" || name.ends_with("_PROXY") || name.ends_with("_proxy");
        if (kept) out.push_back(name);
    }
    return out;
}

// Where a command that changes something runs (design 2026-10-21 §3.0):
// here (-1: the caller goes on), or it was sent to the broker or refused,
// and this is its exit code. `words` is the command without global flags;
// what reaches the broker is the command as given, its global flags too, so
// the events it emits (--agent, --json) are the ones the caller asked for.
int route_(const std::vector<std::string>& words, int argc, char* argv[]) {
    namespace where = luban::subos::situation;
    if (words.empty()) return -1;
    const auto& paths = Config::paths();
    const auto s = where::measure(paths.systemLayer.empty() ? paths.homeDir : paths.systemLayer);
    if (s.place == where::Place::Host) return -1;
    const char* active = std::getenv("XLINGS_ACTIVE_SUBOS");
    const auto cls = luban::subos::broker::classify(words, active ? active : s.system);
    std::string line;
    for (const auto& w : words) line += " " + w;
    const auto scope = Config::changes_a_project() ? where::Scope::Project : where::Scope::Environment;
    switch (where::route(s, cls.touch, scope)) {
        case where::Way::Here:
            return -1;
        case where::Way::Broker: {
            std::vector<std::string> given;
            for (int i = 1; i < argc; ++i) given.emplace_back(argv[i]);
            if (given.empty() || given.front() != words.front()) given = words;
            return luban::subos::broker::forward(given);
        }
        case where::Way::Admin:
            diag::emit({
                .code    = "subos.needs_admin",
                .summary = cls.touch == where::Touch::Index
                    ? "updating the index changes it for every user of this system"
                    : "this changes the system for every user",
                .actions = { { "as the administrator", "sudo xlings" + line } },
                .nothingChanged = true,
            });
            return 77;
        case where::Way::Owner:
            diag::emit({
                .code    = "subos.owner_only",
                .summary = s.place == where::Place::Sandbox
                    ? "E_PERMISSION: only the owner, outside the sandbox, can do this"
                    : "E_PERMISSION: this computer's store is its owner's: do it on the host",
                .actions = { { "as the owner, on the host", "xlings" + line } },
            });
            return luban::subos::broker::kExitPermission;
        case where::Way::NoBroker:
            diag::emit({
                .code    = "subos.no_broker",
                .summary = "this computer's store is read-only here, and the host's luban has no broker for it",
                .actions = { { "on the host, a newer luban", owner::command("upgrade") },
                             { "for yourself, without sudo", "xlings" + line } },
                .nothingChanged = true,
            });
            return luban::subos::broker::kExitPermission;
    }
    return -1;
}

// The parser's tree: the declared one (libxlings/src/cli/spec.cpp), with the agent's
// sheets -- docs/xlings-skills, rendered into xlings.skills by build.mcpp --
// answering `--agent-skill-doc` on every command (design 2026-11-27 §22.3
// item 4). The sheet of a command without its own is its nearest parent's.
mcpplibs::cmdline::App make_app_(const luban::climodel::Binder& bind = {}) {
    auto app = luban::climodel::to_cmdline(spec::root(), Info::VERSION, bind);
    mcpplibs::cmdline::agent_skills::install_default(app, xlings::skills::sheets);
    return app;
}

// The root's help, from the declared tree: the common commands, or with
// `--all` every one.
void print_root_help_(bool all) {
    std::vector<ui::HelpOpt> commands, options;
    std::size_t more = 0;
    for (const auto& command : spec::root().children) {
        if (command.level != spec::Level::Common && !all) { ++more; continue; }
        commands.push_back({command.name, std::string(i18n::tr(command.description))});
    }
    for (const auto& option : spec::root().options)
        options.push_back({option.syntax, std::string(i18n::tr(option.description))});
    ui::print_help(Info::VERSION, commands, options, more);
}

// `--json` on a read command (D10; interface-ndjson-v1 §7): the command runs as it does, its
// rendering off; stdout is its records as one JSON document -- the record's payload when it
// declares one kind, else an object by kind (a kind emitted more than once is an array). Warnings
// and errors go to stderr; status lines are not written.
int print_records_(EventStream& stream, int renderer, std::span<const std::string> kinds,
                   const std::function<int()>& run) {
    std::map<std::string, std::vector<nlohmann::json>> got;
    const int capture = stream.on_event([&](const Event& e) {
        if (const auto* d = std::get_if<DataEvent>(&e); d && std::ranges::contains(kinds, d->kind))
            got[d->kind].push_back(nlohmann::json::parse(d->json, nullptr, false));
        // An error is said on stderr, as without --json.
        if (const auto* er = std::get_if<ErrorEvent>(&e)) {
            show_error_(*er);
        }
    });
    stream.set_enabled(renderer, false);
    log::reserve_stdout(true);
    const auto level = log::get_level();
    if (level == log::Level::Info) log::set_level(log::Level::Warn);
    const int rc = run();
    log::set_level(level);
    log::reserve_stdout(false);
    stream.set_enabled(renderer, true);
    stream.remove_listener(capture);
    const auto one = [&](const std::string& kind) -> nlohmann::json {
        const auto& v = got[kind];
        return v.size() == 1 ? v.front() : nlohmann::json(v);
    };
    if (got.empty()) return rc;
    nlohmann::json out = nlohmann::json::object();
    if (kinds.size() == 1) out = one(kinds.front());
    else for (const auto& kind : kinds) if (got.contains(kind)) out[kind] = one(kind);
    std::println(std::cout, "{}", out.dump(2));
    return rc;
}

// A usage error the declaration's own check finds where the parser accepts
// the words (a surplus word, an option's value missing before another
// option): said as the parser says its own, and exit 2.
int usage_error_(const spec::CliError& error) {
    return say_usage_error_(error.message, error.command.empty() ? "xlings" : error.command);
}

// The xlings selection belongs to the home (design 2026-12-17 D143): a command whose target is
// xlings acts on the home's SubOS (default) and declares nothing, whatever the active SubOS or the
// project; a root system with a selection of its own keeps acting on itself. A command naming
// xlings beside other packages is a usage error: the two belong to different scopes.
// -1: the caller goes on; else the exit code.
int xlings_acts_on_home_(std::span<const std::string> targets, std::string_view command, bool* names = nullptr) {
    const auto bare = [](std::string_view word) {
        word = word.substr(0, word.find('@'));
        if (const auto colon = word.find(':'); colon != std::string_view::npos) word = word.substr(colon + 1);
        return word;
    };
    const auto named = std::ranges::count_if(targets, [&](const std::string& t) { return bare(t) == "xlings"; });
    if (names) *names = named > 0;
    if (named == 0) return -1;
    if (named != static_cast<std::ptrdiff_t>(targets.size()))
        return usage_error_({.message = std::format("xlings belongs to the home, the other packages to this scope: "
                                                    "`xlings {} xlings` alone, then the others", command),
                             .command = std::format("xlings {}", command)});
    const auto home = Config::paths().homeDir;
    const auto scope = Config::xvm_artifact_subos_dir();
    if (scope.parent_path() == luban::subos::HomeView{home}.subos_root()) {
        const auto name = scope.filename().string();
        if (auto kind = xlings::subos_root::read_kind(home, name);
            kind && *kind == luban::subos::roles::Kind::Rootfs
            && !xlings::entry::resolve::selection_of(scope, "xlings").empty())
            return -1;
    }
    Config::set_force_global_scope(true);
    luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", "default");
    (void)Config::set_active_subos_override("default");
    return -1;
}

// `self update --check` (design 2026-12-17 D154): the index's pointer is read, and what it says of
// xlings is told -- a newer version, the advisories of this one -- without installing anything.
int self_update_check_(EventStream& stream) {
    Config::set_force_global_scope(true);
    (void)Config::set_active_subos_override("default");
    const int rc = xim::cmd_update_for_client(stream);
    const auto newer = update_notice::pending();
    const auto advisories = update_notice::advisories();
    stream.emit(DataEvent{"update_available",
                          nlohmann::json{{"version", newer.value_or(std::string{})},
                                         {"current", std::string(Info::VERSION)},
                                         {"advisories", [&] {
                                              auto a = nlohmann::json::array();
                                              for (const auto& x : advisories)
                                                  a.push_back({{"id", x.id}, {"level", x.level}, {"summary", x.summary},
                                                               {"fixed_in", x.fixed_in}});
                                              return a;
                                          }()}}.dump()});
    if (newer)
        log::println("xlings  {} is available (this is {})", *newer, Info::VERSION);
    else if (rc == 0)
        log::done("xlings  {} is the latest", Info::VERSION);
    for (const auto& a : advisories)
        log::println("{}", ui::glyph::mark(ui::glyph::warn, std::format("advisory {}{}", a.summary,
                                                               a.fixed_in.empty() ? std::string{} : " · fixed in " + a.fixed_in)));
    if (newer || !advisories.empty()) log::next("xlings self update");
    return rc;
}

int dispatch_(int argc, char* argv[]) {
    // Tab completion. Handled before anything else so a Tab press does not pay
    // for the event stream, theme, i18n or the capability registry — its
    // consumer is a shell, not a person. The profiles that invoke it live in
    // libxlings/src/core/xself/profile_resources.cppm.
    //
    // Found as the first non-flag token rather than strictly argv[1]: global
    // flags may precede it (`--verbose`), and `--ui-mode`'s value is not a
    // command.
    for (int i = 1; i < argc; ++i) {
        std::string_view token{argv[i]};
        if (token.starts_with("-")) {
            if (token == "--ui-mode" && i + 1 < argc) ++i;
            continue;
        }
        if (token == "__complete") return run_completion_(argc, argv, i);
        // The host door an image started this program as (design 2026-12-12-host-door-design.md
        // §5): the host's provider and the SubOS environment's verbs, answered over the channel
        // at this program's input until the image closes it. Plumbing: in no help, no completion.
        if (token == "__door") {
            auto channel = mcpplibs::os::channel::endpoint::from_input();
            if (!channel) {
                log::error("__door is started by an image, with a channel at its input: {}", channel.error().message());
                return 2;
            }
            EventStream stream;
            auto provider = luban::hostdoor::host::provider();
            luban::subos::door::add_environment_verbs(provider, subos::make_ports(stream));
            luban::subos::door::worker::add_door_verbs(provider);
            luban::platform::offer_machine_etc_verbs(provider);
            provider.serve(*channel);
            return 0;
        }
        // The last step of `self update`, run by the version it switched to: the upgrade the new
        // version's first command would run, said as the update's last line (design 2026-12-17
        // D149). Plumbing: in no help, no completion.
        if (token == "__upgrade-finish") return xself::upgrade::finish();
        // An index's CI holds an asset to the payload rules (design
        // 2026-11-27 §8.2, K2): plumbing, in no help, no completion.
        if (token == "__payload-check") {
            std::string dir, arch;
            bool asJson = false;
            for (int k = i + 1; k < argc; ++k) {
                const std::string_view a{argv[k]};
                if (a == "--json") asJson = true;
                else if (a == "--arch" && k + 1 < argc) arch = argv[++k];
                else if (!a.starts_with('-')) dir = std::string(a);
            }
            return xim::cmd_payload_check(dir, arch, asJson);
        }
        // A user's view adding to the system's store, as the administrator
        // (design 2026-10-20 §4.4): an install that the elevation door ran;
        // it activates nothing another version already holds (install never
        // switches unasked). Plumbing: in no help, no completion.
        if (token == "__store-add") {
            // Run where the store can be written: the administrator's, the
            // view's own process never (it is the layer above).
            if (!Config::paths().systemLayer.empty() || !luban::platform::can_write(Config::paths().homeDir)) {
                // A machine's shared store is the host's: its broker adds to it.
                if (Config::paths().systemLayer.empty()) {
                    std::vector<std::string> words{"__store-add"};
                    for (int k = i + 1; k < argc; ++k) words.emplace_back(argv[k]);
                    if (const int rc = route_(words, argc, argv); rc >= 0) return rc;
                }
                log::error("__store-add writes the system's store: the administrator's (sudo)");
                return 77;
            }
            // Into the store and no declaration: whose it is, is written by who asked.
            std::vector<std::string> words{argv[0], "install", "-y", "--no-declare"};
            for (int k = i + 1; k < argc; ++k) words.emplace_back(argv[k]);
            std::vector<char*> forwarded;
            for (auto& w : words) forwarded.push_back(w.data());
            forwarded.push_back(nullptr);
            // Into the store for who asked, not in use for everyone (part 2 J33): the version is the system's
            // (registered), and what the system runs is what it ran.
            return xim::keeping_selection([&] { return dispatch_(static_cast<int>(words.size()), forwarded.data()); });
        }
        break;
    }
    if (argc == 2
        && std::string_view{argv[1]} == "--command-reference-json") {
        std::println("{}", spec::reference_json().dump());
        return 0;
    }
    if (argc == 2
        && std::string_view{argv[1]} == "--xpkg-api-json") {
        std::println("{}", xim::xpkg_interface_json().dump());
        return 0;
    }
    if (argc == 2
        && std::string_view{argv[1]} == "--diagnostic-codes-json") {
        std::println("{}", luban::diag::to_json(diag::codes::table()).dump());
        return 0;
    }
    using namespace mcpplibs;

    // `help <command>...` is `<command>... --help` (design 2026-11-27 §22.3
    // item 6), and `help` alone the root's help.
    std::vector<std::string> helpWords;
    std::vector<char*> helpArgv;
    if (argc >= 2 && std::string_view(argv[1]) == "help") {
        helpWords.emplace_back(argv[0]);
        for (int i = 2; i < argc; ++i)
            if (!std::string_view(argv[i]).starts_with('-')) helpWords.emplace_back(argv[i]);
        helpWords.emplace_back("--help");
        for (int i = 2; i < argc; ++i)
            if (std::string_view(argv[i]).starts_with('-')) helpWords.emplace_back(argv[i]);
        for (auto& word : helpWords) helpArgv.push_back(word.data());
        helpArgv.push_back(nullptr);
        argc = static_cast<int>(helpWords.size());
        argv = helpArgv.data();
    }

    // Where xlings's own words end: at `--`, or after the word that fills a
    // trailing argument (`script <file> [args...]`, `subos exec <name>
    // <command...>`). What follows is another program's, `--help` and `-v`
    // included, and nothing below reads it as xlings's.
    std::vector<std::string_view> allWords;
    for (int i = 1; i < argc; ++i) allWords.emplace_back(argv[i]);
    const int ownEnd = 1 + static_cast<int>(spec::passthrough_from(spec::root(), allWords));

    // Scan for global flags (--verbose, -v, --quiet, -q, --agent) anywhere
    // in argv so they work regardless of position.
    // The audience is DECLARED, never inferred from a terminal (design §13):
    // `--agent` for one command, XLINGS_AGENT_MODE=1 for a whole process tree
    // (0 declares a human). Exported below so every xlings this one starts --
    // including the one inside a sandbox, where the variable is allow-listed
    // -- keeps the same contract.
    bool agent_mode = [] {
        const char* v = std::getenv("XLINGS_AGENT_MODE");
        return v != nullptr && std::string_view(v) == "1";
    }();
    std::string uiModeFlag;
    for (int i = 1; i < ownEnd; ++i) {
        std::string_view a { argv[i] };
        if (a == "--verbose" || a == "-v") log::set_level(log::Level::Debug);
        else if (a == "--quiet" || a == "-q") log::set_level(log::Level::Error);
        else if (a == "--agent") agent_mode = true;
        else if (a.starts_with("--ui-mode=")) {
            uiModeFlag = std::string(a.substr(std::string_view{"--ui-mode="}.size()));
        }
        else if (a == "--ui-mode" && i + 1 < ownEnd) {
            uiModeFlag = std::string(argv[i + 1]);
        }
    }

    // Who reads this is known before the home is: a usage error is answered without one.
    install_front_();
    (void)resolve_frontend_(uiModeFlag, agent_mode, false);

    // A root's or a machine's operation is Luban's (convergence design §5.4): said before the parse
    // can call it unknown, with the luban command that does it (`subos.luban_tier`).
    if (argc >= 3 && std::string_view(argv[1]) == "subos") {
        const std::string_view sub = argv[2];
        if (sub == "boot" || sub == "rollback" || sub == "export") {
            std::string rest;
            for (int i = 3; i < argc; ++i) rest += std::string(" ") + argv[i];
            std::vector<diag::Action> ways;
            if (sub == "boot") {   // what a machine starts from is written: a drive, or an image
                const std::string name = argc > 3 && argv[3][0] != '-' ? argv[3] : "<name>";
                ways = {{"a drive, with luban", owner::command("write", name, " <device>")}, {"an image, with luban", owner::command("export", name, " <file>.iso")}};
            } else {
                ways = {{"with luban", sub == "export" ? owner::command("export", "<name> <file>", " (.tar, .iso, .img, .qcow2, a directory)")
                                                       : owner::command(sub, {}, rest)}};
            }
            if (std::error_code ec; !std::filesystem::exists(luban::platform::get_executable_path().parent_path() / std::string(owner::program()), ec))
                ways.push_back({"install luban first", "xlings install " + std::string(owner::program())});
            diag::emit({.code = "subos.luban_tier",
                        .summary = sub == "boot" ? "what a machine starts from is Luban's: it writes a root onto a drive or into an image"
                                   : sub == "rollback" ? "a root's generations are Luban's: it rolls a root back"
                                   : "an image of a root is Luban's: it writes the root around the system home xlings gives it",
                        .actions = std::move(ways)});
            return 1;
        }
    }

    // Answered before the home is read (design 2026-11-27 §22.3 item 3): a
    // usage error (with the closest name and the help to read, exit 2) and
    // the agent's sheet. The declared tree is the parser's (xlings.cli.cmdline).
    // Plumbing (`subos __restore`) is in no declaration, and is not checked here:
    // a command word in `__`, not a value (`index use __mine 1.0`).
    const bool plumbingWords = [&] {
        std::vector<std::string_view> path;
        for (const auto word : allWords | std::views::take(ownEnd - 1)) {
            if (word.starts_with('-')) continue;
            const auto* node = path.empty() ? &spec::root() : spec::find(path);
            if (!node || node->children.empty()) return false;
            if (word.starts_with("__")) return true;
            path.push_back(word);
        }
        return false;
    }();
    if (argc > 1 && !plumbingWords) {
        auto early = make_app_();
        auto words = inject_omitted_values_(argc, argv);
        auto parsed = early.parse_silent(std::span<const std::string>(words));
        if (!parsed && parsed.error().is_error()) {
            if (const auto shown = show_parse_error_(parsed.error())) return *shown;
            return early.run(std::span<const std::string>(words));
        }
        if (parsed) {
            if (const auto answered = early.answer_flags(*parsed)) return *answered;
            // A command group named alone (`xlings subos`): its commands,
            // each with its line, and exit 2 (design §22.3 item 6). `index`
            // alone lists the indexes.
            const std::string named = parsed->command_path();
            std::vector<std::string_view> path;
            for (const auto part : std::views::split(std::string_view(named), '.'))
                path.emplace_back(part.begin(), part.end());
            const auto* group = path.empty() ? nullptr : spec::find(path);
            if (group && !group->children.empty() && !(path.size() == 1 && path[0] == "index")) {
                std::string typed = "xlings";
                for (const auto part : path) typed += " " + std::string(part);
                return say_group_alone_(*group, typed);
            }
        }
    }

    // Create EventStream for core→UI decoupling
    EventStream stream;
    // Default TUI consumer for CLI mode (will be toggled in agent mode).
    // ErrorEvent/LogEvent surfacing keeps capability-emitted errors visible
    // to CLI users — without it, anything that emits an ErrorEvent (subos
    // operations, repo helpers) would silently fail in CLI mode.
    int tui_listener = stream.on_event([&stream](const Event& given) {
        const auto e = said_on_screen(given);
        if (auto* d = std::get_if<DataEvent>(&e)) {
            dispatch_data_event(*d);
        }
        else if (auto* p = std::get_if<PromptEvent>(&e)) {
            handle_prompt(stream, *p);
        }
        else if (auto* er = std::get_if<ErrorEvent>(&e)) {
            show_error_(*er);
        }
        else if (auto* step = std::get_if<ProgressEvent>(&e)) {
            ui::show_progress(*step);
        }
        else if (auto* l = std::get_if<LogEvent>(&e)) {
            show_log_(*l);
        }
    });

    // `lang` had a complete pipeline -- CLI option, locked write into
    // ~/.xlings.json, project override, `xlings config` echo, a documented
    // schema field, an e2e assertion, and a bilingual table -- and NOTHING
    // called this. It was a setting users could set, xlings would echo, and
    // that changed no output at all.
    i18n::set_language(Config::lang());
    load_configured_look_();

    // Build Capability Registry (for Agent/MCP use — CLI keeps direct dispatch)
    auto registry = capabilities::build_registry();

    if (const auto refused = resolve_frontend_(uiModeFlag, agent_mode, true)) return *refused;

    // Bare `xlings` (no args) used to silently exit 0 because the
    // help branch below requires fargc >= 2 (i.e. at least one arg).
    // Treat it as `xlings --help` instead — much friendlier for first
    // contact and matches what most modern package managers do.
    if (argc <= 1) {
        print_root_help_(false);
        return 0;
    }

    // Is there anyone to answer a question?
    //
    // One answer, resolved above: an explicit preference, gated by whether a
    // terminal is even attached and whether the caller announced itself as a
    // machine. Asking `ui::` rather than re-deriving it here is the point --
    // the version of this that tested `!agent_mode && stdout_is_terminal()`
    // locally was a second opinion, and second opinions are what this whole
    // change is about.
    stream.set_can_confirm(ui::frontend().readers.ask);
    stream.set_can_select(ui::frontend().select);

    // --agent: replace TUI listener with plain-text renderer, disable colors.
    // Unlike interface mode, we do NOT set tui_mode(true) — log output should
    // still reach the terminal, just without ANSI decoration.
    // The listener that renders data events for a person (or, with --agent, as plain text).
    int renderer = tui_listener;
    if (agent_mode) {
        luban::platform::set_env_variable("XLINGS_AGENT_MODE", "1");
        diag::show_codes(true);
        stream.set_enabled(tui_listener, false);
        log::enable_color(false);
        renderer = stream.on_event([&stream](const Event& given) {
            const auto e = said_on_screen(given);
            if (auto* d = std::get_if<DataEvent>(&e)) {
                agent::render_data_event(*d);
            }
            else if (auto* p = std::get_if<PromptEvent>(&e)) {
                // Reached only when something registered an auto-responder;
                // an unanswerable prompt is refused inside EventStream and
                // never emitted. Kept so a registered responder still works.
                stream.respond(p->id, p->defaultValue);
            }
            else if (auto* er = std::get_if<ErrorEvent>(&e)) {
                std::println(stderr(), "Error: {}", er->message);
                if (!er->hint.empty()) std::println(stderr(), "Hint: {}", er->hint);
            }
            else if (auto* l = std::get_if<LogEvent>(&e)) {
                if (l->level == LogLevel::error)
                    std::println(stderr(), "{}", l->message);
                else if (l->level == LogLevel::warn)
                    std::println(stderr(), "{}", l->message);
                else
                    std::println("{}", l->message);
            }
        });
    }

    // Build filtered argv without global flags for positional-arg handlers
    // (subos, self, script parse argv[2]/argv[3] positionally)
    // What follows `--` is another command's (`subos exec box -- grep -v`),
    // passed on as it is.
    std::vector<char*> fargv;
    fargv.push_back(argv[0]);
    for (int i = 1; i < ownEnd; ++i) {
        std::string_view a { argv[i] };
        if (a == "--verbose" || a == "-v" || a == "--quiet" || a == "-q"
            || a == "--agent" || a.starts_with("--ui-mode")) continue;
        // `--ui-mode tui` (space form): drop the value too.
        if (i > 1 && std::string_view{argv[i - 1]} == "--ui-mode") continue;
        fargv.push_back(argv[i]);
    }
    // Where the words of another program start in fargv (see ownEnd).
    const int fEnd = static_cast<int>(fargv.size());
    for (int i = ownEnd; i < argc; ++i) fargv.push_back(argv[i]);
    int fargc = static_cast<int>(fargv.size());

    // Find the first non-flag argument as the command name
    std::string cmd;
    for (int i = 1; i < fargc; ++i) {
        std::string_view a { fargv[i] };
        if (!a.starts_with("-")) { cmd = std::string(a); break; }
    }

    // Help changes nothing and needs no home: answered before the journal
    // and the home's health check (design 2026-11-27 §22.3 item 3), from the
    // declared tree, in this frontend's style.
    if (fargc >= 2) {
        // Handle -h/--help/--version before cmdline library to avoid
        // std::format width-specifier crash in GCC 15 C++23 modules.
        //
        // No `cmd == "-h"` / `cmd == "--help"` / `cmd == "--version"` branch
        // here: the loop above only ever assigns `cmd` from an argument that
        // does NOT start with `-` (see its own comment), so `cmd` can never
        // hold any of the three -- those three comparisons were dead code,
        // unreachable on every input. Only `cmd.empty()` (only flags, no
        // command at all) is a real case, and its own scan over `fargv`
        // below is what actually answers -h/--help/--version.
        if (cmd.empty()) {
            const bool all = std::ranges::any_of(fargv | std::views::drop(1) | std::views::take(fEnd - 1),
                                                 [](const char* a) { return std::string_view(a) == "--all"; });
            for (int i = 1; i < fargc; ++i) {
                std::string_view a { fargv[i] };
                if (a == "-h" || a == "--help") { print_root_help_(all); return 0; }
                if (a == "--version") { std::println("xlings {}", Info::VERSION); return 0; }
            }
            print_root_help_(all);
            return 0;
        }

        // Intercept subcommand help: xlings <cmd> -h/--help
        // Only xlings's own words: `script x.lua --help` is the script's.
        bool wantsHelp = false;
        for (int i = 2; i < fEnd; ++i) {
            std::string_view a { fargv[i] };
            if (a == "-h" || a == "--help") { wantsHelp = true; break; }
        }
        if (wantsHelp) {
            using A = ui::HelpArg;
            using O = ui::HelpOpt;

            std::vector<std::string_view> commandPath;
            commandPath.push_back(cmd);
            if (fEnd > 2) {
                const std::string_view nested{fargv[2]};
                if (!nested.starts_with('-')) {
                    auto candidate = commandPath;
                    candidate.push_back(nested);
                    if (spec::find(candidate)) commandPath = std::move(candidate);
                }
            }
            if (const auto* command = spec::find(commandPath)) {
                std::vector<A> arguments;
                std::vector<O> options;
                std::vector<O> children;
                for (const auto& argument : command->arguments) {
                    arguments.push_back({argument.name,
                                         std::string(i18n::tr(argument.description)),
                                         argument.required});
                }
                // Descriptions go through `tr` with the ENGLISH TEXT as the
                // key.
                //
                // `spec.cpp` is not touched: `tr` returns the key when no
                // catalogue has it, so English is the source text and its own
                // fallback. A language file states only the lines it has
                // translated, which is the same per-key overlay rule the
                // themes and the rest of i18n follow -- and it means a
                // description added to the spec is never missing, only
                // untranslated.
                //
                // The SYNTAX is never translated: `-g, --global` and
                // `<packages>` are what the user types.
                for (const auto& option : command->options) {
                    options.push_back({option.syntax,
                                       std::string(i18n::tr(option.description))});
                }
                for (const auto& child : command->children) {
                    children.push_back({child.name,
                                        std::string(i18n::tr(child.description))});
                }
                // The FULL path, not the leaf name.
                //
                // `command->name` for the nested `use` is just "use", so
                // `xlings subos use -h` printed a title of `xlings use` and a
                // usage line of `xlings use [OPTIONS] [name]` -- which is a
                // real and completely different command (switch tool version).
                // Anyone copying that line ran the wrong one.
                std::string fullName;
                for (const auto& part : commandPath) {
                    if (!fullName.empty()) fullName += ' ';
                    fullName += part;
                }
                ui::print_subcommand_help(
                    fullName, i18n::tr(command->description),
                    arguments, options, children);
                return 0;
            }

        }

    }

    // The operation journal (design §13): one file per operation, which
    // every process it runs appends to under the trace id it inherits.
    // A read-only command (a dry run among them) starts none of its own, and
    // joins the one it is a step of. `self uninstall` keeps none: it removes
    // the home the journal is in (and a cancelled one leaves it untouched).
    const char* inherited = std::getenv("XLINGS_TRACE_ID");
    std::vector<std::string_view> commandWords;
    for (int i = 1; i < fargc; ++i)
        if (!commandWords.empty() || !std::string_view(fargv[i]).starts_with("-")) commandWords.emplace_back(fargv[i]);
    const bool joining = inherited && *inherited;
    const bool self_ = cmd == "self" && commandWords.size() > 1;
    if (!cmd.empty() && !(self_ && (commandWords[1] == "log" || commandWords[1] == "uninstall"))
        && (joining || !changes_nothing_(commandWords))) {
        const auto trace = luban::journal::ops::trace_from_environment();
        std::vector<std::string> words;
        bool agentFlag = false;
        for (int i = 1; i < fargc; ++i) {
            words.emplace_back(fargv[i]);
            agentFlag = agentFlag || std::string_view(fargv[i]) == "--agent";
        }
        const char* agentEnv = std::getenv("XLINGS_AGENT_MODE");
        const bool agent = agentFlag || (agentEnv && std::string_view(agentEnv) == "1");
        // Who this is (openas, part 4 §7.3): the actor whoever started this
        // process acts as, inherited through XLINGS_ACTOR -- never declared by
        // this process for itself -- else what this process can tell.
        std::string principal = agent ? "agent" : cmd == "interface" ? "program"
                              : luban::platform::stdin_is_terminal() ? "person" : "program";
        std::string principalSource = "observed";
        if (const char* a = std::getenv("XLINGS_ACTOR"); a && *a && std::string_view(a).size() <= 256
            && std::ranges::all_of(std::string_view(a), [](char c) {
                   return std::isalnum(static_cast<unsigned char>(c)) || std::string_view(":;=,-_.@").find(c) != std::string_view::npos;
               })) {
            principal = a;
            principalSource = "inherited";
        }
        luban::journal::ops::begin(Config::paths().homeDir, trace,
                            nlohmann::json{{"client", "xlings"}, {"version", std::string(Info::VERSION)},
                                           {"argv", luban::journal::ops::redact_argv(words)},
                                           {"platform", std::string(luban::platform::os_name())},
                                           {"layout", home::format::kLayout},
                                           {"actor", agent ? "agent" : cmd == "interface" ? "program" : "cli"},
                                           {"principal", principal}, {"principal_source", principalSource},
                                           {"env", journal_env_names_()}},
                            !(inherited && trace == inherited));
        luban::platform::set_env_variable("XLINGS_TRACE_ID", trace);
        luban::platform::set_env_variable("XLINGS_ACTOR", principal);
        if (const auto proc = luban::journal::ops::proc(); !proc.empty()) luban::platform::set_env_variable("XLINGS_OPS_PARENT", proc);
    }

    // Told once per version, not once per command -- see
    // show_upgrade_notice_once_. `self`/`interface` are excluded: `self
    // doctor`/`self update` report the same fact as part of their own job,
    // and `interface` is a machine's NDJSON stream, not a person's terminal.
    // No `--version`/`-h` check needed here: the loop above only assigns
    // `cmd` from an argument that does NOT start with `-`, so `cmd` can
    // never hold either of those (and `cmd.empty()` already covers a bare
    // `xlings` with no command at all).
    // A slip in the home config is one failure domain: every command runs, and says one line of it -- the
    // command that changed the home, that it was mended; any other, when it ends, that it was read past.
    // Never silently, which is how a corrupt file used to look like an empty home. `self doctor` reports it
    // as its own finding.
    struct AtEnd {
        bool due { false };
        bool state { false };   // likewise the records and the selections, where the command read them
        ~AtEnd() {
            try {
                if (const auto line = due ? home_health::notice(Config::paths().homeDir) : std::nullopt) log::warn("{}", *line);
                if (state) for (const auto& line : unreadable_notices(Config::paths().homeDir)) log::warn("{}", line);
            } catch (...) {   // a line of advice never decides how a command ends
            }
        }
    } home_config;
    if (!(cmd == "self" && fargc > 2 && std::string_view(fargv[2]) == "doctor") && cmd != "interface") {
        home_config.due = !home_health::healthy(Config::paths().homeDir);
        home_config.state = true;
        // The home's xlings.toml likewise (XT-3, XT-24): its settings are not applied, and why.
        if (auto broken = Config::home_declaration_error())
            log::warn("{}; the home's settings come from its .xlings.json until that line is fixed", broken->why);
    }

    // Special: subos, self, script need raw argc/argv
    if (fargc >= 2) {
        // Where a change goes (design 2026-10-21 §3.0): this xlings's
        // situation -- host, sandbox, machine, a system booted as itself; the
        // owner, the system's administrator, a user's view; which store -- and
        // what the command touches decide it in one table
        // (luban.subos.situation). Help changes nothing: it was answered above.
        {
            std::vector<std::string> words;
            for (int i = 1; i < fargc; ++i) words.emplace_back(fargv[i]);
            if (const int rc = route_(words, argc, argv); rc >= 0) return rc;
            // A SubOS of the project named by --subos is the project's own (D123): selected before anything reads the project.
            for (std::size_t i = 0; i < words.size(); ++i) {
                if (words[i] == "--subos" && i + 1 < words.size()) (void)Config::select_project_variant(words[i + 1]);
                else if (words[i].starts_with("--subos=")) (void)Config::select_project_variant(std::string_view(words[i]).substr(8));
            }
            std::vector<std::string> bare;
            for (const auto& w : words)
                if (!w.starts_with("-") || !bare.empty()) bare.push_back(w);
            if (const int rc = project_refusal_(bare); rc >= 0) return rc;
            if (const int rc = environment_refusal_(bare); rc >= 0) return rc;
        }

        // index — positional dispatch like subos/self, so it validates the
        // same way and never reaches the cmdline builder's package semantics.
        if (cmd == "index") {
            const std::array<std::string_view, 1> path{cmd};
            if (const auto* command = spec::find(path)) {
                std::vector<std::string_view> manualArgs;
                for (int i = 2; i < fargc; ++i) manualArgs.emplace_back(fargv[i]);
                if (auto validated = spec::validate_manual_argv(*command, manualArgs);
                    !validated)
                    return usage_error_(validated.error());
            }
            std::string sub = fargc > 2 ? fargv[2] : "list";
            if (sub == "ls") sub = "list";
            if (sub == "list") {
                std::string filter;
                bool asJson = false;
                for (int i = 3; i < fargc; ++i) {
                    std::string_view a{fargv[i]};
                    if (a == "--json") asJson = true;
                    else if (!a.starts_with('-')) filter = std::string(a);
                }
                return xim::cmd_index_list(filter, asJson, stream);
            }
            if (sub == "use") {
                return xim::cmd_index_use(fargc > 3 ? fargv[3] : "",
                                          fargc > 4 ? fargv[4] : "", stream);
            }
            if (sub == "check") {
                std::string target;
                bool asJson = false;
                for (int i = 3; i < fargc; ++i) {
                    std::string_view a{fargv[i]};
                    if (a == "--json") asJson = true;
                    else if (!a.starts_with('-')) target = std::string(a);
                }
                return xim::cmd_index_check(target, asJson, stream);
            }
            log::error("unknown subcommand for `xlings index`: {}", sub);
            return 2;
        }

        const bool plumbing = cmd == "subos" && fargc >= 3 && std::string_view(fargv[2]).starts_with("__");
        if ((cmd == "subos" && !plumbing) || cmd == "self" || cmd == "profile") {
            const std::array<std::string_view, 1> path{cmd};
            if (const auto* command = spec::find(path)) {
                std::vector<std::string_view> manualArgs;
                for (int i = 2; i < fargc; ++i) manualArgs.emplace_back(fargv[i]);
                if (auto validated = spec::validate_manual_argv(
                        *command, manualArgs); !validated)
                    return usage_error_(validated.error());
            }
        }

        // A read command of these subtrees with --json (D10): its records instead of its rendering.
        if ((cmd == "subos" && !plumbing) || cmd == "self" || cmd == "profile") {
            std::string sub = fargc > 2 && fargv[2][0] != '-' ? std::string(fargv[2]) : std::string(cmd == "profile" ? "list" : "");
            if (sub == "ls") sub = "list";
            const auto kinds = spec::records_of(std::string(cmd) + " " + sub);
            const auto flag = std::find_if(fargv.begin() + 2, fargv.begin() + fargc,
                                           [](const char* a) { return std::string_view(a) == "--json"; });
            if (!kinds.empty() && flag != fargv.begin() + fargc) {
                fargv.erase(flag);
                --fargc;
                return print_records_(stream, renderer, kinds, [&] {
                    if (cmd == "subos") return subos::run(fargc, fargv.data(), stream);
                    if (cmd == "self") return xself::run(fargc, fargv.data(), stream);
                    return run_profile_(fargc, fargv.data(), stream);
                });
            }
        }

        // The agent contract (design §13.3): nothing waits for input. An
        // interactive shell is the one subos entry that does by design, so an
        // agent is pointed at the form that does not -- decided here, at the
        // interaction surface, never inside the core.
        if (cmd == "subos" && agent_mode && fargc >= 4
            && std::string_view(fargv[2]) == "use") {
            bool non_interactive = false;
            for (int i = 3; i < fargc; ++i) {
                std::string_view a{fargv[i]};
                if (a == "--cmd" || a.starts_with("--cmd=") || a == "--shell"
                    || a.starts_with("--shell=") || a == "--global")
                    non_interactive = true;
            }
            if (!non_interactive) {
                std::string name;
                for (int i = 3; i < fargc && name.empty(); ++i)
                    if (fargv[i][0] != '-') name = fargv[i];
                if (name.empty()) name = "default";
                diag::emit({
                    .code    = "subos.interactive_in_agent_mode",
                    .summary = "`subos use` without --cmd opens an interactive shell, "
                               "and in agent mode nothing waits for input",
                    .actions = { { "run a command in it", std::format("xlings subos exec {} -- xlings list", name) },
                                 { "keep a session", std::format("xlings subos start {}", name) } },
                });
                return 2;
            }
        }
        if (cmd == "subos") return subos::run(fargc, fargv.data(), stream);
        // `self doctor --isolation`: what this host can isolate with, and the
        // one root repair (design §20). Answered by the SubOS adapter.
        if (cmd == "self" && fargc >= 3 && std::string_view(fargv[2]) == "doctor") {
            bool isolation = false, fix = false, yes = false, json = false;
            for (int i = 3; i < fargc; ++i) {
                std::string_view a{fargv[i]};
                if (a == "--isolation") isolation = true;
                else if (a == "--fix") fix = true;
                else if (a == "--json") json = true;
            }
            for (int i = 1; i < argc; ++i) {
                std::string_view a{argv[i]};
                if (a == "-y" || a == "--yes") yes = true;
            }
            if (isolation) return subos::sandbox::doctor_isolation(fix, yes, json, stream);
        }
        if (cmd == "self" && fargc == 4 && std::string_view(fargv[2]) == "update"
            && std::string_view(fargv[3]) == "--check")
            return self_update_check_(stream);
        if (cmd == "self") return xself::run(fargc, fargv.data(), stream);
        if (cmd == "profile") return run_profile_(fargc, fargv.data(), stream);
        if (cmd == "script") {
            if (fargc < 3) {
                ui::print_usage("xlings script <script-file> [args...]");
                return 1;
            }
            namespace fs = std::filesystem;
            fs::path scriptFile = fargv[2];
            std::vector<std::string> args;
            for (int i = 3; i < fargc; ++i) args.emplace_back(fargv[i]);
            auto ctx = xim::make_execution_context({
                .xpkg_dir = Config::paths().dataDir / "xpkgs",
                .args = std::move(args),
            });
            auto execResult = xim::lua_boundary::create_executor(scriptFile, ctx);
            if (!execResult) {
                log::error("failed to load script: {}", execResult.error());
                return 1;
            }
            auto result = execResult->run_script(ctx);
            if (!result.success) {
                log::error("script error: {}", result.error);
                return 1;
            }
            return 0;
        }
    }

    // The actions of the commands the parser runs, by their path in the one
    // declared tree (libxlings/src/cli/spec.cpp, design 2026-11-27 §22.3 item 2): the
    // options and arguments they read are the declaration's, so the parse,
    // the help, the completion and the agent's sheet cannot disagree with them.
    std::map<std::string_view, std::function<int(const cmdline::ParsedArgs&)>> actions;
    // install
    actions["install"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::vector<std::string> targets;
        for (std::size_t i = 0; i < args.positional_count(); ++i) {
            auto t = args.positional(i);
            if (!t.empty()) targets.emplace_back(t);
        }
        bool xlingsOfHome = false;
        if (const int rc = xlings_acts_on_home_(targets, "install", &xlingsOfHome); rc >= 0) return rc;
        // Friendly hint: `install` treats every positional as an
        // independent target (multi-package semantic). If the user
        // wrote two args where the first looks like a bare package
        // name and the second looks version-like, they probably
        // meant the combined `name@version` form (single package),
        // which is the convention the rest of the CLI follows.
        if (targets.size() == 2
            && targets[0].find('@') == std::string::npos
            && !targets[1].empty()
            && (std::isdigit(static_cast<unsigned char>(targets[1][0]))
                || targets[1] == "latest"))
        {
            log::warn("install: each positional is a separate package; "
                      "did you mean `{}@{}` (single package) instead "
                      "of two packages '{}' and '{}'?",
                      targets[0], targets[1], targets[0], targets[1]);
        }

        const bool reconfig = args.is_flag_set("reconfig");
        // --from <dir>: absolute, so a forwarded install (a domain,
        // the system layer) reads the same directory.
        std::string from;
        if (auto dir = args.value("from")) from = std::filesystem::absolute(std::string(*dir)).lexically_normal().string();
        if (args.is_flag_set("system"))
            return install_into_system_layer_(targets, args.is_flag_set("yes"), reconfig, from);
        if (auto named = args.value("subos")) {
            const std::string name(*named);
            std::vector<std::string> forwarded{"install"};
            forwarded.insert(forwarded.end(), targets.begin(), targets.end());
            forwarded.insert(forwarded.end(), {"--subos", name});
            if (args.is_flag_set("yes")) forwarded.push_back("-y");
            if (reconfig) forwarded.push_back("--reconfig");
            if (args.is_flag_set("use")) forwarded.push_back("--use");
            if (!from.empty()) forwarded.insert(forwarded.end(), {"--from", from});
            if (auto platform = args.value("platform")) forwarded.insert(forwarded.end(), {"--platform", std::string(*platform)});
            if (auto rc = act_on_subos_(stream, name, forwarded)) return *rc;
        }
        if (!from.empty()) {
            if (auto used = xim::use_bundle(from); !used) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = used.error(),
                    .recoverable = true,
                    .hint = "a directory written by `xlings download <package>... --to <dir> --with-index`",
                });
                return 1;
            }
        }
        const bool locked = args.is_flag_set("locked");
        // xlings is never declared: it belongs to the home, not to a SubOS's content (D143).
        const bool noDeclare = args.is_flag_set("no-declare") || xlingsOfHome;
        if (locked && !targets.empty())
            return usage_error_({.message = "--locked installs what xlings.lock says, so it takes no package: "
                                            "`xlings install --locked`, or `xlings install <package>` to add one",
                                 .command = "xlings install"});
        if (targets.empty()) {
            const int rc = install_from_project_config_(stream, reconfig, locked, noDeclare);
            if (rc == 0) note_shell_elsewhere_({});
            return rc;
        }

        if (!take_platform_(args, targets, /*starts=*/true)) return 2;
        bool yes = args.is_flag_set("yes");
        bool global = args.is_flag_set("global");
        bool useAfter = args.is_flag_set("use");
        const std::string subos(args.value("subos").value_or(""));
        const int rc = install_declaring_(naming_(declaring_(global, subos, noDeclare, false)), targets, /*edit_declaration=*/true, false, nullptr,
                                  [&](std::span<const std::string> asked, std::vector<InstalledTarget>& out) { return run_install_(stream, asked, yes, global, useAfter, reconfig, out); },
                                  set_install_words_, xim::index_here, [&](const nlohmann::json& r) { emit_declaration_(stream, r); },
                                  verbose_());
        if (rc == 0 && !global && !xlingsOfHome && (subos.empty() || Config::names_project_subos(subos))) note_shell_elsewhere_(targets);
        return rc;
    };
    // download -- what an install needs, into a directory a machine
    // without a network installs from (install --from)
    actions["download"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::vector<std::string> targets;
        for (std::size_t i = 0; i < args.positional_count(); ++i) {
            auto t = args.positional(i);
            if (!t.empty()) targets.emplace_back(t);
        }
        if (!take_platform_(args, targets, /*starts=*/false)) return 2;
        return xim::cmd_download(targets, std::string(args.value("to").value_or("")),
                                 args.is_flag_set("with-index"),
                                 args.value("host").value_or(""), stream);
    };
    // remove
    // `-g` mirrors install's. Without it, a package installed with
    // `install -g` from inside a project could not be removed from inside
    // that project at all: remove resolved the project subos, found the
    // package registered in the home's, and there was no way to say
    // otherwise. Scope has to be expressible on both halves of a
    // reversible pair, or the pair is not reversible.
    actions["remove"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        if (args.is_flag_set("global")) {
            Config::set_force_global_scope(true);
        }
        if (args.positional_count() >= 1) {
            if (const std::vector<std::string> named{std::string(args.positional(0))};
                xlings_acts_on_home_(named, "remove") >= 0)
                return 2;
        }
        // `remove <package> [version]` takes one package. A second word that
        // is an installed package and not a version of the first is a second
        // package (#754): read as a version, it removed "ripgrep@gh" and
        // answered that it was not found. Said as a usage error, with the two
        // ways to say what was meant.
        if (args.positional_count() == 2) {
            const auto first = std::string(args.positional(0));
            const auto bare_ = [](std::string word) {
                word = word.substr(0, word.find('@'));
                const auto colon = word.find(':');
                return colon == std::string::npos ? word : word.substr(colon + 1);
            };
            const auto second = bare_(std::string(args.positional(1)));
            const auto& db = Config::versions();
            if (first.find('@') == std::string::npos && db.contains(second)
                && !xvm::has_version(db, bare_(first), second)) {
                return usage_error_({
                    .message = std::format(
                        "'{0}' is an installed package, not a version of {1}; remove takes one package: "
                        "`xlings remove {1}` and `xlings remove {0}`, or one version: `xlings remove {1}@<version>`",
                        second, first),
                    .command = "xlings remove"});
            }
        }
        std::string target;
        if (!parse_target_spec_(args, target)) return 1;
        if (!take_platform_(args, {&target, 1}, /*starts=*/false)) return 2;
        bool yes = args.is_flag_set("yes");
        if (auto bound = args.value("older-than")) {
            return xim::cmd_remove_unused(target, std::string(*bound), yes,
                                          args.is_flag_set("dry-run"), stream);
        }
        if (args.is_flag_set("unused")) {
            return xim::cmd_remove_unused(target, {}, yes, args.is_flag_set("dry-run"), stream);
        }
        if (args.is_flag_set("dry-run")) {
            log::error("--dry-run goes with --older-than or --unused");
            return 1;
        }
        // Separate from `yes`, deliberately. `-y` says "do not ask me",
        // which is a statement about prompting; breaking a dependency
        // link is a different decision and a scripted `remove -y`
        // should still be stopped by it.
        bool force = args.is_flag_set("force");
        bool all = args.is_flag_set("all");
        // --subos names one subos directly; --all-subos means every
        // subos that references the target ("*"); neither means "act
        // on the current subos" (nullopt), the pre-existing default.
        // --subos wins if both are somehow given.
        std::optional<std::string> subosScope;
        if (auto named = args.value("subos")) {
            subosScope = *named;
            std::vector<std::string> forwarded{"remove", target, "--subos", std::string(*named)};
            if (yes) forwarded.push_back("-y");
            if (force) forwarded.push_back("--force");
            if (all) forwarded.push_back("--all");
            if (!Config::names_project_subos(*named) && !named_subos_there_(stream, std::string(*named), forwarded)) return 1;
            if (auto rc = run_in_domain_(std::string(*named), forwarded)) return *rc;
        } else if (args.is_flag_set("all-subos")) {
            subosScope = "*";
        }
        // A whole package taken out of the scope is taken out of its declaration (design 2026-12-15 D118); after
        // one version, or a removal that is not of this scope alone, it depends on what is left (2026-12-23 D219).
        const std::string subosName(args.value("subos").value_or(""));
        // The package removed is the one taken out of the declaration: the name is read once, for both (design
        // 2026-12-27 §9.2, D245, D246). In every SubOS (`--all-subos`) each is asked for its own.
        if (!args.is_flag_set("all-subos")) {
            const auto meant = xim::removal_target(target, subosName);
            if (!meant) return xim::several_here(target, meant.error(), "remove");
            target = *meant;
        }
        const bool whole = target.find('@') == std::string::npos && !args.is_flag_set("all-subos");
        const auto admitted = [subosName](const std::string& package, const std::string& constraint) {
            return xim::installed_within(package, constraint, subosName);
        };
        return remove_declaring_(naming_(declaring_(args.is_flag_set("global"), subosName, args.is_flag_set("no-declare"), false)), target, whole, admitted,
                                 [&] -> std::optional<int> {
                                     const int rc = xim::cmd_remove(target, yes, stream, force, all, subosScope);
                                     return stream.declined() ? std::nullopt : std::optional(rc);
                                 },
                                 [&](const nlohmann::json& r) { emit_declaration_(stream, r); }, verbose_());
    };
    // update
    actions["update"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::string target;
        if (args.positional_count() > 0) {
            if (!parse_target_spec_(args, target)) return 1;
            if (!take_platform_(args, {&target, 1}, /*starts=*/true)) return 2;
            const auto meant = xim::installed_target(target, std::string(args.value("subos").value_or("")));
            if (!meant) return xim::several_here(target, meant.error(), "update");
            target = *meant;
        }
        bool yes = args.is_flag_set("yes");
        // A declared package moves with its declaration, and the lock follows (design 2026-12-15 D117); one the
        // declaration does not name is updated as before.
        if (!target.empty() && target.find('@') == std::string::npos) {
            const auto d = naming_(declaring_(args.is_flag_set("global"), std::string(args.value("subos").value_or("")), false, false));
            if (const auto constraint = d.active ? declared_constraint_(d, target) : std::nullopt) {
                // The index is asked first, as a bare `update` asks it, and its answer is said once.
                if (const int synced = xim::cmd_update(target, yes, stream, /*indexOnly=*/true); synced != 0) return synced;
                const auto choice = xim::update_choice(target, *constraint, stream);
                if (!choice) return 1;
                const Updating what{.package = choice->package, .name = choice->name, .constraint = *constraint, .active = choice->active,
                                    .within = choice->within, .newest = choice->newest, .pinned = choice->pinned, .newer = choice->newer(),
                                    .revision = choice->repackaged.transform([](const auto& r) { return std::pair{ r.installed, r.available }; }),
                                    .beside = choice->beside};
                return update_declaring_(d, target, what, [&](const std::string& to, bool edit) {
                    const std::vector<std::string> moved{to};
                    return install_declaring_(d, moved, edit, false, nullptr,
                                              [&](std::span<const std::string> asked, std::vector<InstalledTarget>& out) { return run_install_(stream, asked, yes, false, choice->serves, false, out); },
                                              set_install_words_, xim::index_here, [&](const nlohmann::json& r) { emit_declaration_(stream, r); },
                                              verbose_(), target);
                });
            }
        }
        return xim::cmd_update(target, yes, stream);
    };
    // search
    actions["search"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        const auto category = args.value("category").value_or("");
        if (args.positional(0).empty() && category.empty()) {
            log::error("xlings search <keyword>, or --category <name>");
            return 2;
        }
        return xim::cmd_search(std::string(args.positional(0)), stream, std::string(category));
    };
    // list
    actions["list"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::string filter;
        if (args.positional_count() > 0)
            filter = std::string(args.positional(0));
        const bool show_all = args.is_flag_set("all");
        if (auto named = args.value("subos")) {
            if (show_all) {
                log::error("list takes --subos <name> or --all, not both");
                return 2;
            }
            std::vector<std::string> same{"list"};
            if (!filter.empty()) same.push_back(filter);
            same.insert(same.end(), {"--subos", std::string(*named)});
            if (args.is_flag_set("json")) same.push_back("--json");
            if (auto rc = act_on_subos_(stream, std::string(*named), same)) return *rc;
        }
        return xim::cmd_list(filter, stream, show_all, args.is_flag_set("json"));
    };
    // info
    actions["info"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        std::string target;
        if (!parse_target_spec_(args, target)) return 1;
        if (!take_platform_(args, {&target, 1}, /*starts=*/false)) return 2;
        return xim::cmd_info(target, stream, args.is_flag_set("all-versions"), {}, args.is_flag_set("all"));
    };
    // why — the resolution record, read back
    actions["why"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        return xim::cmd_why(args.value("package").value_or(""),
                            args.value("dep").value_or(""), stream);
    };
    // use — accepts both `<name> <ver>` (legacy form) and `<name>@<ver>`
    // (one-shot form, matching install/remove). Bare `<name>` LISTS —
    // always, at any candidate count — and switches only when a version
    // is named, or when the user picks one from the inline selector that
    // `xlings config --interactive true` turns on. It used to switch
    // silently when the count happened to be 1, which made one command
    // mean two things depending on state the user could not see; see
    // xvm::cmd_use_by_name. `--all` widens the candidate set to the
    // global view (every version every subos has ever installed).
    actions["use"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        if (args.is_flag_set("global")) Config::set_force_global_scope(true);
        auto n = args.positional_count();
        if (n == 0) {
            log::error("missing target argument");
            return 1;
        }
        if (const std::vector<std::string> named{std::string(args.positional(0))};
            xlings_acts_on_home_(named, "use") >= 0)
            return 2;
        if (n > 2) {
            log::error("too many positional arguments (expected 1 or 2, got {})", n);
            log::error("  hint: use `<name>@<version>` or `<name> <version>`");
            return 1;
        }
        bool show_all = args.is_flag_set("all");
        bool strict = args.is_flag_set("strict");
        bool force = args.is_flag_set("force");
        auto first = std::string(args.positional(0));
        if (args.value("platform")) {
            // The version stays what it is where none is named, and the platform it is taken from changes.
            if (n == 2) first += "@" + std::string(args.positional(1));
            if (!take_platform_(args, {&first, 1}, /*starts=*/true)) return 2;
            const auto at = first.find('@');
            const auto name = first.substr(0, at);
            const int rc = xvm::cmd_use_in_scope(name, first.substr(at + 1), stream, strict, force);
            if (rc == 0) xim::reconcile_host_facts({}, name, stream);
            return rc;
        }
        // Activation is a use site of the package's configuration:
        // one derived from host facts that changed is made again
        // (xpkg host_facts).
        const auto activated = [&stream](const std::string& name, int rc) {
            if (rc == 0) xim::reconcile_host_facts({}, name, stream);
            return rc;
        };
        if (n == 1) {
            auto at = first.find('@');
            if (at == std::string::npos)
                return activated(first, xvm::cmd_use_by_name(first, stream, show_all,
                                                             strict, force));
            return activated(first.substr(0, at),
                             xvm::cmd_use_in_scope(first.substr(0, at),
                                                   first.substr(at + 1), stream, strict, force));
        }
        // n == 2: must be `<name> <version>`
        if (first.find('@') != std::string::npos) {
            auto bare = first.substr(0, first.find('@'));
            log::error("ambiguous target: '{}' already includes "
                       "@<version>, but a separate version '{}' was "
                       "also given", first,
                       std::string(args.positional(1)));
            log::error("  hint: pick one of `{}` or `{} {}`",
                       first, bare, std::string(args.positional(1)));
            return 1;
        }
        return activated(first, xvm::cmd_use_in_scope(first, std::string(args.positional(1)),
                                                      stream, strict, force));
    };
    // config
    actions["config"] = [&stream](const cmdline::ParsedArgs& args) -> int {
        apply_global_opts_(args);
        return cmd_config_(args, stream);
    };
    // interface — programmatic JSON API (NDJSON over stdio).
    // See docs/plans/2026-04-25-interface-api-v1.md for full protocol spec.
    actions["interface"] = [&stream, tui_listener, &registry](const cmdline::ParsedArgs& args) -> int {
        return interface::run(args, stream, tui_listener, registry);
    };

    auto app = make_app_([&actions, &stream, renderer](cmdline::App& command, std::string_view path) {
        const auto found = actions.find(path);
        if (found == actions.end()) return;
        // A read command's --json (D10): its records instead of its rendering.
        if (auto kinds = spec::records_of(path); !kinds.empty()) {
            (void)command.action([&stream, renderer, kinds = std::move(kinds), run = found->second](const cmdline::ParsedArgs& args) {
                if (!args.is_flag_set("json")) return run(args);
                return print_records_(stream, renderer, kinds, [&] { return run(args); });
            });
            return;
        }
        (void)command.action(found->second);
    });
    // argv, with a sentinel where an optional value was omitted.
    auto rewritten = inject_omitted_values_(argc, argv);
    std::vector<char*> rw;
    rw.reserve(rewritten.size());
    for (auto& a : rewritten) rw.push_back(a.data());
    return app.run(static_cast<int>(rw.size()), rw.data());
}

// Top-level catch: any uncaught std::exception (most commonly
// std::filesystem::filesystem_error from a missing error_code overload, but
// also out-of-memory, invalid_argument from JSON parsing, etc.) would
// otherwise propagate out of main() and trigger std::terminate(). On Windows,
// terminate() does not flush stdio buffers, so any log::error already queued
// is lost — CI sees a silent non-zero exit. Convert to a logged error + a
// non-zero return so the user always sees what went wrong.
//
// It wraps the WHOLE dispatch, and that is the point of the split.
//
// This used to be a `try` opened two thirds of the way down `run()`, after
// the command had already been read -- and `subos`, `self` and `profile` are
// dispatched BEFORE that point, from the hand-rolled branch that reads argv
// directly. Three entire subtrees were therefore outside the handler whose
// comment claimed to cover everything, and the gap was not theoretical:
// `self doctor --fix` on a read-only home threw from the home-config writer,
// found no handler, and aborted with SIGABRT after printing a full report
// (issue #583). A handler that lives in the caller cannot be outrun by a
// dispatch decision made in the callee.
void after_command(int argc, char* argv[]) {
    // The words of the command, without the global options before it.
    std::vector<std::string_view> words;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a{argv[i]};
        if (words.empty() && a.starts_with("-")) {
            if (a == "--ui-mode" || a == "--mirror" || a == "--lang") ++i;
            continue;
        }
        words.push_back(a);
    }
    if (words.empty() || changes_nothing_(words)) return;
    const auto cmd = words[0];
    if (cmd == "self" || cmd == "interface" || (cmd == "config" && words.size() == 1)) return;
    // A session's exit code is the program's that ran in it, not a sign the
    // home changed.
    if (cmd == "subos" && words.size() > 1
        && (words[1] == "use" || words[1] == "exec" || words[1] == "start" || words[1] == "stop"))
        return;
    if ((cmd == "install" || cmd == "use" || cmd == "remove")
        && std::ranges::none_of(words, [](std::string_view w) { return w == "-g" || w == "--global"; })) {
        try {
            bring_project_forward_();
        } catch (...) {
        }
    }
    try {
        show_upgrade_notice_once_();
    } catch (...) {
    }
    // A newer xlings (#425, design 2026-11-27 §9.2): a person's terminal
    // only -- an agent or a program reads it as `update`'s event.
    bool agent = false;
    if (const char* v = std::getenv("XLINGS_AGENT_MODE"); v && std::string_view(v) == "1") agent = true;
    for (int i = 1; i < argc; ++i) if (std::string_view(argv[i]) == "--agent") agent = true;
    try {
        show_update_notice_once_(agent, cmd == "update");
    } catch (...) {
    }
}

int run_guarded_(int argc, char* argv[]);

void bootstrap_carried_home(const std::filesystem::path& staging, const std::string& version) {
    xself::bootstrap_carried_home(staging, version);
}

void refresh_shim_record_if_stale(const std::string& program_name, const std::filesystem::path& invoked) {
    xself::refresh_shim_record_if_stale(program_name, invoked);
}

int run(int argc, char* argv[]) {
    xself::this_program_is_xlings();
    const int rc = run_guarded_(argc, argv);
    luban::journal::ops::end(rc);
    return rc;
}

int run_guarded_(int argc, char* argv[]) {
    try {
        return dispatch_(argc, argv);
    } catch (const std::filesystem::filesystem_error& e) {
        log::error("filesystem error: {}", e.what());
        if (!e.path1().empty()) log::error("  path: {}", e.path1().string());
        // "Report this" is wrong advice for a permission error, and this
        // handler now sees them: widening its reach to `subos`/`self`/
        // `profile` brought in the read-only home, where the right next step
        // is a writable location, not a bug report. Telling a user their
        // read-only mount is our defect wastes their time and ours.
        // A path past what the system accepts is said as that, not as a
        // defect (design mcpp 2026-10-16 §14 X6): on Windows without
        // LongPathsEnabled every path is limited to 259 characters.
        const auto longest = std::max(e.path1().native().size(), e.path2().native().size());
        if (e.code() == std::errc::filename_too_long || (luban::platform::on_windows() && longest >= 260)) {
            log::error("  the path is too long ({} characters) for this system", longest);
            log::error("  hint: {}", luban::platform::on_windows()
                ? "enable long paths (HKLM\\SYSTEM\\CurrentControlSet\\Control\\FileSystem LongPathsEnabled = 1), "
                  "or use a shorter XLINGS_HOME"
                : "use a shorter XLINGS_HOME");
        } else if (e.code() == std::errc::permission_denied
            || e.code() == std::errc::read_only_file_system) {
            log::error("  hint: this path is not writable — check the "
                       "permissions on it, or point XLINGS_HOME at a "
                       "location this user can write");
        } else {
            log::error("  hint: this is likely a bug; please report at "
                       "https://github.com/openxlings/xlings/issues");
        }
        return 1;
    } catch (const std::exception& e) {
        log::error("internal error: {}", e.what());
        log::error("  hint: this is likely a bug; please report at "
                   "https://github.com/openxlings/xlings/issues");
        return 1;
    } catch (...) {
        log::error("internal error: unknown exception");
        return 1;
    }
}

}
