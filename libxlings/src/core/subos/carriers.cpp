// Where a SubOS runs (its carrier, design part 3 §5), and the listing of SubOS:
module xlings.core.subos;

import luban.subos.roles;
import xlings.core.subos.root;
import std;
import xlings.core.subos.environment;
import luban.subos.boundary;
import xlings.core.owner_commands;
import xlings.core.config;
import xlings.core.view.declaration;
import xlings.core.home_config;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import luban.subos.tools;
import luban.subos.ports;
import xlings.runtime;
import xlings.core.utils;
import xlings.core.xself;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xim.commands;
import xlings.subos.gpu;
import xlings.subos.graphics;
import xlings.core.subos.sandbox;
import luban.subos.manifest;
import xlings.cli.spec;
import xlings.i18n;
import xlings.core.confirm;
import xlings.core.destructive_log;
import xlings.subos.userdata;
import luban.subos.carrier;
import luban.subos.carrier.wsl2;
import xlings.core.subos.carrier_image;
import luban.subos.caps;
import luban.subos.model;
import xlings.core.subos.ports;
import luban.subos.session;
import luban.subos.policy;
import luban.subos.policy_store;
import luban.subos.broker;
import luban.journal;
import xlings.core.home;
import xlings.core.home.domain_producer;
import xlings.core.home.domain_producer_source;
import luban.sha.sha256;
import xlings.core.version_order;

namespace xlings::subos {

// ── carriers (design part 3 §5) ──────────────────────────────────────
//
// Where a SubOS runs is recorded beside its kind, in config/subos/<n>/
// instance.json: `carrier` (local | wsl2 | vz) and `abi` (native | linux).
// Absent means local and native -- every SubOS made before part 3. A reader
// that knows only `kind` ignores both.


// Absent is local/native; present and unreadable is an error -- a SubOS whose
// record cannot be read might run elsewhere, and acting on it here could
// remove its name while its content lives on (could not read is not empty).
std::expected<CarrierBinding_, std::string> carrier_of_(const std::string& name) {
    CarrierBinding_ b;
    const auto file = home_view().instance_file(name);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        if (ec) return std::unexpected(file.string() + ": " + ec.message());
        return b;
    }
    const auto text = luban::platform::read_file(file);
    auto j = text ? nlohmann::json::parse(*text, nullptr, false) : nlohmann::json(nlohmann::json::value_t::discarded);
    if (!j.is_object()) return std::unexpected(file.string() + ": unreadable; where this SubOS runs is not known");
    if (auto it = j.find("carrier"); it != j.end() && it->is_string()) b.carrier = it->get<std::string>();
    if (auto it = j.find("abi"); it != j.end() && it->is_string()) b.abi = it->get<std::string>();
    return b;
}

