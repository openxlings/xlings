// The spec compiler and its providers (C8): Policy + HomeView + Caps ->
// SandboxSpec -> argv. Pure data, so isolation is checked here without a
// sandbox. The Legacy goldens are the argv the sandbox code produced before
// the compiler existed, byte for byte: introducing the compiler changes no
// behaviour, and every later change to a default shows up as a diff here.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.caps;
import luban.subos.spec;
import luban.subos.backend.provider;
import luban.subos.backend;
import luban.subos.backend.gates;
import luban.subos.session;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace sp = luban::subos::spec;
namespace pv = luban::subos::backend::provider;
namespace pol = luban::subos::policy;
namespace caps = luban::subos::caps;
namespace gates = luban::subos::backend::gates;
using luban::subos::HomeView;
using V = std::vector<std::string>;

namespace {

const HomeView kHome{ .home = "/h" };

luban::subos::caps::Caps linux_caps(bool bwrap_ok = true, bool proot = true) {
    luban::subos::caps::Caps c;
    c.platform = "linux";
    c.bwrap = luban::subos::caps::Backend{ .name = "bwrap", .bin = "/h/data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap",
                             .source = "payload", .usable = bwrap_ok,
                             .probe_output = bwrap_ok ? "" : "setting up uid map: Permission denied" };
    if (proot) c.proot = luban::subos::caps::Backend{ .name = "proot", .bin = "/h/data/xpkgs/xim-x-proot/5.4.0/bin/proot",
                                        .source = "payload", .usable = true };
    c.userns = bwrap_ok;
    return c;
}

// A host with every userland path but no GPU.
sp::Request request(V argv = {}) {
    return sp::Request{
        .instance = "box",
        .instance_dir = "/h/subos/box",
        .user = "u",
        .argv = std::move(argv),
        .shell = "/bin/bash",
        .host_exists = [](std::string_view p) {
            return !p.starts_with("/dev/nvidia") && p != "/dev/dri" && p != "/dev/dxg"
                && p != "/etc/pki" && p != "/lib32" && p != "/libx32";
        },
        // A merged /usr: /bin, /sbin and /lib* are links into it.
        .host_resolve = [](std::string_view p) {
            for (const auto* top : {"/bin", "/sbin", "/lib", "/lib64"})
                if (p == top) return "/usr" + std::string(p);
            return std::string(p);
        },
    };
}

const V kLegacyBinds{
    "--ro-bind", "/usr", "/usr",
    "--ro-bind", "/usr/bin", "/bin",
    "--ro-bind", "/usr/sbin", "/sbin",
    "--ro-bind", "/usr/lib", "/lib",
    "--ro-bind", "/usr/lib64", "/lib64",
    "--ro-bind", "/etc/resolv.conf", "/etc/resolv.conf",
    "--ro-bind", "/etc/ld.so.cache", "/etc/ld.so.cache",
    "--ro-bind", "/etc/ssl", "/etc/ssl",
    "--ro-bind", "/etc/alternatives", "/etc/alternatives",
    "--ro-bind", "/etc/localtime", "/etc/localtime",
};

V concat(std::initializer_list<V> parts) {
    V out;
    for (auto& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

}  // namespace

UTest SubosSpec__LegacyBwrapArgvIsTheOldOnePlusTheS0Fixes{"SubosSpec.LegacyBwrapArgvIsTheOldOnePlusTheS0Fixes", tag{"area:subos"}, clause{"ISO-SPEC-GOLDEN"}, clause{"COMPAT-UNDECLARED"}, [] {
    auto spec = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), request({"/bin/bash", "-c", "true"}));
    expect(fatal(static_cast<bool>(spec.has_value())));
    expect(eq(spec->backend, sp::Backend::Bwrap));
    auto expected = concat({
        {"/h/data/xpkgs/xim-x-bwrap/0.11.2/bin/bwrap",
         "--unshare-pid", "--unshare-ipc", "--unshare-uts", "--die-with-parent", "--new-session",
         "--dev", "/dev", "--proc", "/proc"},
        kLegacyBinds,
        {"--bind", "/h/subos/box/home", "/home",
         "--bind", "/h/subos/box/tmp", "/tmp",
         // S0 (#640 F1, F6): the home read-only, only this instance writable,
         // other instances, the audit, sockets and host facts covered.
         "--ro-bind", "/h", "/h",
         "--tmpfs", "/h/subos",
         "--bind", "/h/subos/box", "/h/subos/box",
         // Other instances' config (policy, persona, record) out of sight;
         // its own read-only.
         "--tmpfs", "/h/config/subos",
         "--ro-bind", "/h/config/subos/box", "/h/config/subos/box",
         "--tmpfs", "/h/logs",
         "--tmpfs", "/h/run",
         "--tmpfs", "/h/state",
         "--bind", "/h/subos/box/etc/passwd", "/etc/passwd",
         "--bind", "/h/subos/box/etc/group", "/etc/group",
         "--bind", "/h/subos/box/etc/hosts", "/etc/hosts",
         "--bind", "/h/subos/box/etc/nsswitch.conf", "/etc/nsswitch.conf",
         "--chdir", "/home/u", "--", "/bin/bash", "-c", "true"},
    });
    expect(eq(pv::bwrap_argv(*spec), expected));
    expect(static_cast<bool>(spec->clear_env));       // S0: an allow-list, not inheritance
    expect(eq(spec->env.at("HOME"), "/home/u"));
    expect(eq(spec->env.at("PATH"), "/home/u/.xlings/subos/current/bin:/h/subos/box/bin:/h/bin:/usr/local/bin:/usr/bin:/bin:/run/xlings"));
    expect(eq(spec->env.at("XLINGS_SUBOS_MODE"), "sandbox"));
}};

