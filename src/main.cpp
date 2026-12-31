import std;

import xlings.cli;
import xlings.ui.i18n;
import xlings.core.config;
import xlings.core.log;
import luban.platform;
import xlings.core.xvm.shim;
import xlings.core.home_identity;
import xlings.core.home;
import luban.subos.session;
import xlings.core.subos.sandbox;
import xlings.entry.exec;
import xlings.entry.resolve;
import xlings.core.clipboard;
import luban.subos.carrier;
import luban.subos.carrier.wsl2;
import luban.journal;
import xlings.core.xvm.lock;
import xlings.core.destructive_log;
import libxlings.network;
import xlings.trust_roots;
import libxlings.worker;
import mcpplibs.os;
import mcpplibs.cliui.screen;
import luban.subos.door;
// Cross-version compat shims (alias migrations, profile auto-upgrade).
// See compact/xself.cppm — each compat lives in its own version sub-namespace.
import xlings.compat.xself;
import xlings.compat.companions;


// This program is an xlings entry (xlings.entry.resolve): the releases after it know its stale shims by it.
const char* volatile kEntryMarker = xlings::entry::resolve::kMulticallMarker.data();

namespace {
// An image's host door is the native program its package carries for the system the image runs
// on: <package>/libexec/xlings/<system>-<arch>/xlings-door (convergence D79). The image is at
// <package>/lib/<arch>/xlings.oke. A native build answers in this process and names none.
void name_the_door() {
    namespace os = mcpplibs::os;
    namespace fs = std::filesystem;
    if constexpr (os::is_image) {
        auto image = os::env::image();
        if (!image) return;
        std::error_code ec;
        // The native entry this image runs under (design 2026-12-14 E8): a single-file entry runs
        // the carried image in its own process, where the running program is the entry (and the
        // door); a store image is started by the entry beside its payload (`<payload>/bin/xlings`),
        // or by an older okb package's `libexec/xlings/<os>-<arch>/xlings-door`.
        const auto exe = luban::platform::get_executable_path();
        const auto program = fs::weakly_canonical(*image, ec);
        const auto self = fs::weakly_canonical(exe, ec);
        if (!ec && program == self) {
            luban::subos::door::use_program(exe);
            return;
        }
        const auto package = image->parent_path().parent_path().parent_path();
        const auto sidecar = xlings::entry::resolve::door_of(
            package, std::format("{}-{}", os::name(os::host()), os::name(os::ARCH)));
        if (fs::exists(sidecar, ec)) {
            luban::subos::door::use_program(sidecar);
            return;
        }
        const auto sibling = package / "bin" / std::format("xlings{}", os::conventions().exe_suffix);
        if (fs::exists(sibling, ec)) {
            luban::subos::door::use_program(sibling);
            return;
        }
        if (fs::exists(*image, ec)) luban::subos::door::use_program(*image);
    }
}

// An image started under its own file's name (`okrun xlings-<version>.okb`) is xlings, whatever the file is
// called. Told by the suffix as well: a shim may be a link to the image, which is then named as the shim is.
bool started_as_its_own_file(const char* argv0) {
    if constexpr (mcpplibs::os::is_image) {
        const auto image = mcpplibs::os::env::image();
        if (!image || !argv0 || std::filesystem::path(argv0).filename() != image->filename()) return false;
        const auto suffix = image->extension();
        return suffix == ".okb" || suffix == ".oke";
    }
    return false;
}
}  // namespace