std::expected<void, std::string> record_carrier_(const std::string& name, const CarrierBinding_& b) {
    const auto file = home_view().instance_file(name);
    nlohmann::json j = nlohmann::json::object();
    if (std::ifstream in(file); in) {
        j = nlohmann::json::parse(in, nullptr, false);
        if (!j.is_object()) return std::unexpected(file.string() + ": not a JSON object; nothing recorded");
    }
    j["carrier"] = b.carrier;
    j["abi"] = b.abi;
    try {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        luban::platform::write_file_atomic(file.string(), j.dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(file.string() + ": " + e.what());
    }
    return {};
}

luban::subos::carrier::Probe probe_carrier_(std::string_view name) {
    if (const auto* c = luban::subos::carrier::find(name)) return c->probe(home_view());
    return luban::subos::carrier::Probe{.supported = false,
                          .reason = std::format("the {} carrier is not in this build", name),
                          .route = "xlings self update"};
}

namespace {

// A hook's log the guest named ("full log: /xlings/logs/hooks/..."), fetched
// into this home: the user never enters the host machine, so the file an
// error points at is on this computer (#724 §4.2). Only under the guest
// home's logs/. Its local path, or nothing when it could not be read.
std::optional<fs::path> fetch_guest_log_(const luban::subos::carrier::Endpoint& at, std::string_view guestPath) {
    const fs::path guest(guestPath);
    const auto guestLogs = fs::path(at.xlings).parent_path().parent_path() / "logs";
    const auto relative = guest.lexically_normal().lexically_relative(guestLogs);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") return std::nullopt;
    std::vector<std::string> argv = at.launcher;
    argv.insert(argv.end(), {"/bin/busybox", "cat", guest.generic_string()});
    std::string bytes;
    if (luban::platform::stream::run(argv, [&](std::string_view stream, std::string_view chunk) {
            if (stream == "stdout") bytes.append(chunk);
        }) != 0)
        return std::nullopt;
    const auto local = Config::paths().homeDir / "logs" / "carriers" / at.carrier / relative;
    std::error_code ec;
    fs::create_directories(local.parent_path(), ec);
    try {
        luban::platform::write_file_atomic(local.string(), bytes);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return local;
}

// What the guest said, as said here: each "full log: <guest path>" names the
// fetched copy, or says where the file is when it could not be fetched.
void localize_guest_paths_(const luban::subos::carrier::Endpoint& at, std::string& text) {
    static constexpr std::string_view kFullLog = "full log: ";
    for (std::size_t at_ = text.find(kFullLog); at_ != std::string::npos; at_ = text.find(kFullLog, at_)) {
        const auto start = at_ + kFullLog.size();
        auto end = text.find_first_of("\r\n", start);
        if (end == std::string::npos) end = text.size();
        const auto guest = text.substr(start, end - start);
        std::string replaced;
        if (auto local = fetch_guest_log_(at, guest)) replaced = local->string();
        else replaced = guest + " (in the Luban host machine)";
        text.replace(start, end - start, replaced);
        at_ = start + replaced.size();
    }
}

}  // namespace

// The SubOS is somewhere else: its own xlings answers this command there,
// and its exit code is ours. At a terminal, with this terminal attached;
// asked through the interface (luban, an agent), as `interface
// subos_command` with its events relayed -- the private domain's rule, so a
// failure there reaches the caller with what the guest said (#724 §4.2).
int forward_to_carrier_(const CarrierBinding_& b, std::vector<std::string> args, EventStream& stream) {
    const auto* c = luban::subos::carrier::find(b.carrier);
    const auto probed = probe_carrier_(b.carrier);
    if (!c || !probed.supported) {
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound,
                               .message = std::format("this SubOS runs on the {} carrier: {}", b.carrier, probed.reason),
                               .recoverable = true, .hint = probed.route});
        return 125;
    }
    subos_carrier::install();
    auto at = c->ensure(home_view());
    if (!at) {
        stream.emit(ErrorEvent{.code = ErrorCode::Internal, .message = at.error(), .recoverable = true});
        return 125;
    }
    if (args.size() > 2 && args[0] == "subos" && std::ranges::contains(std::array<std::string_view, 3>{"exec", "use", "start"}, args[1]))
        environment::record({.instance = args[2], .kind = args[1] == "start" ? "session" : "command", .backend = b.carrier,
                             .held = luban::subos::boundary::separate()});
    std::map<std::string, std::string> env;
    for (const auto* k : {"XLINGS_AGENT_MODE", "XLINGS_NON_INTERACTIVE", "XLINGS_TRACE", "XLINGS_TRACE_ID", "XLINGS_ACTOR", "XLINGS_OPS_PARENT", "NO_COLOR", "TERM", "LANG"})
        if (const char* v = std::getenv(k)) env[k] = v;
    // The commands that hand over the terminal (the private domain's own
    // exceptions, root_cmd.cpp).
    static const std::set<std::string_view> kTerminal{"exec", "use", "start", "log", "__broker-serve"};
    if (!stream.structured() || args.size() < 2 || args[0] != "subos" || kTerminal.contains(args[1]))
        return luban::subos::carrier::terminal(*at, args, env);
    nlohmann::json words = nlohmann::json::array();
    bool yes = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "-y" || args[i] == "--yes") { yes = true; continue; }
        words.push_back(args[i]);
    }
    nlohmann::json call{{"argv", std::move(words)}};
    if (yes) call["yes"] = true;
    int answered = -1;
    bool said = false;
    std::string diagnostics;
    const int rc = luban::subos::carrier::relay(*at, "subos_command", call, env,
        [&](std::string_view line) {
            relay_line_(line, stream, answered, nullptr, [&](ErrorEvent& e) {
                said = true;
                localize_guest_paths_(*at, e.message);
                localize_guest_paths_(*at, e.hint);
            });
        },
        &diagnostics);
    if (!diagnostics.empty()) {
        // Not events: kept here, for the failure that has nothing better.
        const auto log = Config::paths().homeDir / "logs" / "carriers" / at->carrier / "stderr.log";
        std::error_code ec;
        fs::create_directories(log.parent_path(), ec);
        std::ofstream(log, std::ios::app) << diagnostics;
    }
    if (answered > 0 && !said) {
        // The guest failed and said nothing on the stream: what it wrote
        // elsewhere is in the carrier's log, named here.
        const auto log = Config::paths().homeDir / "logs" / "carriers" / at->carrier / "stderr.log";
        stream.emit(ErrorEvent{.code = ErrorCode::Internal,
                               .message = std::format("the {} host machine failed (exit {}) without saying why",
                                                      b.carrier, answered),
                               .recoverable = true,
                               .hint = diagnostics.empty() ? owner::command("status")
                                                           : std::format("its output: {}", log.string())});
    }
    if (answered >= 0) return answered;
    if (!said) {
        std::string tail = diagnostics;
        if (tail.size() > 2000) tail = "..." + tail.substr(tail.size() - 2000);
        stream.emit(ErrorEvent{.code = ErrorCode::Internal,
                               .message = std::format("the {} host machine answered no result (exit {}){}{}", b.carrier,
                                                      rc, tail.empty() ? "" : ": ", tail),
                               .recoverable = true, .hint = owner::command("status")});
    }
    return rc == 0 ? 1 : rc;
}