UTest SubosSpec__LegacyInteractiveShellGetsDashIOnlyOnATerminal{"SubosSpec.LegacyInteractiveShellGetsDashIOnlyOnATerminal", tag{"area:subos"}, clause{"ISO-SPEC-GOLDEN"}, [] {
    auto r = request();
    r.interactive = true;
    auto spec = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), r);
    expect(fatal(static_cast<bool>(spec.has_value())));
    expect(eq(spec->argv, (V{"/bin/bash", "-i"})));
    // Interactive or not, the same sandbox (a terminal joins it as a peer):
    // a new session and the terminal-injection filter, which session-init puts
    // up itself (no descriptor handed to bwrap); job control is the terminal
    // the session makes for the command.
    expect(static_cast<bool>(spec->new_session));
    expect(static_cast<bool>(spec->block_tiocsti));
    auto a = pv::bwrap_argv(*spec);
    expect(eq(std::ranges::find(a, std::string("--seccomp")), a.end()));
    expect(eq(pv::process_env(*spec, {}).at(std::string(luban::subos::session::kBlockInjectionEnv)), std::string("1")));
    r.interactive = false;
    auto script = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), r);
    expect(eq(script->argv, (V{"/bin/bash"})));
    expect(static_cast<bool>(script->new_session));
    expect(static_cast<bool>(script->block_tiocsti));
}};

UTest SubosSpec__LegacyTmpfsAndImageStorage{"SubosSpec.LegacyTmpfsAndImageStorage", tag{"area:subos"}, clause{"ISO-SPEC-GOLDEN"}, [] {
    auto r = request({"/bin/bash", "-c", "true"});
    r.storage = sp::Storage::Tmpfs;
    auto t = pv::bwrap_argv(*luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), r));
    const V tail{"--tmpfs", "/home/u", "--tmpfs", "/tmp",
                 "--chdir", "/home/u", "--", "/bin/bash", "-c", "true"};
    expect(fatal(ge(t.size(), tail.size())));
    expect(eq(V(t.end() - static_cast<long>(tail.size()), t.end()), tail));
    expect(eq(std::ranges::find(t, "/h/subos/box/home"), t.end()))
        << "tmpfs storage must not bind the shared home";

    r.storage = sp::Storage::Image;
    r.image_mountpoint = "/h/subos/box/.mountpoint";
    auto i = pv::bwrap_argv(*luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), r));
    expect(ne(std::ranges::search(i, V{"--bind", "/h/subos/box/.mountpoint", "/home"}).begin(), i.end()));
    expect(ne(std::ranges::search(i, V{"--tmpfs", "/tmp"}).begin(), i.end()));
}};