int main(int argc, char* argv[]) {
    (void)*kEntryMarker;   // read, so that the program keeps it
    // A host door has no door of its own. An image with no native entry beside it starts itself as the
    // door, and that program asked for a door again before it answered as one: in a SubOS sandbox, where every
    // start asks who runs it, each program started the next until no process could be made. What a door
    // cannot answer itself it says it cannot.
    const bool as_door = argc >= 2 && std::string_view(argv[1]) == "__door";
    if (!as_door) name_the_door();
    // The single-file entry's first run hands the carried snapshot to this image as a start
    // argument (design 2026-12-14 E9, N3): the image runs in the entry's process, where openkal
    // fixes the environment at start.
    std::optional<std::filesystem::path> carriedStaging;
    std::string carriedVersion;
    if (argc >= 3 && std::string_view(argv[1]) == "__entry-home") {
        xlings::Config::override_home(argv[2]);
        for (int i = 3; i < argc; ++i) argv[i - 2] = argv[i];
        argc -= 2;
        argv[argc] = nullptr;
    } else if (argc >= 5 && std::string_view(argv[1]) == "__carried-bootstrap") {
        carriedStaging = argv[2];
        carriedVersion = argv[3];
        xlings::Config::override_home(argv[4]);
        for (int i = 5; i < argc; ++i) argv[i - 4] = argv[i];
        argc -= 4;
        argv[argc] = nullptr;
    }
    // The native entry the image was started by (N2): the one program that is the host door and the
    // session host on the host system. It corrects the guess name_the_door made from the image path.
    if (argc >= 3 && std::string_view(argv[1]) == "__door-program") {
        if constexpr (mcpplibs::os::is_image) luban::subos::door::use_program(argv[2]);
        for (int i = 3; i < argc; ++i) argv[i - 2] = argv[i];
        argc -= 2;
        argv[argc] = nullptr;
    }
    // The native entry that supervises this image replaces its process with the program the image
    // asks for (an interactive shell; interactive process model): the request path is a start
    // parameter (N2).
    if (argc >= 3 && std::string_view(argv[1]) == "__exec-handoff") {
        xlings::entry::exec::set_handoff(argv[2]);
        for (int i = 3; i < argc; ++i) argv[i - 2] = argv[i];
        argc -= 2;
        argv[argc] = nullptr;
    }
    // net=nat's namespace holder: first, while this program has one thread (session.cppm).
    if (argc >= 2 && std::string_view(argv[1]) == "__netns") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return luban::subos::session::network_holder(args);
    }
    // xlings' words, before anything can ask for one (design 2026-10-19 §7).
    xlings::ui::register_catalogues();
    // `xlings __carrier-env K=V ... -- <args>`: a carrier's launcher carries
    // no variables and its guest has no env(1) (design part 3 §5.1). Set
    // them and go on as `xlings <args>`.
    std::vector<char*> carried;
    if (argc >= 2 && std::string_view(argv[1]) == "__carrier-env") {
        int i = 2;
        for (; i < argc && std::string_view(argv[i]) != "--"; ++i) {
            const std::string_view kv(argv[i]);
            const auto eq = kv.find('=');
            if (eq == std::string_view::npos || eq == 0) {
                std::println(std::cerr, "xlings __carrier-env: expected K=V, got '{}'", kv);
                return 2;
            }
            luban::platform::set_env_variable(std::string(kv.substr(0, eq)), std::string(kv.substr(eq + 1)));
        }
        carried.push_back(argv[0]);
        for (++i; i < argc; ++i) carried.push_back(argv[i]);
        carried.push_back(nullptr);
        argc = static_cast<int>(carried.size()) - 1;
        argv = carried.data();
    }
    if (libxlings::worker::claims(argc, argv)) return libxlings::worker::run(argc, argv);
    // A machine set up before stage-0 left this archive boots `init=<home>/boot/xlings-init`, which
    // is this binary: it is handed to the stage-0 beside it (libxlings/src/compat/companions).
    if (const auto handed = xlings::compat::companions::v2026_12::hand_to_stage0(argc, argv)) return *handed;

    // The first process inside a SubOS sandbox (luban.subos.session). Before
    // everything: it must not read, adopt or write any home -- inside, the
    // home is the sandbox's view of it -- and it is not a shim.
    // Inside a carrier's machine (design part 3 §5.3): mount one granted
    // Windows directory. Run there by the xlings on the host, as root.
    if (argc >= 2 && std::string_view(argv[1]) == "__carrier-probe") {
        luban::subos::carrier::set_client_version(std::string(xlings::Info::VERSION));
        return luban::subos::carrier::guest_probe();
    }
    // Run in a carrier's machine by the build the host granted it: this
    // program becomes the guest's xlings (design 2026-11-21-issue-724 §4.4).
    if (argc >= 2 && std::string_view(argv[1]) == "__carrier-adopt") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return luban::subos::carrier::guest_adopt(args);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "__carrier-grant") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return luban::subos::carrier::wsl2::guest_grant(args);
    }

    if (argc >= 2 && std::string_view(argv[1]) == "__session-init") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return luban::subos::session::session_init(args);
    }

    // The clipboard of a sandbox granted it: started as wl-copy / wl-paste /
    // xclip / xsel from the bridge's directory (session-init's links), or the
    // broker's side of it on the host. Configured, never a command of its own.
    if (argc >= 1)
        if (auto tool = xlings::clipboard::bridge_tool(argv[0])) {
            std::vector<std::string> args(argv + 1, argv + argc);
            return xlings::clipboard::bridge(*tool, args);
        }
    if (argc >= 2 && std::string_view(argv[1]) == "__clipboard") {
        std::vector<std::string> args(argv + 2, argv + argc);
        return xlings::clipboard::host(args);
    }

    // Shim handoff (#615), before anything else runs -- in particular before
    // any path is narrowed to the ANSI code page, which is where a stale
    // client dies silently in a directory outside it (mcpp#693).
    //
    // A shim in a subos bin whose home entry binary is a different file runs
    // the entry instead: the entry is the authority on what runs, and on
    // Windows a hard-link shim can be left pointing at the previous build.
    // Nothing here writes; relinking belongs to the writer paths. Any failure
    // runs this process as before.
    if (!xlings::xvm::consume_handoff_marker()) {
        try {
            const auto own = luban::platform::get_executable_path();
            if (auto entry = xlings::xvm::handoff_target(own)) {
                if (const char* t = std::getenv("XLINGS_HANDOFF_TRACE");
                    t != nullptr && *t != '\0') {
                    std::cerr << "xlings: handoff " << own.string() << " -> "
                              << entry->string() << std::endl;
                }
                xlings::xvm::leave_given_directories();
                if (auto rc = luban::platform::handoff_exec(*entry, argc, argv)) {
                    return *rc;
                }
            }
        } catch (...) {
            // Not a reason to fail: run this build.
        }
    }

    luban::platform::init_console_output();

    // Multicall: check argv[0] to determine mode.
    auto program_name = xlings::xvm::extract_program_name(argv[0]);

    // COMPAT(0.4.8 → drop in 0.6.0): short-command aliases (xim/xvm/xself/
    // xsubos/xinstall) were removed in 0.4.8. If the user invoked one —
    // usually via a leftover symlink from an older install or a hand-typed
    // habit — print a migration error (centralized in compat::xself::v0_4_8)
    // and exit with code 2 instead of falling through to shim_dispatch's
    // cryptic "no version set for X".
    if (xlings::compat::xself::v0_4_8::report_deprecated_alias_if_match(program_name)) {
        return 2;
    }

    const bool is_cli = as_door || xlings::xvm::is_xlings_binary(program_name) || started_as_its_own_file(argv[0]);

    // `--system <os>-<arch>` (with `--at <dir>`, where that home lies in its system): the home of another
    // system beneath this run's home. Taken out here as `--home` is, before the command or after it.
    // `install --system` with no system after it is that command's own: the machine's system layer.
    //
    // `--home <DIR>`: this run's home, exactly as if XLINGS_HOME were set for
    // this process (ecosystem SPEC-010; mcpp has the same flag). Taken out of
    // argv here, before the first Config use, so nothing downstream sees it.
    // After `self init` the flag is that command's own (the home to select
    // persistently) and stays; a global one before it naming a different
    // directory is a usage error.
    std::vector<char*> args(argv, argv + argc);
    if (is_cli) {
        std::optional<std::string> global, system, at;
        std::vector<char*> kept{ args.front() };
        std::size_t word = 0;
        bool initArgs = false;
        for (std::size_t i = 1; i < args.size(); ++i) {
            const std::string_view a = args[i];
            if (a == "--") { kept.insert(kept.end(), args.begin() + i, args.end()); break; }
            if (!a.starts_with("-")) {
                initArgs = initArgs || (word == 1 && a == "init" && std::string_view(kept.back()) == "self");
                ++word;
            }
            if (!initArgs && (a == "--home" || a.starts_with("--home="))) {
                std::string value;
                if (a == "--home") {
                    if (i + 1 >= args.size()) {
                        std::cerr << "xlings: --home needs a directory\n";
                        return 2;
                    }
                    value = args[++i];
                } else value = std::string(a.substr(7));
                global = value;
                continue;
            }
            const bool layer = a == "--system" && std::ranges::contains(kept, std::string_view("install"), [](const char* w) { return std::string_view(w); })
                && (i + 1 == args.size() || !xlings::Config::names_a_system(args[i + 1]));
            if (!layer && (a == "--system" || a.starts_with("--system=") || a == "--at" || a.starts_with("--at="))) {
                const bool isSystem = a.starts_with("--system");
                auto& into = isSystem ? system : at;
                if (const auto eq = a.find('='); eq != std::string_view::npos) into = std::string(a.substr(eq + 1));
                else if (i + 1 < args.size()) into = args[++i];
                else {
                    std::cerr << "xlings: " << a << " needs " << (isSystem ? "a system, <os>-<arch>\n" : "a directory\n");
                    return 2;
                }
                continue;
            }
            kept.push_back(args[i]);
        }
        if (at && !system) {
            std::cerr << "xlings: --at says where the home of --system lies in it; give --system\n";
            return 2;
        }
        if (system) {
            // `--at` is a path of that system, taken as written: this machine's rules of a path are not applied.
            if (at && !at->starts_with('/') && !(at->size() > 2 && (*at)[1] == ':')) {
                std::cerr << "xlings: --at is where the home lies in its system: an absolute path\n";
                return 2;
            }
            const auto selected = xlings::Config::select_system(
                *system, at ? std::optional(std::filesystem::path(*at)) : std::nullopt);
            if (!selected) {
                std::cerr << "xlings: " << selected.error() << "\n";
                return 2;
            }
        }
        if (global) {
            std::error_code ec;
            const auto absolute = std::filesystem::absolute(*global, ec).lexically_normal();
            for (std::size_t i = 1; initArgs && i < kept.size(); ++i) {
                const std::string_view a = kept[i];
                std::string selected;   // the command's own flag, in either of its spellings
                if (a.starts_with("--home=")) selected = std::string(a.substr(7));
                else if (a == "--home" && i + 1 < kept.size()) selected = kept[i + 1];
                if (selected.empty() || std::filesystem::absolute(selected, ec).lexically_normal() == absolute) continue;
                std::cerr << "xlings: --home names " << absolute.string()
                          << " and `self init --home` names " << selected
                          << "; give one of them\n";
                return 2;
            }
            // The stated home is this run's (#790). `--home` names a raw home, as XLINGS_HOME does, whose
            // locator is followed; the home the single-file entry handed over (`__entry-home`), an
            // override read before the variable, gives way to it. The variable names the run's home here
            // and for the programs the run starts.
            xlings::Config::override_home({});
            luban::platform::set_env_variable("XLINGS_HOME", absolute.string());
        }
        if (global || system) {
            args = std::move(kept);
            argc = static_cast<int>(args.size());
            argv = args.data();
        }
    }

    // Everything below builds and narrows std::filesystem paths from argv[0]
    // and from the process's working directory (Config::paths(), the
    // owner-anchored home lookup, the profile auto-upgrade) before any
    // command has had a chance to install its own error handling. On
    // Windows, converting such a path to the process's ANSI code page throws
    // std::system_error when the path holds a character that code page
    // cannot represent (mcpp#693); left uncaught, that exception reached
    // std::terminate and the process aborted with no output at all. The
    // activeCodePage manifest declared under [resources] in mcpp.toml
    // removes the throw on Windows 10 1903 and later, by making the
    // process's ANSI code page UTF-8; this handler is what makes the
    // failure visible instead of silent on older hosts, and it also covers
    // shim_dispatch, which — unlike xlings::cli::run — installs no handler
    // of its own.
    const bool interface_call = is_cli && argc >= 2 && std::string_view(argv[1]) == "interface";
    int rc = 1;
    try {
        // Owner-anchored shim dispatch (0.4.48): a shim resolves against the
        // home that owns the shim file (owner → env → default), not against
        // ambient XLINGS_HOME. Must run BEFORE the first Config use below.
        // The xlings CLI itself keeps the env-first home resolution.
        // See .agents/docs/2026-06-04-shim-owner-anchoring-design.md.
        if (!is_cli) {
            if (auto home = xlings::xvm::resolve_dispatch_home(program_name, argv[0])) {
                xlings::Config::override_home(*home);
            }
        } else {
            std::vector<std::string_view> words(argv + 1, argv + argc);
            xlings::Config::command_reads_only(xlings::home::is_read_only_command(words));
            xlings::Config::command_changes_where_it_stands(xlings::home::changes_where_it_stands(words));
        }

        auto& p = xlings::Config::paths();
        if (carriedStaging)
            xlings::cli::bootstrap_carried_home(*carriedStaging, carriedVersion);
        // A locator that names nothing usable is refused, never stepped over
        // to another home (SPEC-010 §2). `self init --force --home` repairs it.
        if (is_cli && !p.locatorError.empty()) {
            std::vector<std::string_view> words(argv + 1, argv + argc);
            const bool repairing = words.size() >= 2 && words[0] == "self" && words[1] == "init"
                && std::ranges::find(words, std::string_view("--force")) != words.end();
            if (!repairing) {
                std::cerr << "xlings: " << p.locatorError
                          << "\n  help: run `xlings self init --force --home <dir>` to select a home\n";
                return 1;
            }
        }
        // A home of one system asked to be another's is refused before anything is done in it.
        if (is_cli && !p.systemError.empty()) {
            std::cerr << "xlings: " << p.systemError << "\n";
            return 1;
        }
        // Inside a Luban system, a user's first write makes their view of the
        // system's store (design 2026-10-20 §4.6): their own choices, shims
        // and logs -- no index, no store, so nothing to ask about. What needs
        // the administrator asks when it does (install, update).
        if (is_cli && p.ownHomeNew)
            if (auto started = xlings::Config::start_own_home(); !started) xlings::log::warn("{}", started.error());
        // BEFORE the export below, which is the only chance to see what the caller
        // actually passed. See config.cppm's ambient_home_env.
        xlings::capture_ambient_home_env();
        luban::platform::set_env_variable("XLINGS_HOME", p.homeDir.string());
        // The home's ca-certificates bundle is this program's trust roots where the system has
        // none, for its own transfers and the processes it starts (xlings#780).
        libxlings::network::set_trust_adopter([](const std::filesystem::path& bundle) {
            luban::platform::set_env_variable("SSL_CERT_FILE", bundle.string());
            return true;
        });
        // And its own where the home has none either: a machine without any could not fetch that package (D309).
        libxlings::network::set_trust_roots({.pem = xlings::trust_roots::pem(), .date = xlings::trust_roots::date()});

        const std::vector<std::string_view> commandWords(argv + 1, argv + argc);
        const bool readOnlyInterface = is_cli && !commandWords.empty()
            && commandWords[0] == "interface" && xlings::home::is_read_only_command(commandWords);

        // COMPAT(0.4.17 → permanent self-heal): if the user updated xlings via
        // `xlings update xlings` (which only flips the xvm pointer; it doesn't
        // call ensure_home_layout), the on-disk shell profiles will be stale.
        // Have the new binary auto-upgrade them on its first run. Cheap on the
        // unchanged path (one read + version compare per profile file).
        if (!readOnlyInterface)
            xlings::compat::xself::v0_4_17::auto_upgrade_profiles_if_stale(p.homeDir);

        // A home that predates `.xlings-home` gains it on the first command of
        // a version that knows it (home_identity). A command, not a tool shim:
        // running `gcc` should not write into the home. One stat on the
        // ordinary path; a read-only home stays as it is and keeps being
        // recognised by its layout.
        if (is_cli && !readOnlyInterface) xlings::home_identity::adopt_legacy_home(p.homeDir);

        // What kind of home this is (xlings.core.home). A home a NEWER client
        // moved to a layout this one does not know is read, never written:
        // writing would undo what this client cannot see. Otherwise the mode
        // is declared once (inferred from where the home is, for a marker that
        // predates modes) and the layout raised to this client's -- layout 2
        // only adds directories, so an older client is unaffected. Commands
        // only, for the same reason as the marker above.
        bool refused = false;
        if (is_cli) {
            const auto& ctx = xlings::Config::home_context();
            luban::journal::trace("home", std::format("{} source={} mode={}{} layout={}", ctx.home.string(),
                xlings::home::to_string(ctx.source), xlings::home::to_string(ctx.mode),
                ctx.modeDeclared ? "" : " (inferred)", ctx.layout));
            if (!ctx.writable()) {
                std::vector<std::string_view> rest(argv + 1, argv + argc);
                if (!xlings::home::is_read_only_command(rest)) {
                    xlings::log::error(
                        "{} is at home layout {}, written by a newer xlings; this "
                        "client knows layout {} and only reads it. Run the home's "
                        "own client: {}",
                        p.homeDir.string(), ctx.layout, xlings::home::kLayout,
                        (p.homeDir / "bin" / "xlings").string());
                    rc = 1;
                    refused = true;
                }
            } else if (!readOnlyInterface && xlings::home_identity::has_marker(p.homeDir)
                       && (!ctx.modeDeclared || ctx.layout < xlings::home::kLayout)) {
                (void)xlings::home::declare(
                    p.homeDir,
                    ctx.modeDeclared ? std::nullopt : std::optional(ctx.mode),
                    xlings::home::kLayout);
            }
        }

        // What this process calls itself when another one has to wait for its
        // state lock. Set here because this is the only place that has argv and
        // is not itself a command; see xvm/lock.cppm.
        //
        // argv[0] is deliberately dropped: it is an absolute path to a store
        // payload and would fill the message with the one part of it the reader
        // already knows.
        {
            std::string command = "xlings";
            for (int i = 1; i < argc; ++i) {
                command += ' ';
                command += argv[i];
            }
            xlings::destructive_log::set_command(command);
            xlings::xvm::set_lock_command_hint(std::move(command));
        }

        if (refused) {
            // rc set above; fall through to the platform exit path.
        } else if (is_cli && argc >= 2 && std::string_view(argv[1]) == "__session-supervise") {
            // A detached session's supervisor (S3c): its signals are the session's own.
            rc = xlings::subos::sandbox::supervise_detached();
        } else if (is_cli) {
            // The program's stop word (reference architecture D36): a request to end -- Ctrl-C at the
            // terminal, its closing, a caller's SIGTERM -- asks every long step to stop; a command then
            // has two seconds to finish in order before the program ends as the request would have
            // ended it. The interface answers its caller in its own order instead (E_CANCELLED, 130).
            // A tool shim never takes it over: it becomes its program, or waits for it on Windows.
            luban::platform::take_over_stop(interface_call
                ? std::nullopt : std::optional<std::chrono::milliseconds>(std::chrono::seconds(2)));
            const std::stop_callback on_stop(luban::platform::stop_token(), [] { mcpplibs::cliui::screen::close(); });
            luban::journal::Timed timed("command");
            rc = xlings::cli::run(argc, argv);
            if (rc == 0) xlings::cli::after_command(argc, argv);
        } else {
            xlings::cli::refresh_shim_record_if_stale(program_name, argc > 0 ? std::filesystem::path(argv[0]) : std::filesystem::path{});
            xlings::cli::prepare_tool_front();
            rc = xlings::xvm::shim_dispatch(program_name, argc, argv);
        }
    } catch (const std::exception& e) {
        xlings::log::error("internal error: {}", e.what());
        rc = 1;
    } catch (...) {
        xlings::log::error("internal error: unknown exception");
        rc = 1;
    }

    // A request to end that came while the command ran: the program ends as it asked (130 at a shell),
    // after the command finished in order.
    mcpplibs::cliui::screen::release();
    if (is_cli && !interface_call) {
        luban::platform::end_as_requested();
    }

    if constexpr (luban::platform::is_macos) {
        // On macOS, static libc++ linked with dynamic libc++abi causes SIGABRT
        // during static destruction. Skip destructors — CLI tool needs no cleanup.
        std::cerr.flush();
        std::_Exit(rc);
    }
    return rc;
}