int run_list_(EventStream& stream, bool listAll) {
    auto all = candidate_view().candidates;
    std::vector<std::tuple<std::string, std::string, int, int, bool>> entries;
    // Inside a root, its domain's other systems are not here: their trees
    // are not in this namespace, and what is not here is not listed.
    const bool insideRoot = !utils::get_env_or_default("XLINGS_ROOT_INSTANCE").empty();
    for (auto& s : all) {
        std::error_code ec;
        if (insideRoot && !fs::is_directory(s.dir, ec)) continue;
        entries.emplace_back(s.name, s.dir.string(), s.commandCount,
                             s.packageCount, s.isActive);
    }
    nlohmann::json entriesJson = nlohmann::json::array();
    for (auto& [n, d, commands, packages, active] : entries) {
        const auto declared_kind = subos_root::read_kind(Config::paths().homeDir, n);
        const auto declared_role = subos_root::read_role(Config::paths().homeDir, n);
        if (!declared_kind || !declared_role) {
            stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput,
                .message = !declared_kind ? declared_kind.error() : declared_role.error(),
                .recoverable = false });
            return 1;
        }
        const auto role = *declared_role;
        const auto where = carrier_of_(n).value_or(CarrierBinding_{"unknown", "unknown"});
        entriesJson.push_back({{"name", n}, {"dir", d},
                               {"commands", commands},
                               {"packages", packages},
                               {"active", active},
                               {"kind", std::string(luban::subos::roles::to_string(*declared_kind))},
                               {"host", role.host}, {"boot_entry", role.boot_entry},
                               {"carrier", where.carrier}, {"abi", where.abi},
                               {"view", role.host ? "machine"
                                        : *declared_kind == luban::subos::roles::Kind::Rootfs ? "root" : "overlay"}});
    }
    nlohmann::json payload;
    payload["entries"] = std::move(entriesJson);
    // Each layer lists itself and what is below it (part 3 §3.2): a Luban
    // system that is not the one you are in is luban's, said in one line
    // unless --all. Every entry stays in the data.
    payload["all"] = listAll;
    if (!insideRoot) payload["systems"] = environment::systems_kept(Config::paths().homeDir);
    // The SubOSes of the project this directory is in: its default and the variants beside it (D123).
    if (Config::has_project_config()) {
        nlohmann::json variants = nlohmann::json::array();
        for (const auto& name : view::variants(Config::project_dir()))
            variants.push_back({{"name", name}, {"file", view::declaration_file(Config::project_dir(), name).filename().string()},
                                {"active", Config::project_variant() == name}});
        const auto stated = Config::project_name();
        payload["project"] = {{"name", Config::project_variant().empty() && !stated.empty() ? stated : Config::project_dir().filename().string()},
                              {"default", view::declaration_file(Config::project_dir()).filename().string()},
                              {"default_active", Config::project_variant().empty()}, {"variants", std::move(variants)}};
    }
    stream.emit(DataEvent{"subos_list", payload.dump()});
    return 0;
}