UTest SubosSpec__LegacyProotArgvIsUnchanged{"SubosSpec.LegacyProotArgvIsUnchanged", tag{"area:subos"}, clause{"ISO-SPEC-GOLDEN"}, [] {
    auto spec = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(/*bwrap_ok=*/false),
                            request({"/bin/bash", "-c", "true"}));
    expect(fatal(static_cast<bool>(spec.has_value())));
    expect(eq(spec->backend, sp::Backend::Proot));
    V expected{"/h/data/xpkgs/xim-x-proot/5.4.0/bin/proot", "-r", "/h/subos/box/sandbox-root",
               "--bind=/proc:/proc", "--bind=/sys:/sys", "--bind=/dev:/dev",
               "--bind=/usr:/usr", "--bind=/usr/bin:/bin", "--bind=/usr/sbin:/sbin", "--bind=/usr/lib:/lib",
               "--bind=/usr/lib64:/lib64", "--bind=/etc/resolv.conf:/etc/resolv.conf",
               "--bind=/etc/ld.so.cache:/etc/ld.so.cache", "--bind=/etc/ssl:/etc/ssl",
               "--bind=/etc/alternatives:/etc/alternatives", "--bind=/etc/localtime:/etc/localtime",
               "--bind=/h/subos/box/home:/home", "--bind=/h/subos/box/tmp:/tmp", "--bind=/h:/h",
               "--bind=/h/subos/box/etc/passwd:/etc/passwd", "--bind=/h/subos/box/etc/group:/etc/group",
               "--bind=/h/subos/box/etc/hosts:/etc/hosts",
               "--bind=/h/subos/box/etc/nsswitch.conf:/etc/nsswitch.conf",
               "--cwd=/home/u", "/bin/bash", "-c", "true"};
    expect(eq(pv::proot_argv(*spec), expected));
    expect(eq(spec->env.at("PROOT_NO_SECCOMP"), "1"));
}};

UTest SubosSpec__BackendRefusalsSayWhatIsMissingAndHowToFixIt{"SubosSpec.BackendRefusalsSayWhatIsMissingAndHowToFixIt", tag{"area:subos"}, clause{"ISO-MUST-SHOULD"}, [] {
    luban::subos::caps::Caps none;
    none.platform = "linux";
    auto r = luban::subos::backend::compile(pol::legacy(), kHome, none, request());
    expect(fatal(!static_cast<bool>(r.has_value())));
    expect(eq(r.error().missing.front().dimension, "backend"));
    expect(eq(r.error().missing.front().need, pol::Need::Must));

    auto req = request();
    req.preferred = sp::Backend::Bwrap;
    auto b = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(/*bwrap_ok=*/false), req);
    expect(fatal(!static_cast<bool>(b.has_value())));
    expect(ne(b.error().missing.front().reason.find("uid map"), std::string::npos))
        << "the probe's own words, not a guess";

    auto tmpfs = request();
    tmpfs.storage = sp::Storage::Tmpfs;
    auto t = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(/*bwrap_ok=*/false), tmpfs);
    expect(fatal(!static_cast<bool>(t.has_value())));
    expect(eq(t.error().missing.front().dimension, "storage"));
}};

UTest SubosSpec__GpuGrantBindsOnlyTheDevicesTheHostDoorGives{"SubosSpec.GpuGrantBindsOnlyTheDevicesTheHostDoorGives", tag{"area:subos"}, clause{"ISO-GRANTS"}, clause{"ISO-GPU-DOOR"}, [] {
    auto r = request();
    r.grants.insert("gpu");
    r.gpu_nodes = {"/dev/nvidiactl", "/dev/dri"};   // the door's answer (`devices gpu`)
    r.gpu_views = {"/sys"};
    auto a = pv::bwrap_argv(*luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), r));
    expect(ne(std::ranges::search(a, V{"--dev-bind", "/dev/nvidiactl", "/dev/nvidiactl"}).begin(), a.end()));
    expect(ne(std::ranges::search(a, V{"--dev-bind", "/dev/dri", "/dev/dri"}).begin(), a.end()));
    expect(eq(std::ranges::search(a, V{"--dev-bind", "/dev/nvidia0", "/dev/nvidia0"}).begin(), a.end()));
    expect(ne(std::ranges::search(a, V{"--ro-bind", "/sys", "/sys"}).begin(), a.end()));
}};

