module xlings.core.xim.lua_boundary;
import std;
import xlings.core.subos.environment;
import luban.subos.boundary;
import xlings.core.utils;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.executor;
import mcpplibs.xpkg.shell;
import xlings.core.xim.elf_port;
import xlings.core.xim.hook_tools;
import xlings.core.xim.hook_hold;
import xlings.core.xim.hook_fetch;
import nlohmann.json;
import mcpplibs.os;
import luban.platform;
import luban.subos.door;
import luban.subos.worker;
import luban.platform.target;
import xlings.core.config;
import xlings.core.home;
import xlings.core.home.layers;
import luban.okelf;
import xlings.core.log;
import luban.journal;
import xlings.core.xim.payload;
import xlings.core.xim.extract;
import xlings.core.xim.lua_protocol;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.policy_store;
import luban.subos.caps;
import luban.subos.ports;
import luban.subos.spec;
import luban.subos.confine;
import luban.subos.std_loader;
import luban.subos.backend.provider;
import luban.subos.backend;
import luban.subos.network;
import luban.subos.session;
import luban.subos.door.worker;
namespace xlings::xim::lua_boundary {
using luban::subos::door::worker::worker_watch;
namespace xpkg = mcpplibs::xpkg;
namespace fs = std::filesystem;
using Json = nlohmann::json;
namespace {
// A hook's commands through the process layer (libxpkg's HostPorts.spawn): in an
// image (design 2026-12-15), which runs upon any system its loader is on, the
// system's shell and process interface is chosen when it is loaded; in a library
// inside another program (design 2026-12-18 D7), the environment the library
// states for its programs is not that program's, and a command a hook runs
// receives it. One layer over mcpplibs.os for every host; the program, its
// working directory and the child's environment are the command's, with the
// live environment and the library's statements beneath its overrides.
using Sink = xpkg::shell::Sink;
using Status = xpkg::shell::Status;
using Run = xpkg::shell::Run;
namespace os = mcpplibs::os;
enum class Gather { None, Output, Log };
struct Route {
    os::process::stdio where = os::process::stdio::null;
    bool pipe = false;
    Gather gather = Gather::None;
};
xpkg::shell::HostSpawn process_layer_spawn_port() {
    return [](const xpkg::shell::Command& command, const xpkg::shell::Streams& streams,
              const std::function<void(std::string_view)>& log) -> Run {
        Run result;
        Status& status = result.status;
        const bool windows = luban::platform::on_windows();
        const auto tools = hook_tools::now();
        const auto stated_too = [&](os::process::spawn_options& options) {
            for (const auto& [name, value] : command.env)
                options.env.emplace_back(name, std::optional<std::string>(value));
            if (tools.programs.empty()) return;
            // After everything the hook finds by itself: a program it brings is the one it means.
            const auto stated = std::ranges::find(command.env, "PATH", &std::pair<std::string, std::string>::first);
            const char* live = std::getenv("PATH");
            const std::string path = stated != command.env.end() ? stated->second : live ? live : "";
            options.env.emplace_back("PATH", path + (path.empty() ? "" : ":") + tools.programs.string());
        };
        os::process::spawn_options lookup;
        luban::platform_impl::with_live_environment(lookup);
        stated_too(lookup);

        std::filesystem::path program_path;
        std::string argv0;
        std::vector<std::string> args;
        bool one_string = false;
        if (!command.argv.empty()) {
            const auto& shown = command.argv.front();
            auto program = luban::platform_impl::program_on_path(lookup, shown);
            if (!program) {
                status.kind = Status::Kind::Failed;
                status.code = 2;
                status.message = "no program named " + shown + " on PATH";
                return result;
            }
            if (windows) {
                const auto text = program->string();
                const auto slash = text.find_last_of("/\\");
                const auto dot = text.find_last_of('.');
                std::string extension = dot == std::string::npos || (slash != std::string::npos && dot < slash)
                                            ? std::string{}
                                            : text.substr(dot);
                for (auto& c : extension)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (extension == ".bat" || extension == ".cmd") {
                    status.kind = Status::Kind::Refused;
                    status.message = shown +
                        " is a batch file, and cmd parses a batch file's arguments again: "
                        "pass the command as one string instead of a list";
                    return result;
                }
            }
            program_path = *program;
            argv0 = shown;
            args.assign(command.argv.begin() + 1, command.argv.end());
        } else if (windows) {
            std::string comspec;
            for (const auto& entry : luban::platform_impl::live_environment()) {
                const auto eq = entry.find('=');
                if (eq == std::string::npos) continue;
                const std::string_view name(entry.data(), eq);
                const auto upper = [](char c) {
                    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
                };
                if (name.size() == 7 && std::ranges::equal(name, std::string_view("COMSPEC"),
                                                           [&](char a, char b) { return upper(a) == b; }))
                    comspec = entry.substr(eq + 1);
            }
            if (comspec.empty()) {
                auto program = luban::platform_impl::program_on_path(lookup, "cmd.exe");
                if (!program) {
                    status.kind = Status::Kind::Failed;
                    status.code = 2;
                    status.message = "no program named cmd.exe on PATH";
                    return result;
                }
                program_path = *program;
                argv0 = "cmd.exe";
            } else {
                program_path = std::filesystem::path(comspec);
                argv0 = comspec;
            }
            one_string = true;
            args = {"/d /s /c \"" + command.line + "\""};
        } else {
            if (tools.shell.empty()) {
                status.kind = Status::Kind::Failed;
                status.code = 2;
                status.message = "this system has no /bin/sh, and the home has no busybox to run the line: xlings install busybox";
                return result;
            }
            program_path = tools.shell;
            argv0 = "sh";
            args = {"-c", command.line};
        }

        std::filesystem::path cwd;
        if (!command.cwd.empty()) {
            std::error_code ec;
            if (!std::filesystem::is_directory(command.cwd, ec)) {
                status.kind = Status::Kind::Failed;
                status.code = windows ? 267 : 20;
                status.message = "the working directory " + command.cwd.string() + " is not a directory";
                return result;
            }
            cwd = command.cwd;
        }

        const auto route = [&](Sink sink) -> Route {
            if (sink == Sink::Inherit) return {.where = os::process::stdio::inherit};
            if (sink == Sink::Null) return {.where = os::process::stdio::null};
            if (sink == Sink::File && !log) return {.where = os::process::stdio::null};
            return {.where = os::process::stdio::pipe, .pipe = true,
                    .gather = sink == Sink::Capture ? Gather::Output : Gather::Log};
        };
        const auto out_route = route(streams.out);
        const auto err_route = route(streams.err);
        const bool combined = out_route.pipe && err_route.pipe && out_route.gather == err_route.gather;

        os::process::spawn_options options;
        luban::platform_impl::with_live_environment(options);
        stated_too(options);
        options.program = program_path;
        options.argv0 = argv0;
        options.args = std::move(args);
        options.one_string = one_string;
        options.cwd = cwd;
        options.out = out_route.where;
        options.err = combined ? os::process::stdio::output : err_route.where;
        auto started = os::process::process::spawn(options);
        if (!started) {
            status.kind = Status::Kind::Failed;
            status.code = started.error().native != 0 ? started.error().native : 1;
            status.message = started.error().message();
            return result;
        }
        auto& child = *started;
        const auto gather = [&](Gather how, std::string_view chunk) {
            if (how == Gather::Output) result.output.append(chunk);
            else if (how == Gather::Log && log) log(chunk);
        };
        const auto drain = [&](bool error, Gather how) {
            for (;;) {
                auto chunk = error ? child.read_error() : child.read_output();
                if (!chunk || chunk->empty()) break;
                gather(how, *chunk);
            }
        };
        os::result<os::process::exit_status> ended;
        if (out_route.pipe && err_route.pipe && !combined) {
            std::thread out_reader(drain, false, out_route.gather);
            std::thread err_reader(drain, true, err_route.gather);
            ended = child.wait();
            out_reader.join();
            err_reader.join();
        } else if (out_route.pipe || err_route.pipe) {
            const bool through_output = out_route.pipe || combined;
            drain(!through_output, out_route.pipe ? out_route.gather : err_route.gather);
            ended = child.wait();
        } else {
            ended = child.wait();
        }
        if (!ended) {
            status.kind = Status::Kind::Failed;
            status.code = ended.error().native != 0 ? ended.error().native : 1;
            status.message = ended.error().message();
            return result;
        }
        if (windows || !ended->by_environment) {
            status.kind = Status::Kind::Exit;
            status.code = ended->code;
        } else {
            status.kind = Status::Kind::Signal;
            status.code = ended->code >= 128 ? ended->code - 128 : ended->code;
        }
        return result;
    };
}
// A home of another system (design 2026-12-25 §12.2) holds programs this machine does not run. A hook that
// would start one is refused, naming the command: its work on files goes on as for any home.
struct ForeignHome {
    std::string why;               // said of a program that is refused
    std::vector<fs::path> roots;   // what lies beneath one is a package's
};
std::optional<fs::path>& fetch_store_() {
    static std::optional<fs::path> value;
    return value;
}
std::optional<ForeignHome> foreign_home_() {
    if (!Config::made_for_elsewhere()) return std::nullopt;
    const auto& paths = Config::paths();
    // A home, the downloads its hooks unpack beside, and the directory a fetch places payloads in.
    ForeignHome out{Config::foreign_system()
                        ? std::format("is a program of a package for {}, which this machine does not run",
                                      Config::system().str())
                        : std::format("is a program of a package in a home that lies at {} in its system: it is not "
                                      "run where the home is made", Config::logical_home().generic_string()),
                    {paths.homeDir, Config::downloads_dir(paths.dataDir)}};
    if (fetch_store_()) out.roots.push_back(*fetch_store_());
    return out;
}
std::optional<std::string>& refused_command_() {
    static std::optional<std::string> value;
    return value;
}
// The words of a command that are run: its program, or the first word of each command of a line.
std::vector<std::string> programs_of_(const xpkg::shell::Command& command) {
    if (!command.argv.empty()) return {command.argv.front()};
    std::vector<std::string> out;
    std::string word;
    bool quoted = false, started = false, wanted = true;
    char quote = 0;
    const auto ends = [&] {
        if (!started) return;
        // An assignment before a command (`A=1 cmd`) and a word that only runs another are passed over.
        const auto assignment = word.find('=') != std::string::npos && word.find_first_of("/\\") > word.find('=');
        if (wanted && !assignment && word != "env" && word != "exec" && word != "nohup" && word != "time") {
            out.push_back(word);
            wanted = false;
        }
        word.clear();
        started = false;
    };
    for (const char c : command.line) {
        if (quoted) {
            if (c == quote) quoted = false;
            else word += c;
        } else if (c == '"' || c == '\'') {
            quoted = started = true;
            quote = c;
        } else if (c == ' ' || c == '\t') {
            ends();
        } else if (c == ';' || c == '&' || c == '|' || c == '\n' || c == '(') {
            ends();
            wanted = true;
        } else {
            word += c;
            started = true;
        }
    }
    ends();
    return out;
}
xpkg::shell::HostSpawn refusing_package_programs_(xpkg::shell::HostSpawn run, ForeignHome foreign) {
    return [run = std::move(run), foreign = std::move(foreign)](
               const xpkg::shell::Command& command, const xpkg::shell::Streams& streams,
               const std::function<void(std::string_view)>& log) -> Run {
        os::process::spawn_options lookup;
        luban::platform_impl::with_live_environment(lookup);
        for (const auto& [name, value] : command.env) lookup.env.emplace_back(name, std::optional<std::string>(value));
        const auto of_a_package = [&](const fs::path& program) {
            return std::ranges::any_of(foreign.roots, [&](const fs::path& root) {
                const auto within = program.lexically_normal().lexically_relative(root.lexically_normal());
                return !within.empty() && *within.begin() != "..";
            });
        };
        for (const auto& word : programs_of_(command)) {
            fs::path program(word);
            if (word.find_first_of("/\\") == std::string::npos) {
                const auto found = luban::platform_impl::program_on_path(lookup, word);
                if (!found) continue;
                program = *found;
            } else if (program.is_relative()) {
                program = (command.cwd.empty() ? fs::current_path() : command.cwd) / program;
            }
            if (!of_a_package(program)) continue;
            std::string said = command.line;
            if (!command.argv.empty()) {
                said.clear();
                for (const auto& argument : command.argv) said += said.empty() ? argument : " " + argument;
            }
            refused_command_() = std::format("the hook runs `{}`, and {} {}", said,
                                             program.lexically_normal().string(), foreign.why);
            Run result;
            result.status.kind = Status::Kind::Refused;
            result.status.message = *refused_command_();
            return result;
        }
        return run(command, streams, log);
    };
}
// What the host does for a hook (libxpkg's HostPorts): `fs.extract` is this
// client's extractor, the one that lands a download (design 2026-11-27
// §9.7); `elf` is luban.okelf, the reader and writer `elfpatch` stamps a
// payload with (design 2026-12-14, E13) -- in this process or in the worker,
// which is this binary too; `spawn` is the process layer of the system the
// image runs upon (design 2026-12-15). In a library inside another program,
// `getenv` and `spawn` answer with the environment the library states for
// the programs it starts (design 2026-12-18 D7): a hook reads the variables of
// its call (libxlings' Call::variables), and the commands it runs receive them.
// The worker is told of a home of another system by the request, not by a home of its own. `download` is this client's
// downloads; a worker's asks its host for them (download_of_the_host_), whose cache they are kept in.
xpkg::HostPorts host_ports(const std::optional<ForeignHome>& foreign) {
    xpkg::HostPorts ports{.extract = [faithful = foreign.has_value()](const fs::path& archive, const fs::path& dir,
                                                                      int strip) -> std::optional<std::string> {
        ExtractOptions options;
        options.strip = strip;
        options.faithful = faithful;
        auto extracted = extract_archive_detailed(archive, dir, options);
        if (!extracted) return extracted.error().message;
        return std::nullopt;
    }, .download = hook_fetch::fetch, .elf = elf_port()};
    // And where the system has no shell, since that layer knows of none but the system's.
    if (mcpplibs::os::is_openkal || xlings::utils::environment_embedded() || !hook_tools::wanted().empty())
        ports.spawn = process_layer_spawn_port();
    if (foreign) ports.spawn = refusing_package_programs_(process_layer_spawn_port(), *foreign);
    // By the names' rule of the system: PATH is `Path` to a command PowerShell started, and the C library of an image
    // compares names by their case.
    ports.getenv = [](std::string_view name) { return xlings::utils::env_value(name); };
    return ports;
}
// What a recipe is read for: the install's platform and architecture, which
// its top level is told as the loader tells it, and the index whose libs a
// recipe in no index of its own imports -- the one its hooks get
// (libxpkg's ReadTarget).
xpkg::ReadTarget read_target(const xpkg::ExecutionContext& context) {
    return {context.platform, context.arch, context.pkgindex_dir};
}
std::expected<xpkg::PackageExecutor, std::string> in_process(const fs::path& package,
                                                             const xpkg::ExecutionContext& context) {
    auto executor = xpkg::create_executor(package, read_target(context));
    if (executor) executor->set_host_ports(host_ports(foreign_home_()));
    return executor;
}
std::expected<std::optional<luban::subos::policy::Policy>, std::string> policy() {
    const auto& p = Config::paths();
    return luban::subos::policy_store::read({p.homeDir}, p.activeSubos, Info::VERSION);
}
// What reading a recipe runs under. Inside a Luban system its policy is the
// one already around this process (design 2026-10-20 §4.13 V12): a worker
// under it again needs the home written, which a sandbox's /xlings never is
// -- a desktop's search found nothing. A read there is as in a home with no
// policy.
std::expected<std::optional<luban::subos::policy::Policy>, std::string> read_policy() {
    auto p = policy();
    if (p && *p && Config::inside_a_boundary())
        p->reset();
    return p;
}
luban::subos::policy::Policy minimum_layer_policy() {
    auto declared = luban::subos::policy::preset(luban::subos::policy::Preset::Dev);
    declared.needs["fs"] = luban::subos::policy::Need::Must;
    declared.needs["pid"] = luban::subos::policy::Need::Must;
    return declared;
}
std::expected<bool, std::string> needs_layer_boundary(const std::string& provider = {}) {
    auto layer = home::read_system_layer();
    if (!layer)
        return std::unexpected(layer.error());
    if (!*layer)
        return false;
    std::error_code ec;
    if (fs::equivalent(**layer, Config::paths().homeDir, ec))
        return false;
    auto snapshot = home::layers::read_snapshot(**layer);
    if (!snapshot)
        return std::unexpected(snapshot.error());
    if (provider.empty())
        return true;
    for (const auto& [target, info] : snapshot->versions) {
        for (const auto& [key, data] : info.versions) {
            const auto owner = xvm::recorded_owner(snapshot->versions, target, key);
            if (!owner)
                continue;
            const auto canonical =
                owner->ns.empty() ? owner->package : owner->ns + ":" + owner->package;
            if (canonical == provider)
                return true;
        }
    }
    return false;
}
// `fs.download` in a worker is a question it asks amid a hook, and the host's answer: the files' addresses and digests,
// and where the files are or why one is not to be had.
constexpr std::string_view kAsksForFiles = "files_wanted";

std::optional<std::vector<xpkg::Download>> files_asked_(const std::string& message) {
    const auto said = Json::parse(message, nullptr, false);
    if (!said.is_object() || !said.contains(kAsksForFiles) || !said[kAsksForFiles].is_array()) return std::nullopt;
    std::vector<xpkg::Download> files;
    for (const auto& one : said[kAsksForFiles])
        files.push_back({.url = one.value("url", std::string()),
                         .mirrors = one.value("mirrors", std::unordered_map<std::string, std::string>{}),
                         .sha256 = one.value("sha256", std::string())});
    return files;
}

Json files_given_(const std::vector<xpkg::Download>& files) {
    auto fetched = hook_fetch::fetch(files);
    if (!fetched) return {{"error", fetched.error()}};
    auto paths = Json::array();
    for (const auto& path : *fetched) paths.push_back(path.string());
    return {{"paths", std::move(paths)}};
}

// Whether this program, started again with the worker's word, is the worker: its main asked for that word
// (claims_worker). One that did not would start itself anew for every hook.
std::atomic<bool>& serves_a_worker_() {
    static std::atomic<bool> served{false};
    return served;
}

using luban::subos::door::worker::AuditState;
struct Worker {
    fs::path scratch;
    fs::path view;                 // what only the hook's root is made of: beside `scratch`, which the hook writes
    std::string backend;
    luban::subos::boundary::Held held;
    fs::path payload;
    fs::path shadow_parent;
    fs::path recipe_logs;          // where what a recipe's top level printed is kept; empty: it is not
    xpkg::ExecutionContext effect_context;
    bool readonly_payload{false};
    std::set<fs::path> hook_logs;
    Json effects = Json::object();
    std::shared_ptr<AuditState> audit_state = [] {
        auto state = std::make_shared<AuditState>();
        state->warn = [](std::string_view message) { log::warn("{}", message); };
        return state;
    }();
    bool audited{true};            // each action is a line of the operations' journal: a policy's worker alone
    bool audit(Json event) {
        if (!audited) return true;
        if (luban::journal::append_checked(audit_state->path,
                                    {.kind = luban::journal::Kind::Ops, .fields = std::move(event)}))
            return true;
        if (audit_state->required) {
            failure = "locked Lua worker audit could not be persisted";
            process.reset();
            return false;
        }
        if (!audit_state->warning.exchange(true)) {
            log::warn("Lua worker audit could not be persisted: {}", audit_state->path.string());
        }
        return true;
    }
    std::expected<void, std::string> validate_effects(xpkg::HookResponse& response,
                                                      bool pending_payload = false) const {
        try {
            std::vector<fs::path> roots{fs::weakly_canonical(scratch)};
            if (!effect_context.install_dir.empty())
                roots.push_back(fs::weakly_canonical(effect_context.install_dir));
            for (const auto& [spec, dep] : effect_context.resolved_deps)
                roots.push_back(fs::canonical(dep.install_dir));
            auto under = [](const fs::path& path, const fs::path& root) {
                const auto relative = path.lexically_relative(root);
                return path == root ||
                       (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..");
            };
            auto permitted = [&](const fs::path& path) {
                const auto canonical = fs::weakly_canonical(path);
                return std::ranges::any_of(
                    roots, [&](const auto& root) { return under(canonical, root); });
            };
            // A link to a library of the operating system's own (T0: a host
            // link sentinel's -- the NVIDIA driver's userspace).
            auto system_library = [&](const fs::path& link) {
                if (!luban::platform::on_linux()) return false;
                std::error_code ec;
                if (!fs::is_symlink(fs::symlink_status(link, ec))) return false;
                const auto target = fs::canonical(link, ec);
                if (ec || !fs::is_regular_file(target, ec)) return false;
                const bool in_system = std::ranges::any_of(
                    std::array<fs::path, 4>{"/usr/lib", "/usr/lib64", "/lib", "/lib64"},
                    [&](const fs::path& dir) { return under(target, dir); });
                std::optional<unsigned> ownerUid;
                unsigned ownerMode = 0;
                if (const auto own = luban::platform::file_ownership(target)) {
                    ownerUid = own->uid;
                    ownerMode = own->mode;
                } else if (const auto uid = luban::subos::door::owner(target)) {
                    ownerUid = *uid;
                    std::error_code sec;
                    const auto st = fs::status(target, sec);
                    const auto writableByOthers =
                        std::filesystem::perms::group_write | std::filesystem::perms::others_write;
                    ownerMode = !sec && (st.permissions() & writableByOthers) != std::filesystem::perms::none ? 022u : 0u;
                }
                // Not this user's (root's; nobody's in a user namespace, which
                // is root outside it) and not writable by others.
                return in_system && ownerUid && *ownerUid != luban::subos::door::user_ids().euid
                       && (ownerMode & 022) == 0;
            };
            // `walk`: a directory source is every file under it, checked; a
            // registration's directory is only where its one file is (below).
            auto source = [&](const std::string& text, const fs::path& base, bool walk = true) {
                fs::path path(xvm::expand_path(text, Config::paths().homeDir.string()));
                if (path.empty())
                    throw std::runtime_error("empty host effect source");
                for (const auto& component : path)
                    if (component == "..")
                        throw std::runtime_error("host effect source contains upward traversal");
                if (path.is_relative())
                    path = base / path;
                if (!pending_payload && under(path.lexically_normal(), scratch)) {
                    if (effect_context.install_dir.empty() || readonly_payload)
                        throw std::runtime_error(
                            "scratch host effects require a user-owned persistent payload");
                    const auto directory = effect_context.install_dir / ".xlings-hook-effects";
                    std::error_code ec;
                    if (!fs::create_directory(directory, ec) &&
                        (ec || !fs::is_directory(fs::symlink_status(directory))))
                        throw std::runtime_error(
                            "cannot prepare owned hook effect snapshot directory");
                    std::random_device random;
                    const auto stage = directory / std::format("{:x}-{:x}", random(), random());
                    if (!fs::create_directory(stage))
                        throw std::runtime_error("cannot create exclusive hook effect snapshot");
                    const auto captured = stage / "source";
                    const auto relative = path.lexically_relative(scratch);
                    auto copied = luban::platform::copy_out_of_beneath(scratch, relative, captured);
                    if (!copied)
                        throw std::runtime_error("cannot snapshot scratch host effect: " +
                                                 copied.error());
                    path = captured;
                }
                auto lookup = path;
                if (pending_payload && !payload.empty() && under(path.lexically_normal(), payload))
                    lookup = shadow_parent / payload.filename() / path.lexically_relative(payload);
                if (!permitted(lookup))
                    throw std::runtime_error(
                        "host effect source escapes the recorded payload closure: " +
                        path.string());
                auto stable = [&](const fs::path& item) {
                    const auto canonical = fs::weakly_canonical(item);
                    const bool shadow = pending_payload && !payload.empty() &&
                                        under(canonical, shadow_parent / payload.filename());
                    return permitted(item) &&
                           (under(path, scratch) || !under(canonical, scratch) || shadow);
                };
                if (!stable(lookup))
                    throw std::runtime_error(
                        "host effect source points into mutable worker scratch");
                std::error_code ec;
                const auto status = fs::symlink_status(lookup, ec);
                if (ec && ec != std::errc::no_such_file_or_directory)
                    throw std::runtime_error("cannot inspect host effect source: " + ec.message());
                if (fs::is_symlink(status) && !fs::exists(lookup))
                    throw std::runtime_error("host effect source is a dangling symlink");
                if (walk && fs::is_directory(lookup)) {
                    for (const auto& entry : fs::recursive_directory_iterator(lookup)) {
                        if (!stable(entry.path()))
                            throw std::runtime_error(
                                "host effect source contains a symlink outside "
                                "the recorded payload closure: " +
                                entry.path().string());
                        if (entry.is_symlink() && !fs::exists(entry.path()))
                            throw std::runtime_error(
                                "host effect source contains a dangling symlink");
                    }
                }
                return path;
            };
            const auto coordinate =
                xvm::coordinate_from_payload_path(effect_context.install_dir.generic_string());
            const bool is_xlings = coordinate && coordinate->package == "xlings" &&
                                   (coordinate->ns == "xim" || coordinate->ns.empty());
            for (auto& operation : response.xvm_ops) {
                if (operation.op == "add") {
                    if (operation.name.empty() || operation.name == "." || operation.name == ".." ||
                        operation.name.find_first_of("/\\") != std::string::npos)
                        throw std::runtime_error("invalid host effect target name");
                    if (operation.name == "xlings" && !is_xlings)
                        throw std::runtime_error(
                            "only the xlings package may register the shared client");
                    if (effect_context.install_dir.empty())
                        throw std::runtime_error("host registration requires a package payload");
                    // What a registration exposes is its own file (a program,
                    // a library: bindir/filename) or asset (files: src, walked
                    // below) -- not everything beside it. A payload may hold
                    // links another package keeps there for this host
                    // (libglvnd's lib/glx-vendor, filled by the graphics
                    // stack), which are not its registrations' and refused
                    // them in a scope that has not recorded those payloads.
                    // Only a program run through its alias has its whole
                    // directory on PATH: that directory is walked.
                    const bool library = operation.type == "lib";
                    const bool on_path = !operation.alias.empty() && !library && operation.type != "group";
                    const auto base =
                        source(operation.bindir.empty() ? effect_context.install_dir.string()
                                                        : operation.bindir,
                               effect_context.install_dir, on_path);
                    operation.bindir = base.string();
                    if (operation.type == "files") {
                        const fs::path relative(operation.src);
                        if (relative.is_absolute())
                            throw std::runtime_error(
                                "file asset source must be relative to its payload");
                        // One file, the operating system's library (as below):
                        // nvidia-gl-host-link's GBM backend.
                        if (!system_library(base / relative)) (void)source(operation.src, base);
                    } else if (library) {
                        const fs::path relative(operation.filename.empty() ? operation.name
                                                                           : operation.filename);
                        if (relative.is_absolute())
                            throw std::runtime_error("artifact source name must be relative");
                        // A library of the operating system's own (T0: a host
                        // link sentinel's -- the NVIDIA driver's userspace):
                        // in a system library directory, not this user's to
                        // change. Not a user's data; what the boundary keeps
                        // out is that, and a recipe's own scratch.
                        if (!system_library(base / relative)) (void)source(relative.string(), base);
                    } else if (operation.type != "group" && operation.alias.empty()) {
                        const auto name =
                            operation.filename.empty() ? operation.name : operation.filename;
                        const fs::path relative(name);
                        if (relative.is_absolute())
                            throw std::runtime_error("artifact source name must be relative");
                        (void)source(name, base);
                    }
                } else if (operation.op == "headers" || operation.op == "remove_headers") {
                    operation.includedir =
                        source(operation.includedir, effect_context.install_dir).string();
                }
            }
            return {};
        } catch (const std::exception& error) {
            return std::unexpected("unsafe Lua host effect: " + std::string(error.what()));
        }
    }
    std::expected<void, std::string> refresh_payload() {
        if (payload.empty())
            return {};
        try {
            std::error_code status_error;
            const auto status = fs::symlink_status(payload, status_error);
            if (status_error && status_error != std::errc::no_such_file_or_directory)
                return std::unexpected(status_error.message());
            if (status.type() != fs::file_type::directory &&
                status.type() != fs::file_type::not_found)
                return std::unexpected("hook payload must be a real directory");
            const auto target = shadow_parent / payload.filename();
            std::error_code ec;
            fs::remove_all(target, ec);
            if (ec)
                return std::unexpected(ec.message());
            if (status.type() == fs::file_type::directory) {
                // The shadow keeps the payload's executable property in both forms, and
                // publication restores what the shadow holds.
                if (auto copied = mcpplibs::os::fs::copy_tree(payload, target); !copied)
                    return std::unexpected(copied.error().message());
            } else {
                fs::create_directories(target);
            }
            return {};
        } catch (const std::exception& e) {
            return std::unexpected(e.what());
        }
    }
    std::expected<void, std::string> publish_payload() {
        if (payload.empty())
            return {};
        try {
            std::error_code payload_error;
            const auto previous_status = fs::symlink_status(payload, payload_error);
            if (payload_error && payload_error != std::errc::no_such_file_or_directory)
                return std::unexpected("cannot inspect hook payload destination: " +
                                       payload_error.message());
            if (previous_status.type() != fs::file_type::directory &&
                previous_status.type() != fs::file_type::not_found)
                return std::unexpected("hook payload destination must be a real directory");
            const auto source = shadow_parent / payload.filename();
            std::error_code ec;
            const auto status = fs::symlink_status(source, ec);
            if (ec && ec != std::errc::no_such_file_or_directory)
                return std::unexpected(ec.message());
            if (status.type() != fs::file_type::directory &&
                status.type() != fs::file_type::not_found)
                return std::unexpected("hook returned a non-directory payload");
            if (status.type() == fs::file_type::not_found) {
                if (remove_payload_dir(payload) != RemoveOutcome::Removed)
                    return std::unexpected("cannot withdraw hook payload");
                return {};
            }
            std::random_device random;
            const auto trash = payload_trash_root(payload);
            if (trash.empty())
                return std::unexpected("hook payload is outside a managed store");
            fs::create_directories(trash);
            const auto stage = trash / std::format("hook-{:x}-{:x}", random(), random());
            if (!fs::create_directory(stage))
                return std::unexpected("cannot create hook publication staging directory");
            struct Cleanup {
                fs::path directory;
                ~Cleanup() {
                    std::error_code ignored;
                    fs::remove_all(directory, ignored);
                }
            } cleanup{stage};
            const auto ready = stage / "payload";
            auto copied = luban::platform::copy_out_of_beneath(shadow_parent, payload.filename(), ready);
            if (!copied)
                return std::unexpected(copied.error());
            if (previous_status.type() == fs::file_type::not_found) {
                if (fs::is_empty(ready))
                    return {};
                return luban::platform::rename_no_replace(ready, payload);
            }
            auto previous = set_aside_payload(payload);
            if (!previous)
                return std::unexpected(previous.error());
            if (remove_payload_dir(payload) != RemoveOutcome::Removed)
                return std::unexpected("cannot prepare hook payload destination");
            auto published = luban::platform::rename_no_replace(ready, payload);
            if (!published)
                return std::unexpected(published.error());
            previous->commit();
            return {};
        } catch (const std::exception& e) {
            return std::unexpected(e.what());
        }
    }

    std::optional<luban::subos::worker::Process> process;
    std::optional<std::string> failure;
    ~Worker() {
        process.reset();
        if (!view.empty()) {
            std::error_code ec;
            fs::remove_all(view, ec);
        }
        if (!scratch.empty()) {
            std::error_code ec;
            fs::remove_all(scratch, ec);
        }
    }
    std::expected<Json, std::string> call(Json request) {
        if (audit_state->failed.load()) {
            failure = "locked Lua worker exec audit could not be persisted";
            process.reset();
        }
        if (failure)
            return std::unexpected(*failure);
        const auto operation = request.at("operation").get<std::string>();
        const bool capture = operation != "executor" ||
                             request.at("invocation").at("action") == "load" ||
                             request.at("invocation").at("action") == "set_log_level";
        if (capture) {
            auto name = operation;
            if (request.contains("invocation"))
                name += "." + request.at("invocation").at("action").get<std::string>();
            request["capture_log"] = (scratch / (name + ".log")).generic_string();
        }
        Json event = {{"event", "recipe-worker-action"}, {"operation", request.at("operation")}};
        if (request.contains("package"))
            event["package"] = request.at("package");
        if (request.contains("invocation")) {
            event["package"] = request.at("invocation").at("package");
            event["action"] = request.at("invocation").at("action");
            event["hook"] = request.at("invocation").at("hook");
        }
        if (!audit(event))
            return std::unexpected(*failure);
        request["protocol"] = xpkg::kHookBoundaryProtocol;
        if (const auto foreign = foreign_home_()) {
            auto roots = Json::array();
            for (const auto& root : foreign->roots) roots.push_back(root.generic_string());
            request["foreign"] = {{"why", foreign->why}, {"roots", std::move(roots)}};
        }
        auto wire = process->exchange(request.dump());
        while (const auto files = wire ? files_asked_(*wire) : std::nullopt) wire = process->exchange(files_given_(*files).dump());
        if (audit_state->failed.load()) {
            failure = "locked Lua worker exec audit could not be persisted";
            process.reset();
            return std::unexpected(*failure);
        }
        if (!wire) {
            failure = wire.error();
            return std::unexpected(*failure);
        }
        try {
            auto answer = Json::parse(*wire);
            if (answer.at("protocol").get<int>() != xpkg::kHookBoundaryProtocol)
                throw std::runtime_error("Lua worker protocol mismatch");
            if (capture) {
                const auto source = fs::path(request.at("capture_log").get<std::string>());
                auto captured = luban::subos::worker::read_log(scratch, source.filename().string());
                if (captured) {
                    const auto& contents = *captured;
                    const auto published = recipe_logs.empty() ? source
                        : recipe_logs / (scratch.filename().string() + "." + source.filename().string());
                    try {
                        if (!recipe_logs.empty()) luban::platform::write_file_atomic(published.string(), contents);
                    } catch (const std::exception& error) {
                        failure = "cannot publish recipe log " + published.string() + ": " +
                                  error.what();
                        return std::unexpected(*failure);
                    }
                    if (!answer.at("ok").get<bool>()) {
                        std::istringstream lines(contents);
                        std::deque<std::string> tail;
                        std::string line;
                        while (std::getline(lines, line)) {
                            tail.push_back(line);
                            if (tail.size() > 20)
                                tail.pop_front();
                        }
                        std::string message = answer.at("error").get<std::string>() +
                                              "\nrecipe log: " + published.string();
                        for (const auto& text : tail)
                            message += "\n" + text;
                        answer["error"] = std::move(message);
                    }
                } else if (answer.at("ok").get<bool>()) {
                    throw std::runtime_error("recipe output unavailable: " + captured.error());
                }
            }
            if (!answer.at("ok").get<bool>()) {
                failure = answer.at("error").get<std::string>();
                return std::unexpected(*failure);
            }
            event["event"] = "recipe-worker-result";
            if (!audit(event))
                return std::unexpected(*failure);
            if (answer.contains("refused")) refused_command_() = answer.at("refused").get<std::string>();
            return answer.at("value");
        } catch (const std::exception& e) {
            failure = "invalid Lua worker response: " + std::string(e.what());
            return std::unexpected(*failure);
        }
    }
};
// The hook runtime contract (design 2026-11-21-issue-724 §4.1): the root a
// hook runs in has, for the home's runtime family, a runtime at the family's
// standard loader path -- the root's own, or the environment's. Decided for
// this process's root, so a host, the host as a private domain shows it and
// a worker over it get one answer. `mounts`: what a worker adds to give it.
struct HookRuntime_ {
    const luban::subos::std_loader::Standard* standard {};
    luban::subos::std_loader::Need need { luban::subos::std_loader::Need::Present };
    std::vector<luban::subos::spec::MountOp> mounts;
    std::string envGlibc;
};
HookRuntime_ hook_runtime_() {
    namespace sl = luban::subos::std_loader;
    HookRuntime_ r;
    if (!luban::platform::on_linux()) return r;
    r.standard = sl::of_arch(luban::platform::build().arch);
    if (!r.standard) return r;
    const auto family = Config::paths().homeDir / "abi" / std::string(r.standard->family);
    std::error_code ec;
    const bool has = fs::exists(family / std::string(r.standard->loader), ec);
    r.need = sl::decide("/", *r.standard, has);
    if (has)
        if (auto doc = luban::platform::read_file(Config::paths().homeDir / "abi.json")) {
            auto j = Json::parse(*doc, nullptr, false);
            if (j.is_object() && j.contains("families") && j["families"].contains(r.standard->family)) {
                auto libc = j["families"][std::string(r.standard->family)].value("libc", std::string{});
                if (libc.starts_with("glibc@")) r.envGlibc = libc.substr(6);
            }
        }
    if (r.need != sl::Need::Link && r.need != sl::Need::Merge) return r;
    // The directory as the worker's root has it: a link to a real one
    // (/lib -> usr/lib) is merged where it leads.
    fs::path dir(r.standard->dir);
    if (r.need == sl::Need::Merge) dir = fs::canonical(dir, ec);
    if (ec) {
        r.need = sl::Need::Unprovided;
        return r;
    }
    const auto entries = sl::family_entries(family);
    r.mounts = sl::mounts(r.need, dir, entries, r.need == sl::Need::Merge ? sl::names_in(dir) : std::set<std::string>{});
    if (r.need == sl::Need::Merge)
        for (const auto& [name, file] : entries)
            if (fs::exists(dir / name, ec))
                log::debug("hook runtime: {} keeps this machine's {} (the environment's is {})", dir.string(), name, file.string());
    return r;
}

std::string hook_runtime_note_(const HookRuntime_& r, std::string unavailable) {
    if (!r.standard) return {};
    static const auto hostGlibc = luban::platform::host_glibc_version();   // a program is started to ask
    return luban::subos::std_loader::note(*r.standard, {.need = r.need,
                                                 .unavailable = std::move(unavailable),
                                                 .rootGlibc = hostGlibc,
                                                 .envGlibc = r.envGlibc});
}


bool listed_(const fs::path& directory) {
    std::error_code ec;
    fs::directory_iterator(directory, ec);
    return !ec;
}

// What of a top-level directory a program of this user finds: all of it, or, of one that cannot be listed (another
// user's, /root; a /home that names nobody), the first directory on the way to this home that can. Nothing where there
// is none.
std::optional<fs::path> part_found_(const fs::path& top, const fs::path& home) {
    if (listed_(top)) return top;
    const auto rest = home.lexically_relative(top);
    if (rest.empty() || *rest.begin() == "..") return std::nullopt;
    auto part = top;
    for (const auto& name : rest)
        if (listed_(part /= name)) return part;
    return std::nullopt;
}

// <home>/logs/recipes, made where it is not there; an error where a link stands on the way to it.
std::expected<fs::path, std::string> owned_recipe_logs_(const fs::path& home) {
    auto at = fs::canonical(home);
    for (const auto directory : {"logs", "recipes"}) {
        at /= directory;
        std::error_code error;
        const auto status = fs::symlink_status(at, error);
        if (error && error != std::errc::no_such_file_or_directory)
            return std::unexpected("cannot inspect recipe log directory: " + error.message());
        if (fs::exists(status) && !fs::is_directory(status))
            return std::unexpected("recipe log directory is not an owned directory: " + at.string());
        if (!fs::exists(status)) fs::create_directory(at);
        if (fs::canonical(at) != at) return std::unexpected("recipe log directory traverses a symlink: " + at.string());
    }
    return at;
}

// A directory of one worker's, which its user alone enters.
std::expected<fs::path, std::string> private_directory_(const luban::subos::HomeView& home, const std::string& subos) {
    auto parent = home.run_dir(subos) / "lua";
    fs::create_directories(parent);
    // A home on another machine's filesystem (a Luban machine's, over
    // 9p or virtiofs; NFS): the worker's private directory and the output
    // it captures are this machine's, in the user's runtime directory --
    // a round trip per write saved, and a fence on a directory this
    // kernel keeps (design 2026-10-21 §3.4, J1).
    if (luban::platform::fs_caps(parent).remote)
        if (auto local = luban::platform::local_private_dir(std::format("xlings-lua/{}", subos)); !local.empty())
            parent = std::move(local);
    std::random_device random;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto made = parent / std::format("{}-{:x}-{:x}", luban::platform::get_pid(), random(), random());
        if (!fs::create_directory(made)) continue;
        std::error_code ec;
        fs::permissions(made, fs::perms::owner_all, fs::perm_options::replace, ec);
        if constexpr (!mcpplibs::os::is_image) {
            if (ec) return std::unexpected("cannot make the Lua worker directory private: " + ec.message());
        }
        return made;
    }
    return std::unexpected("cannot create private Lua worker directory");
}

std::expected<std::shared_ptr<Worker>, std::string>
launch(const luban::subos::policy::Policy& declared, const fs::path& package,
       const xpkg::ExecutionContext& context, bool build = false,
       const std::vector<fs::path>& hook_logs = {}, bool readonly_payload = false,
       bool layer_only = false, const std::vector<luban::subos::spec::MountOp>& runtime_mounts = {},
       const std::string& not_by_openkal = {}) {   // why openkal, asked first, cannot show what the hook finds
    try {
        const auto& paths = Config::paths();
        luban::subos::HomeView home{paths.homeDir};
        auto w = std::make_shared<Worker>();
        w->effect_context = context;
        w->readonly_payload = readonly_payload;
        w->audit_state->path = home.logs_dir(paths.activeSubos) / "events.ndjson";
        auto logs = owned_recipe_logs_(paths.homeDir);
        if (!logs) return std::unexpected(logs.error());
        w->recipe_logs = std::move(*logs);
        w->audit_state->required = declared.preset == luban::subos::policy::Preset::Locked;
        auto made = private_directory_(home, paths.activeSubos);
        if (!made) return std::unexpected(made.error());
        w->scratch = std::move(*made);
        // The instance the worker is confined to: a view made a moment ago
        // has none yet (bwrap cannot bind what is not there).
        fs::create_directories(home.instance(paths.activeSubos));
        // The worker is this program started again (libxlings.worker); in an image, the entry that
        // starts the image. An image asks the host door to start it inside the fence (confine_start
        // below): the door the program named when it started, or the one given when the home was
        // opened (libxlings::Home::open); with none, the door answers "unavailable" and the hook
        // does not run.
        const auto executable = luban::platform::get_executable_path();
        std::vector<std::string> command{executable.string(), std::string(kWorkerWord)};
        const bool full_trace =
            luban::platform::on_linux() && declared.observe == luban::subos::policy::Observe::Full;
        if (full_trace)
            command.push_back(std::string(luban::subos::worker::kTraceFlag));
        auto capabilities = luban::subos::caps::probe(home, {});
        if (!not_by_openkal.empty()) {
            capabilities.openkal = false;
            capabilities.openkal_missing = not_by_openkal;
        }
        // Identity files belong to this worker, rather than changing user instance data.
        const auto identity = w->scratch / "etc";
        fs::create_directory(identity);
        const auto ids = luban::subos::door::user_ids();
        const auto login = std::string("user");
        luban::platform::write_string_to_file(
            (identity / "passwd").string(),
            std::format("{}:x:{}:{}::/home/{}:/bin/sh\n", login, ids.uid, ids.gid, login));
        luban::platform::write_string_to_file((identity / "group").string(),
                                       std::format("{}:x:{}:\n", login, ids.gid));
        luban::platform::write_string_to_file((identity / "hosts").string(),
                                       "127.0.0.1 localhost\n::1 localhost\n");
        luban::platform::write_string_to_file((identity / "nsswitch.conf").string(),
                                       "passwd: files\ngroup: files\nhosts: files dns\n");

        auto p = declared;
        // A hook is an install action, never a second user session with desktop grants.
        p.grants.clear();
        p.grants_allowed.clear();
        p.mounts.clear();
        auto inherited = luban::platform::environment();
        luban::subos::spec::Request request{.instance = paths.activeSubos,
                                     .instance_dir = home.instance(paths.activeSubos),
                                     .user = "user",
                                     .argv = command,
                                     .host_env = inherited,
                                     .cwd = w->scratch.string()};
        // What the layer boundary (needs_layer_boundary, a borrowed payload)
        // asks of the filesystem is a write fence: a recipe does not write the
        // layer below this home or the payloads it borrows. Inside a Luban
        // system nested user namespaces are forbidden and bwrap cannot start;
        // there Landlock fences the writes, and the system's own pid namespace
        // already separates the worker from the host's processes. On a host
        // bwrap remains the only way, and a policy the user declared keeps
        // what it declared.
        // An image cannot ask the kernel for Landlock, nor fence itself: it asks for the fence, the door
        // that starts the worker puts it up, and a worker nobody fenced refuses to run (worker_main).
        const bool fence = luban::platform::on_linux() && layer_only && Config::inside_a_boundary() &&
                           !(capabilities.bwrap && capabilities.bwrap->usable) &&
                           (capabilities.landlock_abi >= 1 || mcpplibs::os::is_openkal);
        if (fence) {
            capabilities.landlock_abi = std::max(capabilities.landlock_abi, 1);
            for (const auto dimension : {"fs", "pid"})
                if (auto need = p.needs.find(dimension); need != p.needs.end())
                    need->second = luban::subos::policy::Need::Should;
            // What the worker writes, outside the instance the fence allows
            // (design 2026-10-20 §4.10, G12): its private directory and the
            // captured output in it, the recipe and hook logs, and this home's
            // own store -- never the layer below or a borrowed payload.
            for (const auto& dir : {w->scratch, w->recipe_logs, paths.homeDir / "logs", paths.dataDir / "xpkgs"}) {
                std::error_code ec;
                fs::create_directories(dir, ec);
                if (!ec) p.mounts.push_back({.src = dir.string(), .dst = {}, .rw = true, .mode_given = true});
            }
            for (const auto& log : hook_logs)
                if (!log.empty()) p.mounts.push_back({.src = log.parent_path().string(), .dst = {}, .rw = true, .mode_given = true});
        }
        // The trace of every program (observe=full) is a filter of the backend's process: bwrap's alone.
        if (luban::platform::on_linux() && (fence || full_trace))
            request.preferred = fence ? luban::subos::spec::Backend::Landlock : luban::subos::spec::Backend::Bwrap;
        if (p.net == luban::subos::policy::Net::Nat) luban::subos::network::place_resolver(home);
        auto compiled = luban::subos::backend::compile(p, home, capabilities, request);
        if (!compiled) {
            std::string reason = not_by_openkal.empty() ? "Lua worker isolation unavailable" : not_by_openkal;
            for (const auto& missing : compiled.error().missing)
                reason += "; " + missing.dimension + ": " + missing.reason;
            if (luban::platform::on_linux() && !fence) reason += "; `xlings self doctor --isolation --fix` sets it up";
            return std::unexpected(reason);
        }
        auto sandbox = std::move(*compiled);
        const bool shows = sandbox.backend == luban::subos::spec::Backend::Bwrap || sandbox.backend == luban::subos::spec::Backend::Openkal;
        if (!shows && sandbox.backend != luban::subos::spec::Backend::Landlock)
            for (const auto& path : hook_logs)
                if (!path.empty())
                    w->hook_logs.insert(path.lexically_normal());
        // An owned hook log: a regular file in <home>/logs/hooks, reached
        // through no symlink, made before the worker starts.
        const auto log_directory = home.home / "logs" / "hooks";
        auto own_log = [&](const fs::path& path) -> std::expected<void, std::string> {
            if (path.parent_path().lexically_normal() != log_directory.lexically_normal())
                return std::unexpected("hook log is outside the owned hook log directory");
            fs::create_directories(log_directory);
            if (fs::canonical(log_directory) != fs::canonical(home.home) / "logs" / "hooks")
                return std::unexpected("hook log directory traverses a symlink");
            if (!luban::subos::worker::prepare_log(path))
                return std::unexpected("hook log is not a writable regular file: " + path.string());
            w->hook_logs.insert(path.lexically_normal());
            return {};
        };
        // A worker that exists only to give the hook the runtime at the
        // standard loader path (#724 §4.1 (b)) sees this machine as the
        // hook in this process would -- every entry of / at its own path,
        // writable as it is for this user -- and nothing else changed but
        // that path: the root's own userland, plus the runtime.
        const bool transparent = !runtime_mounts.empty() && layer_only && !readonly_payload && !build;
        if (transparent && !shows)
            return std::unexpected("nothing here gives the hook the runtime at its standard path");
        if (transparent) {
            sandbox.mounts.clear();
            std::error_code ec;
            for (fs::directory_iterator it("/", ec), end; !ec && it != end; it.increment(ec)) {
                const auto name = it->path().filename().string();
                if (name == "proc" || name == "dev" || name == "sys") continue;
                std::error_code rec;
                const auto real = fs::canonical(it->path(), rec);
                if (rec || !fs::is_directory(real, rec)) continue;   // a link to nowhere, a file: no part of a userland
                const auto part = part_found_(real, fs::weakly_canonical(home.home, rec));
                if (!part) continue;
                const auto inside = *part == real ? fs::path("/" + name) : fs::path("/" + name) / part->lexically_relative(real);
                sandbox.mounts.push_back({luban::subos::spec::MountKind::Bind, part->generic_string(), inside.generic_string()});
            }
            sandbox.mounts.push_back({luban::subos::spec::MountKind::DevBind, "/dev", "/dev"});
            sandbox.mounts.push_back({luban::subos::spec::MountKind::Proc, "", "/proc"});
            sandbox.mounts.push_back({luban::subos::spec::MountKind::RoBind, "/sys", "/sys"});
        }
        std::optional<luban::subos::confine::Within> within;
        if (shows) {
            // No compiled instance mount is writable by default for a recipe.
            for (auto& mount : transparent ? std::span<luban::subos::spec::MountOp>{} : std::span(sandbox.mounts)) {
                if (mount.kind == luban::subos::spec::MountKind::Bind)
                    mount.kind = luban::subos::spec::MountKind::RoBind;
                for (const auto file : {"passwd", "group", "hosts", "nsswitch.conf"})
                    if (mount.dst == std::string("/etc/") + file)
                        mount.src = (identity / file).generic_string();
                if ((mount.dst == "/home" || mount.dst == "/tmp") && sandbox.backend == luban::subos::spec::Backend::Openkal) {
                    // An empty place of this start's own, which a file can be shown in: the recipe of an index there.
                    mount = {luban::subos::spec::MountKind::Tmpfs, "", mount.dst};
                } else if (mount.dst == "/home" || mount.dst == "/tmp") {
                    auto private_dir = w->scratch / (mount.dst == "/home" ? "home" : "tmp");
                    fs::create_directories(private_dir);
                    mount.kind = luban::subos::spec::MountKind::Bind;
                    mount.src = private_dir.generic_string();
                }
            }

            auto ro = [&](const fs::path& path) {
                // Every place of this machine is there already, at its own path.
                if (transparent || path.empty() || !fs::exists(path))
                    return;
                const auto destination = fs::absolute(path).lexically_normal();
                const auto source = fs::canonical(destination);
                // The read-only home already exposes its index symlinks. Make
                // their exact canonical targets visible in private /tmp/home;
                // binding again through the alias cannot create a destination
                // beneath that read-only symlink.
                sandbox.mounts.push_back({luban::subos::spec::MountKind::RoBind, source.generic_string(),
                                          source.generic_string()});
            };
            auto rw = [&](const fs::path& path) {
                if (path.empty())
                    return;
                fs::create_directories(path);
                auto canonical = fs::canonical(path);
                sandbox.mounts.push_back({luban::subos::spec::MountKind::Bind, canonical.generic_string(),
                                          canonical.generic_string()});
            };
            auto runtime_ro = [&](const fs::path& path) {
                if (transparent)
                    return;
                const auto destination = fs::absolute(path).lexically_normal();
                const auto source = fs::canonical(destination);
                ro(source);
                if (source == destination)
                    return;
                // Keep aliases already provided by a home/userland mount. A
                // masked runtime directory instead needs its literal INTERP
                // or RPATH spelling, as well as the canonical library target.
                for (const auto& mount : sandbox.mounts | std::views::reverse) {
                    const auto relative = destination.lexically_relative(fs::path(mount.dst));
                    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
                        continue;
                    if (mount.kind == luban::subos::spec::MountKind::RoBind ||
                        mount.kind == luban::subos::spec::MountKind::Bind) {
                        std::error_code error;
                        if (fs::equivalent(fs::path(mount.src) / relative, source, error))
                            return;
                    }
                    break;
                }
                sandbox.mounts.push_back({luban::subos::spec::MountKind::RoBind, source.generic_string(),
                                          destination.generic_string()});
            };
            ro(executable);
            if (auto runtime = luban::okelf::read(executable)) {
                std::set<fs::path> runtimeDirectories;
                if (!runtime->interpreter.empty()) {
                    if (!fs::is_regular_file(runtime->interpreter))
                        return std::unexpected("Lua worker ELF interpreter is unavailable: " +
                                               runtime->interpreter);
                    runtimeDirectories.insert(fs::path(runtime->interpreter).parent_path());
                }
                for (auto path : runtime->searchPaths) {
                    for (const auto token :
                         {std::string_view("${ORIGIN}"), std::string_view("$ORIGIN")}) {
                        std::size_t position{};
                        while ((position = path.find(token, position)) != std::string::npos) {
                            const auto origin = executable.parent_path().generic_string();
                            path.replace(position, token.size(), origin);
                            position += origin.size();
                        }
                    }
                    runtimeDirectories.insert(fs::path(path));
                }
                for (const auto& directory : runtimeDirectories) {
                    if (!directory.is_absolute() || !fs::is_directory(directory))
                        continue;
                    // A dev build's managed loader and libraries can be outside
                    // host_userland(), under the home that this worker masks.
                    runtime_ro(directory);
                }
                if (!runtime->interpreter.empty())
                    runtime_ro(runtime->interpreter);
            } else if (luban::okelf::is_elf(executable)) {
                return std::unexpected("cannot read the Lua worker ELF runtime: " +
                                       executable.string());
            }
            ro(package);
            ro(context.xpkg_dir);
            ro(context.project_data_dir);
            if (!Config::project_dir().empty())
                ro(Config::project_dir());
            if (!context.pkgindex_dir.empty())
                ro(context.pkgindex_dir);
            for (const auto& path : context.dependency_store_roots)
                ro(path);
            rw(w->scratch);
            if (build)
                rw(package);
            else if (readonly_payload) {
                // A link entry (an upstream's payload) is seen through its
                // store; what it names is mounted at its own path.
                std::error_code rec;
                const auto real = fs::canonical(context.install_dir, rec);
                ro(rec ? context.install_dir : real);
            } else if (!context.install_dir.empty()) {
                w->payload = fs::absolute(context.install_dir).lexically_normal();
                const auto parent = w->payload.parent_path();
                const auto store = parent.parent_path();
                const bool declared_store = std::ranges::any_of(
                    context.dependency_store_roots, [&](const auto& root) {
                        return fs::absolute(root).lexically_normal() == store;
                    });
                if (!declared_store || store.filename() != "xpkgs" ||
                    !xvm::coordinate_from_payload_path(w->payload.string()))
                    return std::unexpected("hook payload is outside its declared managed store");
                const auto expected_parent = fs::weakly_canonical(store) / parent.filename();
                if (fs::weakly_canonical(parent) != expected_parent)
                    return std::unexpected("hook payload parent traverses a symlink");
                fs::create_directories(parent);
                if (fs::canonical(parent) != expected_parent)
                    return std::unexpected("hook payload parent traverses a symlink");
                w->shadow_parent = w->scratch / "payload";
                fs::create_directory(w->shadow_parent);
                auto refreshed = w->refresh_payload();
                if (!refreshed)
                    return std::unexpected(refreshed.error());
                sandbox.mounts.push_back({luban::subos::spec::MountKind::Bind,
                                          w->shadow_parent.generic_string(),
                                          w->payload.parent_path().generic_string()});
            }
            for (const auto& path : hook_logs) {
                if (path.empty())
                    continue;
                if (auto owned = own_log(path); !owned)
                    return std::unexpected(owned.error());
                sandbox.mounts.push_back(
                    {luban::subos::spec::MountKind::Bind, path.generic_string(), path.generic_string()});
            }
            // After every compiled mount, for this hook only (as the
            // worker's own runtime above): the standard loader path's
            // runtime, from a pure function with its own fixtures.
            for (const auto& mount : runtime_mounts)
                sandbox.mounts.push_back(mount);
            if (sandbox.backend == luban::subos::spec::Backend::Bwrap) {
                command = luban::subos::backend::provider::bwrap_argv(sandbox);
            } else {
                w->view = fs::path(w->scratch).concat(".view");
                fs::create_directory(w->view);
                auto laid = luban::subos::confine::within(sandbox, w->view);
                // What cannot be said as directories is the next back end's to show.
                if (!laid)
                    return launch(declared, package, context, build, hook_logs, readonly_payload, layer_only, runtime_mounts,
                                  "cannot lay out what the hook finds: " + laid.error());
                within = std::move(*laid);
            }
        } else if (sandbox.backend == luban::subos::spec::Backend::Landlock) {
            // The fence the worker puts up before it reads anything
            // (worker_main): it writes its scratch, the devices, its hook
            // logs and what it builds -- an index being built, or this
            // install's payload directory (its parent, which a hook may
            // replace it in; bwrap shows it a copy of that directory) --
            // and nothing else: not the layer below, not a borrowed payload.
            std::vector<fs::path> writable{w->scratch, "/dev"};
            if (build) {
                writable.push_back(package);
            } else if (!readonly_payload && !context.install_dir.empty()) {
                const auto parent = fs::absolute(context.install_dir).lexically_normal().parent_path();
                fs::create_directories(parent);
                writable.push_back(fs::canonical(parent));
            }
            for (const auto& path : hook_logs) {
                if (path.empty())
                    continue;
                if (auto owned = own_log(path); !owned)
                    return std::unexpected(owned.error());
                writable.push_back(path);
            }
            for (const auto directory : {"home", "tmp"})
                fs::create_directories(w->scratch / directory);
            const auto private_home = (w->scratch / "home").generic_string();
            sandbox.env["HOME"] = private_home;
            sandbox.env["TMPDIR"] = (w->scratch / "tmp").generic_string();
            sandbox.env["XDG_CONFIG_HOME"] = private_home + "/.config";
            sandbox.env["XDG_DATA_HOME"] = private_home + "/.local/share";
            sandbox.env["XDG_CACHE_HOME"] = private_home + "/.cache";
            sandbox.env["XDG_STATE_HOME"] = private_home + "/.local/state";
            sandbox.landlock_rw = std::move(writable);
            log::debug("Lua worker: a Landlock write fence (inside a Luban system; pid: the system's)");
        } else {
            // compile() refused all Must dimensions; this is the documented advisory
            // platform path, still an external worker with no in-process fallback.
            log::warn("Lua worker isolation is advisory on {}", capabilities.platform);
        }
        w->backend = std::string(luban::subos::spec::to_string(sandbox.backend));
        w->held = luban::subos::boundary::of(sandbox);
        auto env = luban::subos::backend::provider::process_env(sandbox, inherited);
        env.erase("XLINGS_BROKER_SOCKET");
        env.erase("XLINGS_SUBOS_MODE");
        auto pasta = sandbox.net_nat ? luban::subos::backend::provider::pasta_args(sandbox, luban::subos::door::user_ids())
                                     : std::vector<std::string>{};
        const auto proxy_url = sandbox.net_proxy ? sandbox.proxy_url : std::string{};
        if (within && !sandbox.net_nat && !sandbox.net_proxy) {
            // Held by openkal, in an image and natively alike: no program of the system takes part.
            auto child = luban::subos::worker::Process::launch(command, env, {}, {}, std::move(within));
            if (!child)
                return launch(declared, package, context, build, hook_logs, readonly_payload, layer_only, runtime_mounts, child.error());
            w->process.emplace(std::move(*child));
            return w;
        }
        if constexpr (mcpplibs::os::is_openkal) {
            // An image asks the host door's program to start it; the door holds its unit, its
            // relay and its audits, and hands back the exchange (S2c).
            auto handed = luban::subos::door::confine_start({.argv = command, .within = within, .env = env, .pasta = std::move(pasta),
                                                      .proxy_url = proxy_url, .trace = full_trace,
                                                      .audit_log = w->audit_state->path,
                                                      .audit_required = w->audit_state->required});
            if (!handed && within)
                return launch(declared, package, context, build, hook_logs, readonly_payload, layer_only, runtime_mounts, handed.error());
            if (!handed)
                return std::unexpected(handed.error());
            w->process.emplace(luban::subos::worker::Process::adopt(std::move(handed->first), std::move(handed->second)));
            return w;
        } else {
            auto watch = worker_watch(w->audit_state, std::move(pasta), proxy_url, full_trace);
            if (!watch)
                return std::unexpected(watch.error());
            auto& [network, trace] = *watch;
            if (!network.pasta.empty() && !within) command = luban::subos::session::in_private_network(std::move(command));
            const bool by_openkal = within.has_value();
            auto child = luban::subos::worker::Process::launch(command, env, network, trace, std::move(within));
            if (!child && by_openkal)
                return launch(declared, package, context, build, hook_logs, readonly_payload, layer_only, runtime_mounts, child.error());
            if (!child)
                return std::unexpected(child.error());
            w->process.emplace(std::move(*child));
            return w;
        }
    } catch (const std::exception& e) {
        return std::unexpected("cannot launch Lua worker: " + std::string(e.what()));
    }
}
} // namespace
std::expected<xpkg::Package, std::string> metadata(const fs::path& package,
                                                   const xpkg::LoaderContext& context,
                                                   const std::string& formal_provider) {
    auto p = read_policy();
    if (!p)
        return std::unexpected(p.error());
    const auto layer_required = needs_layer_boundary(formal_provider);
    if (!layer_required)
        return std::unexpected(layer_required.error());
    if (!*p && !*layer_required)
        return xpkg::load_package(package, context);
    const bool layer_only = !*p;
    if (!*p)
        p->emplace(minimum_layer_policy());
    if (*layer_required) {
        (**p).needs["fs"] = luban::subos::policy::Need::Must;
        (**p).needs["pid"] = luban::subos::policy::Need::Must;
    }
    const auto absolute_package = fs::absolute(package);
    // The index whose libs the recipe's top level imports is read there.
    xpkg::ExecutionContext reads;
    reads.pkgindex_dir = context.pkgindex_dir;
    auto w = launch(**p, absolute_package, reads, false, {}, false, layer_only);
    if (!w)
        return std::unexpected(w.error());
    return xpkg::load_package(absolute_package, context,
                              [worker = *w](const xpkg::MetadataInvocation& invocation)
                                  -> std::expected<xpkg::Package, std::string> {
                                  auto answer = worker->call(
                                      {{"operation", "metadata"},
                                       {"package", invocation.package.generic_string()},
                                       {"platform", invocation.context.platform},
                                       {"arch", invocation.context.arch},
                                       {"pkgindex_dir", invocation.context.pkgindex_dir}});
                                  if (!answer)
                                      return std::unexpected(answer.error());
                                  try {
                                      return lua_protocol::package(*answer);
                                  } catch (const std::exception& e) {
                                      return std::unexpected(e.what());
                                  }
                              });
}
std::expected<xpkg::PackageIndex, std::string> build_index(const fs::path& repo,
                                                           const std::string& ns,
                                                           const xpkg::LoaderContext& context,
                                                           const xpkg::BuildOutput& output) {
    auto p = read_policy();
    if (!p)
        return std::unexpected(p.error());
    const auto layer_required = needs_layer_boundary();
    if (!layer_required)
        return std::unexpected(layer_required.error());
    if (!*p && !*layer_required)
        return xpkg::build_index(repo, ns, context, output);
    const bool layer_only = !*p;
    if (!*p)
        p->emplace(minimum_layer_policy());
    if (*layer_required) {
        (**p).needs["fs"] = luban::subos::policy::Need::Must;
        (**p).needs["pid"] = luban::subos::policy::Need::Must;
    }
    xpkg::LoaderBoundaries boundaries;
    boundaries.metadata = [&](const xpkg::MetadataInvocation& invocation) {
        return metadata(invocation.package, invocation.context);
    };
    boundaries.index_build =
        [&](const fs::path& directory,
            const xpkg::BuildOutput& sink) -> std::expected<void, std::string> {
        auto worker = launch(**p, directory, {}, true, {}, false, layer_only);
        if (!worker)
            return std::unexpected(worker.error());
        auto result = (*worker)->call({{"operation", "build_index"},
                                       {"package", directory.generic_string()},
                                       {"platform", context.platform},
                                       {"arch", context.arch}});
        if (!result)
            return std::unexpected(result.error());
        if (sink)
            sink(result->at("output").get<std::string>());
        return {};
    };
    return xpkg::build_index(repo, ns, context, boundaries, output);
}
namespace {
// What of this process's variables an installer changes between two hooks of one worker.
Json changed_variables_() {
    const auto is_path = [](std::string_view name) {
        return std::ranges::equal(name, std::string_view("PATH"), {}, [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
    };
    Json env = Json::object();
    for (const auto& [name, value] : luban::platform::environment())
        if (name.starts_with("XLINGS_BUILDDEP_")) env[name] = value;
        else if (is_path(name)) env["PATH"] = value;
    return env;
}

// The hooks of one package held to what they are for (hook_hold), one start for all of them, at the first that runs:
// a package without hooks starts nothing, and what its top level says is read here as in a home without a boundary.
// Where such a start cannot be held they run in this process, as before, and the record says why.
class Held_ {
public:
    Held_(hook_hold::Hooks hooks, xpkg::ExecutionContext context, std::function<void(std::string_view, luban::subos::boundary::Held)> record)
        : hooks_(std::move(hooks)), context_(std::move(context)), record_(std::move(record)) {
        here_.set_host_ports(host_ports(foreign_home_()));
    }

    std::expected<xpkg::HookResponse, std::string> operator()(const xpkg::HookInvocation& invocation) {
        using enum xpkg::HookAction;
        if (invocation.action == Load) load_ = invocation;
        if (invocation.action == SetLogLevel) level_ = invocation;
        if (invocation.action == Load || (invocation.action == SetLogLevel && !worker_)) return here_.dispatch(invocation);
        if (!asked_) start_();
        if (!worker_) return here_.dispatch(invocation);
        const auto before = hook_hold::added_at_home(hooks_.scratch);
        auto response = there_(invocation);
        if (response && invocation.action == RunHook && invocation.hook == xpkg::HookType::Config) name_what_is_not_kept_(*response, before);
        const auto advice = advice_(invocation);
        if (!response) return hook_hold::refused_write(response.error()).empty() ? response : std::unexpected(response.error() + "\n  " + advice);
        auto& result = response->result;
        if (!result.success && !hook_hold::refused_write(result.error + "\n" + result.output).empty()) result.error += "\n  " + advice;
        for (auto& failure : result.call_failures)
            if (!hook_hold::refused_write(failure.why).empty()) failure.why += "; " + advice;
        return response;
    }

private:
    std::expected<xpkg::HookResponse, std::string> there_(const xpkg::HookInvocation& invocation) {
        std::error_code ec;
        const auto cwd = fs::current_path(ec);
        auto answer = worker_->call({{"operation", "executor"},
                                     {"invocation", lua_protocol::encode(invocation)},
                                     {"environment", changed_variables_()},
                                     {"cwd", (ec ? hooks_.scratch : cwd).generic_string()}});
        if (!answer) return std::unexpected(answer.error());
        try {
            return lua_protocol::response(*answer);
        } catch (const std::exception& error) {
            return std::unexpected(std::string(error.what()));
        }
    }

    void start_() {
        asked_ = true;
        auto started = held_worker_();
        if (started && load_) {
            worker_ = *started;
            for (const auto& first : {load_, level_})
                if (auto told = first ? there_(*first) : xpkg::HookResponse{}; !told) started = std::unexpected(told.error());
        }
        if (started) return record_((*started)->backend, (*started)->held);
        worker_.reset();
        log::debug("the hooks of {} run in this process: {}", load_ ? load_->package.string() : std::string{}, started.error());
        record_("none", luban::subos::boundary::agreed(started.error()));
    }

    std::expected<std::shared_ptr<Worker>, std::string> held_worker_() {
        if (!serves_a_worker_()) return std::unexpected("the program that uses this library does not run the worker of its hooks (libxlings.worker)");
        if (const auto missing = luban::subos::confine::cannot_hold(); !missing.empty()) return std::unexpected(missing);
        try {
            const auto& paths = Config::paths();
            auto w = std::make_shared<Worker>();
            w->audited = false;
            w->effect_context = context_;
            auto made = private_directory_(luban::subos::HomeView{paths.homeDir}, paths.activeSubos);
            if (!made) return std::unexpected(made.error());
            hooks_.scratch = w->scratch = std::move(*made);
            w->view = fs::path(w->scratch).concat(".view");
            fs::create_directory(w->view);
            std::error_code ec;
            fs::create_directories(hooks_.logs, ec);
            auto places = hook_hold::within(hooks_, w->view);
            if (!places) return std::unexpected("cannot lay out what the hooks find: " + places.error());
            const std::vector<std::string> command{luban::platform::get_executable_path().string(), std::string(kWorkerWord)};
            auto child = luban::subos::worker::Process::launch(command, hook_hold::environment(hooks_, luban::platform::environment()), {}, {},
                                                               std::move(*places));
            if (!child) return std::unexpected(child.error());
            w->process.emplace(std::move(*child));
            w->backend = std::string(luban::subos::spec::to_string(luban::subos::spec::Backend::Openkal));
            w->held = {.boundary = luban::subos::boundary::Boundary::Agreed, .by_kernel = {"writes", "programs"}, .otherwise = {}};
            return w;
        } catch (const std::exception& error) {
            return std::unexpected(std::string(error.what()));
        }
    }

    // What is said of a write that was refused: why, and the command that does without the boundary, once.
    std::string advice_(const xpkg::HookInvocation& invocation) const {
        const auto package = xvm::coordinate_from_payload_path(context_.install_dir.generic_string());
        return std::format("the hook writes only what it is for (hook_boundary = held); without that, once: {}=off xlings {} {}", hook_hold::kVariable,
                           invocation.hook == xpkg::HookType::Uninstall ? "remove" : "install", package ? package->canonical() : context_.pkg_name);
    }

    // A config() configures: what it adds to the home directory is meant to be there afterwards, and is not.
    void name_what_is_not_kept_(xpkg::HookResponse& response, const std::set<std::string>& before) {
        for (const auto& name : hook_hold::added_at_home(hooks_.scratch))
            if (!before.contains(name) && !name.starts_with(".cache"))
                response.result.call_failures.push_back({.call = "write", .what = "~/" + name,
                                                         .why = "the home directory of a hook is not kept; a recipe that writes the person's "
                                                                "own states hook_access = { \"user\" }"});
    }

    hook_hold::Hooks hooks_;
    xpkg::ExecutionContext context_;
    std::function<void(std::string_view, luban::subos::boundary::Held)> record_;
    xpkg::HookWorker here_;
    std::optional<xpkg::HookInvocation> load_, level_;
    std::shared_ptr<Worker> worker_;
    bool asked_{false};
};

// What the hooks of `package` ask beyond their own places.
std::vector<std::string> access_of_(const fs::path& package, const xpkg::ExecutionContext& context) {
    const auto target = read_target(context);
    auto loaded = xpkg::load_package(package, {.platform = target.platform, .arch = target.arch, .pkgindex_dir = target.pkgindex_dir});
    return loaded ? loaded->hook_access : std::vector<std::string>{};
}

hook_hold::Hooks hooks_of_(const fs::path& package, const xpkg::ExecutionContext& context, bool person, std::vector<luban::subos::spec::MountOp> runtime) {
    const auto& paths = Config::paths();
    const auto program = luban::platform::get_executable_path().parent_path();
    hook_hold::Hooks hooks{.package = context.install_dir.empty() ? fs::path{} : fs::absolute(context.install_dir).lexically_normal().parent_path(),
                           .scope = context.subos_sysrootdir,
                           .logs = paths.homeDir / "logs" / "hooks",
                           .scratch = {},
                           .finds = {paths.homeDir, package.parent_path(), context.pkgindex_dir, context.xpkg_dir, context.run_dir, context.project_data_dir,
                                     Config::project_dir(), paths.systemLayer, luban::platform::get_home_dir(),
                                     // The entry, and beside its `bin` the image it starts and the door of a package.
                                     program, program.parent_path() / "lib", program.parent_path() / "libexec"},
                           .person = {},
                           .runtime = std::move(runtime)};
    hooks.finds.insert(hooks.finds.end(), context.dependency_store_roots.begin(), context.dependency_store_roots.end());
    if (!context.install_file.empty()) hooks.finds.push_back(context.install_file.parent_path());
    // What is a person's: the home, the directory the command was given in, that of their session, and what they set up
    // in this xlings (a theme of its own is a package's to add).
    if (person) hooks.person = {luban::platform::get_home_dir(), context.run_dir, xlings::utils::get_env_or_default("XDG_RUNTIME_DIR"), paths.homeDir / "config"};
    return hooks;
}
}  // namespace

std::expected<xpkg::PackageExecutor, std::string>
create_executor(const fs::path& package, xpkg::ExecutionContext& context,
                const std::vector<fs::path>& hook_logs, bool readonly_payload, Lent* lent) {
    auto p = policy();
    if (!p)
        return std::unexpected(p.error());
    // How the package's hooks are held is recorded whether they succeed or not (D297).
    const auto recorded = [subject = package.stem().string(), asked = *p ? std::string(luban::subos::policy::to_string((*p)->preset)) : std::string{}](
                              std::string_view backend, luban::subos::boundary::Held held) {
        subos::environment::record({.instance = Config::paths().activeSubos, .kind = "hook", .subject = subject,
                                    .backend = std::string(backend), .asked = asked,
                                    .held = std::move(held), .shell = hook_tools::now().from});
    };
    const auto runtime = hook_runtime_();
    if (lent) lent->runtime_note = hook_runtime_note_(runtime, {});
    // The hooks of a package -- a script a person starts is that person's own -- write what they are for (D334). A
    // policy asks for more than that, and a payload that is another home's is not to be written: both are held below.
    std::function<std::expected<xpkg::PackageExecutor, std::string>(std::vector<luban::subos::spec::MountOp>)> hold;
    if (!*p && !readonly_payload && !context.pkg_name.empty()) {
        const auto held = hook_hold::wanted();
        if (!held) return std::unexpected(held.error());
        const auto access = *held ? access_of_(package, context) : std::vector<std::string>{};
        const bool administrator = std::ranges::contains(access, "system");
        if (*held && !administrator)
            hold = [&, person = std::ranges::contains(access, "user")](std::vector<luban::subos::spec::MountOp> mounts) {
                auto hooks = hooks_of_(package, context, person, std::move(mounts));
                if (lent && !hooks.package.empty())
                    lent->unpack_in = hooks.package / std::format(".unpacked-{}", context.install_dir.filename().string());
                return xpkg::create_executor(fs::absolute(package),
                                             [state = std::make_shared<Held_>(std::move(hooks), context, recorded)](const xpkg::HookInvocation& invocation) {
                                                 return (*state)(invocation);
                                             }, read_target(context));
            };
        // The runtime goes where the root has a place for it; one without it is served by the worker below, which has
        // a root of its own, and where that cannot start (within a system) the hooks are held without the runtime.
        if (hold && hook_hold::has_room_for(runtime.mounts)) return hold(runtime.mounts);
        if (runtime.mounts.empty()) {
            recorded("none", luban::subos::boundary::agreed(administrator ? "the recipe asks for the administrator's rights"
                                                                          : "the person's setting hook_boundary is off"));
            return in_process(package, context);
        }
    }
    // A root without the runtime at its standard path: the hook runs in a
    // worker that has it (#724 §4.1 (b)); where none can start, as before,
    // and a failure says so.
    const bool for_runtime = !*p && !readonly_payload && !runtime.mounts.empty();
    if (!*p && !readonly_payload && !for_runtime) {
        recorded("none", {});
        return in_process(package, context);
    }
    const bool layer_only = !*p;
    if (readonly_payload || for_runtime) {
        if (!*p)
            p->emplace(minimum_layer_policy());
    }
    if (readonly_payload) {
        (**p).needs["fs"] = luban::subos::policy::Need::Must;
        (**p).needs["pid"] = luban::subos::policy::Need::Must;
    }
    const auto absolute_package = fs::absolute(package);
    auto worker =
        launch(**p, absolute_package, context, false, hook_logs, readonly_payload, layer_only, runtime.mounts);
    if (!worker && for_runtime) {
        log::debug("hook runtime: no worker for {} ({}); the hook runs here", package.string(), worker.error());
        if (lent) lent->runtime_note = hook_runtime_note_(runtime, worker.error());
        if (hold) return hold({});
        recorded("none", luban::subos::boundary::agreed(worker.error()));
        return in_process(package, context);
    }
    if (!worker)
        return std::unexpected(worker.error());
    recorded((*worker)->backend, (*worker)->held);
    if (!context.install_file.empty()) {
        const auto private_file = (*worker)->scratch / context.install_file.filename();
        if (auto given = hook_hold::give(context.install_file, private_file); !given)
            return std::unexpected("cannot stage hook archive: " + given.error());
        context.install_file = private_file;
    }
    const auto target = read_target(context);
    return xpkg::create_executor(
        absolute_package,
        [worker = *worker](const xpkg::HookInvocation& original)
            -> std::expected<xpkg::HookResponse, std::string> {
            auto invocation = original;
            if (!invocation.context.hook_log.empty() &&
                !worker->hook_logs.contains(invocation.context.hook_log.lexically_normal()))
                return std::unexpected("hook log was not declared before worker launch");
            if (!worker->readonly_payload && (invocation.action == xpkg::HookAction::RunHook ||
                                              invocation.action == xpkg::HookAction::Elfpatch)) {
                auto refreshed = worker->refresh_payload();
                if (!refreshed)
                    return std::unexpected(refreshed.error());
            }
            auto env = changed_variables_();
            auto cwd = worker->scratch;
            if (invocation.action == xpkg::HookAction::RunHook &&
                invocation.hook == xpkg::HookType::Install &&
                !invocation.context.install_file.empty())
                cwd = invocation.context.install_file.parent_path();
            else if ((invocation.action == xpkg::HookAction::RunHook ||
                      invocation.action == xpkg::HookAction::Elfpatch) &&
                     !invocation.context.install_dir.empty())
                cwd = invocation.context.install_dir;
            else if (invocation.action == xpkg::HookAction::RunScript &&
                     !Config::project_dir().empty())
                cwd = Config::project_dir();
            auto answer = worker->call({{"operation", "executor"},
                                        {"invocation", lua_protocol::encode(invocation)},
                                        {"environment", std::move(env)},
                                        {"cwd", cwd.generic_string()}});
            if (!answer)
                return std::unexpected(answer.error());
            try {
                auto result = lua_protocol::response(*answer);
                const bool publishes =
                    !worker->readonly_payload && (invocation.action == xpkg::HookAction::RunHook ||
                                                  invocation.action == xpkg::HookAction::Elfpatch);
                if (auto safe = worker->validate_effects(result, publishes); !safe) {
                    worker->failure = safe.error();
                    return std::unexpected(safe.error());
                }
                if (invocation.action != xpkg::HookAction::RunScript) {
                    for (const auto field : {"xvm_ops", "install_requests"}) {
                        const auto& current = answer->at(field);
                        if (worker->effects.contains(field)) {
                            const auto& previous = worker->effects.at(field);
                            if (current.size() < previous.size())
                                throw std::runtime_error("hook effect snapshot regressed");
                            for (std::size_t i = 0; i < previous.size(); ++i)
                                if (current.at(i) != previous.at(i))
                                    throw std::runtime_error(
                                        "hook effect snapshot rewrote an applied operation");
                        }
                        worker->effects[field] = current;
                    }
                }
                if (publishes) {
                    auto published = worker->publish_payload();
                    if (!published)
                        return std::unexpected("cannot publish hook payload: " + published.error());
                }
                if (auto safe = worker->validate_effects(result); !safe) {
                    worker->failure = safe.error();
                    return std::unexpected(safe.error());
                }
                return result;
            } catch (const std::exception& e) {
                worker->failure = e.what();
                return std::unexpected(e.what());
            }
        },
        target);
}

void fetching_into(std::optional<std::filesystem::path> store) {
    fetch_store_() = std::move(store);
}
std::optional<std::string> take_refused_command() {
    return std::exchange(refused_command_(), std::nullopt);
}
bool claims_worker(int argc, char* argv[]) {
    serves_a_worker_() = true;
    return argc >= 2 && argv[1] != nullptr && std::string_view(argv[1]) == kWorkerWord;
}
int worker_main(int argc, char* argv[]) {
    const bool trace = argc == 3 && std::string_view(argv[2]) == luban::subos::worker::kTraceFlag;
    if (argc != 2 && !trace)
        return 125;
    // Its starter (luban.subos.confine) lets it go on and hands it its exchange.
    auto arrived = luban::subos::worker::arrive();
    if (!arrived)
        return 125;
    auto& channel = *arrived;
    // net=proxy: the loopback gateway, here, in the namespace bwrap made, for the worker's whole
    // life -- a thread started before the trace below, so the filter (which binds the thread that
    // puts it up and those it starts after) does not see the gateway's own handoffs.
    if (channel.bridge) {
        if (!luban::platform::on_linux()) return 125;
        if constexpr (!mcpplibs::os::is_openkal)
            (void)luban::platform::network::enable_loopback();
        auto listener = mcpplibs::os::net::loopback_listener::listen(luban::subos::network::GATEWAY_PORT);
        if (!listener) return 125;
        auto bridge = std::make_shared<mcpplibs::os::channel::endpoint>(std::move(*channel.bridge));
        std::thread([bridge, listener = std::move(*listener)]() mutable {
            for (;;) {
                auto client = listener.accept();
                if (!client) return;
                auto adopted = mcpplibs::os::channel::endpoint::adopt(client->link());
                const auto word = mcpplibs::os::channel::detail::stream_of(adopted);
                if (!word) continue;
                auto view = mcpplibs::os::channel::stream::view(word);
                const mcpplibs::os::channel::stream* const one = &view;
                if (!bridge->send("proxy-client", {}, std::span{&one, 1})) return;
            }
        }).detach();
    }
    // A Landlock worker (launch, inside a Luban system) fences its writes
    // before it reads a request; a fence that cannot be put up ends it.
    if (const auto env = luban::platform::environment();
        env.contains(std::string(luban::subos::session::kLandlockRwEnv))) {
        const auto rw = env.find(std::string(luban::subos::session::kLandlockRwEnv));
        std::vector<fs::path> paths;
        std::istringstream in{rw->second};
        for (std::string line; std::getline(in, line);)
            if (!line.empty())
                paths.emplace_back(line);
        xlings::utils::unset_env(std::string(luban::subos::session::kLandlockRwEnv));
        if (!luban::platform::landlock::restrict_writes(paths, true))
            return 125;
    }
    if (trace && !luban::subos::worker::install_trace(channel.channel))
        return 125;
    const auto download_of_the_host = [&](const std::vector<xpkg::Download>& files) -> std::expected<std::vector<fs::path>, std::string> {
        auto asked = Json::array();
        for (const auto& file : files) asked.push_back({{"url", file.url}, {"mirrors", file.mirrors}, {"sha256", file.sha256}});
        if (!luban::subos::worker::send(channel, Json{{kAsksForFiles, std::move(asked)}}.dump())) return std::unexpected("the installer is gone");
        const auto told = luban::subos::worker::receive(channel);
        const auto answer = told ? Json::parse(*told, nullptr, false) : Json{};
        if (!answer.is_object() || !answer.contains("paths"))
            return std::unexpected(answer.is_object() ? answer.value("error", std::string("no answer")) : std::string("the installer is gone"));
        return answer["paths"].get<std::vector<std::string>>() | std::ranges::to<std::vector<fs::path>>();
    };
    const auto ports_here = [&](const std::optional<ForeignHome>& foreign) {
        auto ports = host_ports(foreign);
        ports.download = download_of_the_host;
        return ports;
    };
    xpkg::HookWorker worker;
    worker.set_host_ports(ports_here(std::nullopt));
    std::error_code unknown;
    const auto own = fs::current_path(unknown);
    while (true) {
        auto input = luban::subos::worker::receive(channel);
        if (!input)
            break;
        Json answer = {{"protocol", xpkg::kHookBoundaryProtocol}, {"ok", false}};
        std::optional<luban::subos::worker::OutputCapture> capture;
        try {
            auto request = Json::parse(*input);
            if (request.at("protocol").get<int>() != xpkg::kHookBoundaryProtocol)
                throw std::runtime_error("unsupported Lua worker protocol");
            if (const auto foreign = request.find("foreign"); foreign != request.end()) {
                ForeignHome home{foreign->at("why").get<std::string>(), {}};
                for (const auto& root : foreign->at("roots")) home.roots.emplace_back(root.get<std::string>());
                worker.set_host_ports(ports_here(std::move(home)));
            }
            const auto operation = request.at("operation").get<std::string>();
            const bool capture_output = operation != "executor" ||
                                        request.at("invocation").at("action") == "load" ||
                                        request.at("invocation").at("action") == "set_log_level";
            if (capture_output)
                capture.emplace(fs::path(request.at("capture_log").get<std::string>()));
            if (operation == "metadata") {
                auto result =
                    xpkg::load_package(request.at("package").get<std::string>(),
                                       {.platform = request.at("platform").get<std::string>(),
                                        .arch = request.at("arch").get<std::string>(),
                                        .pkgindex_dir = request.value("pkgindex_dir", std::string{})});
                if (!result)
                    throw std::runtime_error(result.error());
                answer["value"] = lua_protocol::encode(*result);
            } else if (operation == "build_index") {
                std::string output;
                auto result = xpkg::build_index(request.at("package").get<std::string>(), {},
                                                [&](std::string_view text) { output += text; });
                if (!result)
                    throw std::runtime_error(result.error());
                answer["value"] = {{"output", std::move(output)}};
            } else if (operation == "executor") {
                const auto& environment = request.at("environment");
                for (auto it = environment.begin(); it != environment.end(); ++it) {
                    const auto& name = it.key();
                    if (name != "PATH" && !name.starts_with("XLINGS_BUILDDEP_"))
                        throw std::runtime_error("invalid worker environment update");
                    xlings::utils::set_env(name, it.value().get<std::string>());
                }
                // A hook stands where the command was given. One that is held reaches no directory that is another
                // account's alone (`sudo xlings install --system` in a person's home): it stands in its own then.
                std::error_code closed;
                fs::current_path(request.at("cwd").get<std::string>(), closed);
                if (closed) fs::current_path(own);
                auto result = worker.dispatch(lua_protocol::invocation(request.at("invocation")));
                if (!result)
                    throw std::runtime_error(result.error());
                answer["value"] = lua_protocol::encode(*result);
            } else
                throw std::runtime_error("unknown Lua worker operation");
            if (auto refused = take_refused_command()) answer["refused"] = std::move(*refused);
            answer["ok"] = true;
        } catch (const std::exception& e) {
            answer["error"] = e.what();
        }
        capture.reset();
        if (!luban::subos::worker::send(channel, answer.dump()))
            break;
    }
    return 0;
}
} // namespace xlings::xim::lua_boundary