int list(EventStream& stream) { return run_list_(stream); }

// The graphics section of `xlings subos info`.
//
// This is the ONLY channel the wiring verdict has. It was designed as the
// second one: the graphics recipe logs a warning for every vendor it finds
// broken, and that seemed sufficient. Measured on a real install — the config
// hook's log does not surface on the success path at all, not the new
// warnings and not the stack's own long-standing "GL renders on the GPU"
// banner. A user whose NVIDIA vendor cannot load is told nothing, anywhere,
// unless they run this command.
//
// Empty when the subos has no GL dispatch, so `subos info` is unchanged for
// every subos that does no graphics — which is most of them.
nlohmann::json graphics_fields_(const fs::path& subosDir) {
    namespace gfx = xlings::subos::graphics;
    auto w = gfx::read_graphics_wiring(subosDir);
    nlohmann::json out = nlohmann::json::array();
    if (!w.has_dispatch()) return out;

    auto row = [&](std::string label, std::string value, bool alert) {
        out.push_back({{"label", std::move(label)}, {"value", std::move(value)},
                       {"highlight", false}, {"alert", alert}});
    };

    row("GL dispatch", w.dispatchDir.string(), false);

    switch (w.status) {
    case gfx::WiringStatus::NoVendors:
        // The failure this whole mechanism exists to remove, and the one case
        // that needs no record to detect: glvnd with nothing to dispatch to
        // falls back to software rendering and reports success.
        row("vendors",
            "NONE REGISTERED — every GL program in this subos falls back to "
            "software rendering. Run 'xlings install graphics' to wire it.",
            true);
        return out;
    case gfx::WiringStatus::Unrecorded:
        row("vendors",
            std::to_string(w.vendorFiles) + " registered, but this stack was "
            "wired before xlings recorded whether they load. Re-run "
            "'xlings install graphics' to check them.",
            true);
        return out;
    default:
        break;
    }

    // The one part of this stack we do not own is the host's NVIDIA driver,
    // and it moves: a distribution update replaces it, the versioned SONAMEs
    // our payload links to change, and the wiring below describes a driver
    // that is no longer there. The detector already existed and worked
    // (`xlings-gl-doctor`); what it lacked was a way to reach the user without
    // being remembered. Reported before the per-vendor rows because when it
    // fires, every row under it is about the old driver.
    if (auto d = gfx::read_driver_stamp(w.dispatchDir / "lib" /
                                        std::string(gfx::kVendorSubdir));
        d.drifted()) {
        row("host driver",
            "CHANGED — this stack was wired for " + d.builtFor +
            " and the host is now running " + d.hostNow +
            ". Re-run 'xlings install graphics'; until then the states below "
            "describe a driver that is no longer loaded.",
            true);
    }

    if (w.dispatchMismatch) {
        // The record describes libraries nobody in this subos will load.
        // Reporting their states as this subos's would be a confident wrong
        // answer, so say that first and keep the states clearly attributed.
        row("stale wiring",
            "recorded against " + w.recordedDispatch + ", which is not the "
            "dispatch this subos loads. The states below may describe a "
            "different stack — re-run 'xlings install graphics'.",
            true);
    }

    for (const auto& v : w.vendors) {
        auto lbl = gfx::label_for(v.soname);
        auto label = lbl ? lbl->vendor + " " + lbl->api : v.soname;
        // `needs-transitive-consumer` is marked too: it is not a failure for
        // installed programs, but it IS the answer to "why does the GL app I
        // just compiled render in software", and that question is why someone
        // reads this panel.
        row(std::move(label), gfx::describe(v),
            v.stale || v.is_broken() || v.needs_transitive_consumer());
    }
    return out;
}

}  // namespace xlings::subos