UTest SubosSpec__HomeRedirectOnMacosAndWindows{"SubosSpec.HomeRedirectOnMacosAndWindows", tag{"area:subos"}, clause{"PLAT-HINT"}, [] {
    luban::subos::caps::Caps mac;
    mac.platform = "macos";
    auto m = luban::subos::backend::compile(pol::legacy(), kHome, mac, request());
    expect(fatal(static_cast<bool>(m.has_value())));
    expect(eq(m->backend, sp::Backend::HomeRedirect));
    expect(eq(m->env.at("HOME"), "/h/subos/box/home/u"));
    expect(eq(m->env.at("TMPDIR"), "/h/subos/box/tmp"));

    luban::subos::caps::Caps win;
    win.platform = "windows";
    auto w = luban::subos::backend::compile(pol::legacy(), kHome, win, request());
    expect(fatal(static_cast<bool>(w.has_value())));
    expect(static_cast<bool>(w->env.contains("USERPROFILE")));
    expect(!static_cast<bool>(w->env.contains("HOME")));
}};

UTest SubosSpec__DescribeCarriesEnvironmentNamesNeverValues{"SubosSpec.DescribeCarriesEnvironmentNamesNeverValues", tag{"area:subos"}, clause{"OBS-REDACT"}, [] {
    auto r = request();
    r.host_env = {{"GITHUB_TOKEN", "ghp_secret"}, {"LANG", "C.UTF-8"}};
    auto p = pol::legacy();
    p.env_inherit = false;
    auto spec = luban::subos::backend::compile(p, kHome, linux_caps(), r);
    expect(fatal(static_cast<bool>(spec.has_value())));
    auto text = spec->describe().dump();
    expect(eq(text.find("ghp_secret"), std::string::npos));
    expect(ne(text.find("LANG"), std::string::npos));
    expect(!static_cast<bool>(spec->env.contains("GITHUB_TOKEN")));
}};

UTest SubosSpec__ThePlatformMatrixIsMeasured{"SubosSpec.ThePlatformMatrixIsMeasured", tag{"area:subos"}, clause{"PLAT-STATUS-MATRIX"}, [] {
    auto find = [](const std::vector<gates::Status>& v, std::string_view g) {
        return *std::ranges::find(v, g, &gates::Status::gate);
    };
    auto ok = gates::probe(linux_caps());
    expect(eq(find(ok, "FsGate").enforced, gates::Enforced::Kernel));
    auto proot_only = gates::probe(linux_caps(/*bwrap_ok=*/false));
    expect(eq(find(proot_only, "FsGate").enforced, gates::Enforced::Advisory));
    luban::subos::caps::Caps mac;
    mac.platform = "macos";
    auto m = gates::probe(mac);
    expect(eq(m.size(), 8u));
    expect(eq(find(m, "FsGate").enforced, gates::Enforced::Advisory));
    expect(!static_cast<bool>(find(m, "NetGate").supported));
    expect(!static_cast<bool>(find(m, "NetGate").route.empty()));
}};

UTest SubosSpec__TheEnvironmentIsAnAllowList{"SubosSpec.TheEnvironmentIsAnAllowList", tag{"area:subos"}, clause{"F3"}, [] {
    auto r = request();
    r.host_env = {{"GITHUB_TOKEN", "x"}, {"SSH_AUTH_SOCK", "/run/a"}, {"XAUTHORITY", "/x"},
                  {"DBUS_SESSION_BUS_ADDRESS", "unix:"}, {"LANG", "C.UTF-8"}, {"LC_ALL", "C"},
                  {"EDITOR", "vi"}, {"https_proxy", "http://p"}, {"XLINGS_AGENT_MODE", "1"}};
    auto spec = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(), r);
    expect(fatal(static_cast<bool>(spec.has_value())));
    for (auto k : {"GITHUB_TOKEN", "SSH_AUTH_SOCK", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS"})
        expect(!static_cast<bool>(spec->env.contains(k))) << k;
    for (auto k : {"LANG", "LC_ALL", "EDITOR", "https_proxy", "XLINGS_AGENT_MODE"})
        expect(static_cast<bool>(spec->env.contains(k))) << k;
    expect(eq(spec->env.at("USER"), "u"));
}};

UTest SubosSpec__ProotSaysWhatItCannotIsolate{"SubosSpec.ProotSaysWhatItCannotIsolate", tag{"area:subos"}, clause{"ISO-MUST-SHOULD"}, [] {
    auto spec = luban::subos::backend::compile(pol::legacy(), kHome, linux_caps(/*bwrap_ok=*/false), request());
    expect(fatal(static_cast<bool>(spec.has_value())));
    expect(!static_cast<bool>(spec->unshare_pid));
    expect(!static_cast<bool>(spec->degraded.empty()));
}};

// ── Landlock (C18): a write fence without namespaces ─────────────────
UTest SubosSpec__LandlockIsAskedForAndNeedsTheKernel{"SubosSpec.LandlockIsAskedForAndNeedsTheKernel", tag{"area:subos"}, clause{"ISO-LANDLOCK"}, [] {
    auto c = linux_caps(false, false);
    auto r = request({"make"});
    r.preferred = sp::Backend::Landlock;
    auto none = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), kHome, c, r);
    expect(fatal(!static_cast<bool>(none)));
    expect(eq(none.error().missing[0].dimension, "backend"));
    expect(ne(none.error().missing[0].reason.find("Landlock"), std::string::npos));

    // Not chosen on its own: an unusable bwrap and no proot is still a refusal.
    c.landlock_abi = 3;
    expect(!static_cast<bool>(luban::subos::backend::compile(pol::preset(pol::Preset::Dev), kHome, c, request({"make"}))));
}};

UTest SubosSpec__LandlockWritesOnlyTheInstanceAndWhatIsMountedReadWrite{"SubosSpec.LandlockWritesOnlyTheInstanceAndWhatIsMountedReadWrite", tag{"area:subos"}, clause{"ISO-LANDLOCK"}, [] {
    auto c = linux_caps(false, false);
    c.landlock_abi = 3;
    auto r = request({"make"});
    r.preferred = sp::Backend::Landlock;
    auto policy = pol::preset(pol::Preset::Dev);
    policy.mounts.push_back({.src = "/work", .dst = "", .rw = true});
    policy.mounts.push_back({.src = "/ref", .dst = "", .rw = false});
    auto s = luban::subos::backend::compile(policy, kHome, c, r);
    expect(fatal(static_cast<bool>(s))) << s.error().missing[0].reason;
    expect(eq(s->backend, sp::Backend::Landlock));
    expect(static_cast<bool>(s->mounts.empty())) << "no view: nothing is mounted";
    std::vector<std::string> rw;
    for (auto& p : s->landlock_rw) rw.push_back(p.generic_string());
    expect(eq(rw, (V{"/h/subos/box", "/dev", "/proc", "/work"}))) << "never the host's /tmp, never /ref";
    expect(eq(s->env.at("HOME"), "/h/subos/box/home/u"));
    expect(eq(s->env.at("TMPDIR"), "/h/subos/box/tmp"));
    expect(eq(s->env.at("XLINGS_BROKER_SOCKET"), kHome.broker_name("box").generic_string()));
    expect(eq(s->argv, V{"make"}));
    // What it does not give is said, not implied.
    std::set<std::string> degraded;
    for (auto& d : s->degraded) degraded.insert(d.dimension);
    expect(static_cast<bool>(degraded.contains("fs") && degraded.contains("pid") && degraded.contains("sockets")))
        << s->describe().dump();
    // session-init reads the fence from its environment.
    auto env = pv::process_env(*s, {});
    expect(eq(env.at("XLINGS_SESSION_LANDLOCK_RW"), "/h/subos/box\n/dev\n/proc\n/work\n"));

    // A mapping elsewhere has no meaning without a view.
    policy.mounts = {{.src = "/work", .dst = "/w", .rw = true}};
    expect(!static_cast<bool>(luban::subos::backend::compile(policy, kHome, c, r)));
    // What private requires, Landlock cannot give.
    expect(!static_cast<bool>(luban::subos::backend::compile(pol::preset(pol::Preset::Private), kHome, c, r)));
}};
