// The policy model (C14): presets, the file (fail closed), tighten-only
// overrides, the one decide(), and what the compiler makes of a preset.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.policy_store;
import luban.subos.caps;
import luban.subos.spec;
import luban.subos.backend.provider;
import luban.subos.backend;
import luban.subos.session;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace pol = luban::subos::policy;
namespace sp = luban::subos::spec;
namespace caps = luban::subos::caps;
using luban::subos::HomeView;

namespace {

luban::subos::caps::Caps bwrap_host(bool pasta = false) {
    luban::subos::caps::Caps c;
    c.platform = "linux";
    c.bwrap = luban::subos::caps::Backend{ .name = "bwrap", .bin = "/b/bwrap", .source = "payload", .usable = true };
    if (pasta) c.pasta = "/usr/bin/pasta";
    return c;
}

sp::Request req() {
    return sp::Request{ .instance = "box", .instance_dir = "/h/subos/box", .user = "alice",
                        .argv = {"/bin/sh", "-c", "true"},
                        .host_env = {{"LANG", "de_DE.UTF-8"}, {"LC_TIME", "de_DE"}},
                        .host_exists = [](std::string_view) { return true; } };
}

}  // namespace

UTest SubosPolicy__PresetsSayWhatTheDesignSays{"SubosPolicy.PresetsSayWhatTheDesignSays", tag{"area:subos"}, clause{"POL-PRESETS"}, [] {
    auto dev = pol::preset(pol::Preset::Dev);
    expect(eq(dev.net, pol::Net::Host));
    expect(eq(dev.fetch, pol::Fetch::Auto));
    expect(eq(dev.identity, pol::Identity::Host));

    auto priv = pol::preset(pol::Preset::Private);
    expect(eq(priv.net, pol::Net::Nat));
    expect(eq(priv.fetch, pol::Fetch::Ask));
    expect(eq(priv.identity, pol::Identity::Neutral));
    expect(eq(priv.needs.at("net"), pol::Need::Must));

    auto locked = pol::preset(pol::Preset::Locked);
    expect(eq(locked.net, pol::Net::None));
    expect(eq(locked.fetch, pol::Fetch::Deny));
    expect(eq(locked.observe, pol::Observe::Full));
    expect(static_cast<bool>(locked.disable_userns));
    expect(static_cast<bool>(locked.mounts_ro_default));
    expect(static_cast<bool>(locked.grants_allowed.empty()));
}};

UTest SubosPolicy__TheFileFailsClosedOnWhatItDoesNotKnow{"SubosPolicy.TheFileFailsClosedOnWhatItDoesNotKnow", tag{"area:subos"}, clause{"POL-UNKNOWN-REFUSED"}, [] {
    expect(!static_cast<bool>(pol::from_json(nlohmann::json::parse(R"({"isolation":{"net":"vpn"}})"))));
    expect(!static_cast<bool>(pol::from_json(nlohmann::json::parse(R"({"isolation":{"seccomp":"off"}})"))));
    expect(!static_cast<bool>(pol::from_json(nlohmann::json::parse(R"({"extends":"paranoid"})"))));
    expect(!static_cast<bool>(pol::from_json(nlohmann::json::parse(R"({"permissions":{"exec":"any"}})"))));
    expect(!static_cast<bool>(pol::from_json(nlohmann::json::parse(R"({"isolation":{"grants":["root"]}})"))));
    auto err = pol::from_json(nlohmann::json::parse(R"({"sandbox":{"x":1}})"));
    expect(fatal(!static_cast<bool>(err)));
    expect(ne(err.error().find("unknown field 'sandbox'"), std::string::npos)) << err.error();
    // Free text is free.
    expect(static_cast<bool>(pol::from_json(nlohmann::json::parse(R"({"comment":"x","x-team":"y","extends":"dev"})"))));
}};

UTest SubosPolicy__TheFileRoundTrips{"SubosPolicy.TheFileRoundTrips", tag{"area:subos"}, clause{"POL-PRESETS"}, [] {
    auto doc = nlohmann::json::parse(R"({
      "extends": "private",
      "isolation": {"net": "none", "identity": {"tz": "Asia/Shanghai"}, "grants_allowed": ["gpu"]},
      "mounts": [{"src": "/work", "dst": "/work", "mode": "ro"}],
      "permissions": {"fetch": {"default": "ask",
                                "rules": [{"match": "xim:*", "action": "auto"},
                                          {"match": "*", "size_gt": "2GB", "action": "deny"}]},
                      "index_update": "deny"},
      "observe": {"level": "full"}})");
    auto p = pol::from_json(doc);
    expect(fatal(static_cast<bool>(p))) << p.error();
    expect(eq(p->preset, pol::Preset::Private));
    expect(eq(p->net, pol::Net::None));
    expect(eq(p->tz, "Asia/Shanghai"));
    expect(fatal(eq(p->fetch_rules.size(), 2u)));
    expect(eq(p->fetch_rules[1].size_gt, 2ull << 30));
    auto again = pol::from_json(pol::to_json(*p));
    expect(fatal(static_cast<bool>(again))) << again.error();
    expect(static_cast<bool>(pol::diff(*p, *again).empty()));
}};

UTest SubosPolicy__ACallMayOnlyTighten{"SubosPolicy.ACallMayOnlyTighten", tag{"area:subos"}, clause{"POL-SANDBOX-ALIAS"}, [] {
    auto priv = pol::preset(pol::Preset::Private);
    expect(!static_cast<bool>(pol::apply(priv, {.net = pol::Net::Host})));
    expect(static_cast<bool>(pol::apply(priv, {.net = pol::Net::None})));
    expect(!static_cast<bool>(pol::apply(priv, {.fetch = pol::Fetch::Auto})));
    expect(static_cast<bool>(pol::apply(priv, {.allow = {"gpu"}})));          // in grants_allowed
    auto locked = pol::preset(pol::Preset::Locked);
    expect(!static_cast<bool>(pol::apply(locked, {.allow = {"gpu"}})));       // grants_allowed is empty
    expect(!static_cast<bool>(pol::apply(locked, {.allow = {"root"}})));      // not a grant at all
}};

UTest SubosPolicy__OneDecideAnswersFetchGrantsAndChanges{"SubosPolicy.OneDecideAnswersFetchGrantsAndChanges", tag{"area:subos"}, clause{"POL-DECIDE"}, clause{"POL-RULES"}, [] {
    auto p = *pol::from_json(nlohmann::json::parse(R"({"extends":"private",
        "permissions":{"fetch":{"default":"ask","rules":[
          {"match":"xim:*","index":"official","action":"auto"},
          {"match":"*","size_gt":"1GB","action":"deny"}]}}})"));
    expect(eq(pol::decide(p, {.kind = "fetch", .target = "xim:gcc", .index = "official"}).action, pol::Action::Allow));
    expect(eq(pol::decide(p, {.kind = "fetch", .target = "xim:gcc", .index = "mirror"}).action, pol::Action::Ask));                                      // rule 1 needs the index
    expect(eq(pol::decide(p, {.kind = "fetch", .target = "big", .size = 2ull << 30}).action, pol::Action::Deny));
    auto d = pol::decide(p, {.kind = "fetch", .target = "x", .instance = "box"});
    expect(eq(d.action, pol::Action::Ask));
    expect(eq(d.owner_command, "xlings install x --subos box"));
    auto inside = pol::decide(p, {.kind = "policy_change", .from_inside = true, .instance = "box"});
    expect(eq(inside.action, pol::Action::Deny));
    expect(eq(pol::decide(p, {.kind = "policy_change"}).action, pol::Action::Allow));
    expect(static_cast<bool>(pol::glob_match("xim:*", "xim:gcc")));
    expect(!static_cast<bool>(pol::glob_match("xim:*", "community:gcc")));
}};

UTest SubosPolicy__LockedCompilesToNoNetworkANeutralIdentityAndNoNestedNamespaces{"SubosPolicy.LockedCompilesToNoNetworkANeutralIdentityAndNoNestedNamespaces", tag{"area:subos"}, clause{"POL-PRESETS"}, clause{"ISO-SPEC-GOLDEN"}, [] {
    auto s = luban::subos::backend::compile(pol::preset(pol::Preset::Locked), HomeView{"/h"}, bwrap_host(), req());
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(static_cast<bool>(s->unshare_net));
    expect(static_cast<bool>(s->disable_userns));
    expect(static_cast<bool>(s->unshare_user));
    expect(eq(s->hostname, "box"));
    expect(eq(s->env.at("USER"), "user"));
    expect(eq(s->env.at("HOME"), "/home/user"));
    expect(eq(s->env.at("TZ"), "UTC"));
    expect(eq(s->env.at("LANG"), "C.UTF-8"));
    expect(!static_cast<bool>(s->env.contains("LC_TIME")));
    auto a = luban::subos::backend::provider::bwrap_argv(*s);
    expect(ne(std::ranges::find(a, "--unshare-net"), a.end()));
    expect(ne(std::ranges::find(a, "/h/subos/box/etc-neutral/passwd"), a.end()));
    expect(eq(std::ranges::find(a, "/etc/localtime"), a.end())) << "the host's zone stays outside";
}};

UTest SubosPolicy__AMustThisHostCannotMeetRefusesAndAShouldDegrades{"SubosPolicy.AMustThisHostCannotMeetRefusesAndAShouldDegrades", tag{"area:subos"}, clause{"ISO-MUST-SHOULD"}, clause{"ISO-NO-DEGRADE"}, [] {
    // private needs a private network; without pasta there is none to give.
    auto r = luban::subos::backend::compile(pol::preset(pol::Preset::Private), HomeView{"/h"}, bwrap_host(), req());
    expect(fatal(!static_cast<bool>(r.has_value())));
    expect(eq(r.error().missing.front().dimension, "net"));
    expect(ne(r.error().missing.front().fix.find("passt"), std::string::npos));
    // With pasta, it enters.
    expect(static_cast<bool>(luban::subos::backend::compile(pol::preset(pol::Preset::Private), HomeView{"/h"}, bwrap_host(true), req())));

    // proot under dev: entered, degraded, and says what.
    luban::subos::caps::Caps proot;
    proot.platform = "linux";
    proot.proot = luban::subos::caps::Backend{ .name = "proot", .bin = "/p", .source = "payload", .usable = true };
    auto dev = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), HomeView{"/h"}, proot, req());
    expect(fatal(static_cast<bool>(dev.has_value())));
    expect(!static_cast<bool>(dev->degraded.empty()));
    // ...and with --no-degrade, refused.
    auto strict = pol::preset(pol::Preset::Dev);
    strict.no_degrade = true;
    expect(!static_cast<bool>(luban::subos::backend::compile(strict, HomeView{"/h"}, proot, req())));
}};

UTest SubosPolicy__NatOpensNothingUnlessPublishedOrGranted{"SubosPolicy.NatOpensNothingUnlessPublishedOrGranted", tag{"area:subos"}, clause{"ISO-NET-NAT"}, clause{"ISO-GRANTS"}, [] {
    auto r = req();
    auto s = luban::subos::backend::compile(pol::preset(pol::Preset::Private), HomeView{"/h"}, bwrap_host(true), r);
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(static_cast<bool>(s->net_nat));
    auto a = luban::subos::backend::provider::pasta_args(*s, {1000, 1000, 1000});
    auto has = [&](std::vector<std::string> seq) {
        return std::ranges::search(a, seq).begin() != a.end();
    };
    expect(static_cast<bool>(has({"-t", "none"})));
    expect(static_cast<bool>(has({"-T", "none"})));
    expect(static_cast<bool>(has({"--no-map-gw"})));
    // The command does not ask for its network itself, its starter does: an image and the
    // native entry that starts its sessions can be of two releases.
    auto b = luban::subos::backend::provider::bwrap_argv(*s);
    expect(eq(std::ranges::find(b, "--unshare-net"), b.end()));
    const auto started = luban::subos::session::in_private_network(b);
    expect(eq(started.front(), b.front()));
    expect(lt(std::ranges::find(started, "--unshare-net") - started.begin(), std::ranges::find(started, "--") - started.begin()));

    r.publish = {"18080:80"};
    r.grants = {"host-loopback"};
    auto p = luban::subos::backend::compile(pol::preset(pol::Preset::Private), HomeView{"/h"}, bwrap_host(true), r);
    expect(fatal(static_cast<bool>(p.has_value())));
    auto pa = luban::subos::backend::provider::pasta_args(*p, {1000, 1000, 1000});
    expect(ne(std::ranges::search(pa, std::vector<std::string>{"-t", "18080:80"}).begin(), pa.end()));
    expect(eq(std::ranges::find(pa, "--no-map-gw"), pa.end()));

    // An unprivileged supervisor: pasta keeps its identity (no --runas). A
    // root one: passt would drop to nobody before joining a namespace root
    // made, so it runs as the namespace's owner (xlings#732).
    expect(eq(std::ranges::find(a, "--runas"), a.end()));
    auto rooted = luban::subos::backend::provider::pasta_args(*s, {0, 0, 0});
    expect(ne(std::ranges::search(rooted, std::vector<std::string>{"--runas", "0:0"}).begin(), rooted.end()));
    auto sudoed = luban::subos::backend::provider::pasta_args(*s, {1000, 1000, 0});
    expect(ne(std::ranges::search(sudoed, std::vector<std::string>{"--runas", "1000:1000"}).begin(), sudoed.end()));

    // --publish without nat is a degradation dev reports, not silence.
    auto d = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), HomeView{"/h"}, bwrap_host(true), r);
    expect(fatal(static_cast<bool>(d.has_value())));
    expect(static_cast<bool>(std::ranges::any_of(d->degraded, [](auto& u) { return u.dimension == "publish"; })));
}};

UTest SubosPolicy__MountSpecsParseLikeDockerV{"SubosPolicy.MountSpecsParseLikeDockerV", tag{"area:subos"}, clause{"ISO-MOUNT"}, [] {
    auto a = pol::parse_mount("~/.gitconfig:ro", "/home/alice", "/w");
    expect(fatal(static_cast<bool>(a)));
    expect(eq(a->src, "/home/alice/.gitconfig"));
    expect(static_cast<bool>(a->dst.empty()));
    expect(!static_cast<bool>(a->rw));
    auto b = pol::parse_mount("proj:/work:rw", "/home/alice", "/w");
    expect(fatal(static_cast<bool>(b)));
    expect(eq(b->src, "/w/proj"));
    expect(eq(b->dst, "/work"));
    expect(static_cast<bool>(b->rw));
    auto c = pol::parse_mount("/data", "/h", "/w");
    expect(fatal(static_cast<bool>(c)));
    expect(static_cast<bool>(c->rw));
    expect(!static_cast<bool>(c->mode_given));
    expect(!static_cast<bool>(pol::parse_mount("/a:/b:rx", "/h", "/w")));
    expect(!static_cast<bool>(pol::parse_mount("", "/h", "/w")));
    // locked maps read-only unless told otherwise -- and refuses `rw`.
    auto locked = pol::preset(pol::Preset::Locked);
    auto applied = pol::apply(locked, {.mounts = {*c}});
    expect(fatal(static_cast<bool>(applied)));
    expect(!static_cast<bool>(applied->mounts.back().rw));
    expect(!static_cast<bool>(pol::apply(locked, {.mounts = {*b}})));
}};

UTest SubosPolicy__AMountMayNotReachTheHomeOrTheSystem{"SubosPolicy.AMountMayNotReachTheHomeOrTheSystem", tag{"area:subos"}, clause{"ISO-MOUNT"}, [] {
    auto refused = [&](std::string src, std::string dst) {
        auto p = pol::preset(pol::Preset::Dev);
        p.mounts.push_back({.src = src, .dst = dst});
        return !luban::subos::backend::compile(p, HomeView{"/h/.xlings"}, bwrap_host(), req()).has_value();
    };
    expect(static_cast<bool>(refused("/h/.xlings", "")));          // the home itself
    expect(static_cast<bool>(refused("/h", "/x")));                // above it
    expect(static_cast<bool>(refused("/data", "/usr")));           // over the system
    expect(static_cast<bool>(refused("/data", "/run/xlings/x")));  // over the sandbox's machinery
    expect(!static_cast<bool>(refused("/data", "/work")));
}};

UTest SubosPolicy__AGrantOpensOneSocketAndPointsItsVariableAtIt{"SubosPolicy.AGrantOpensOneSocketAndPointsItsVariableAtIt", tag{"area:subos"}, clause{"ISO-GRANTS"}, [] {
    auto r = req();
    r.host_env = {{"SSH_AUTH_SOCK", "/run/user/1/ssh"}, {"DISPLAY", ":0"},
                  {"DBUS_SESSION_BUS_ADDRESS", "unix:path=/run/user/1/bus"}};
    r.grants = {"ssh-agent", "display", "dbus"};
    auto s = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), HomeView{"/h"}, bwrap_host(), r);
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(eq(s->env.at("SSH_AUTH_SOCK"), "/tmp/.xlings-ssh-agent"));
    expect(eq(s->env.at("DISPLAY"), ":0"));
    expect(eq(s->env.at("DBUS_SESSION_BUS_ADDRESS"), "unix:path=/tmp/.xlings-dbus"));
    auto has_bind = [&](std::string src, std::string dst) {
        return std::ranges::any_of(s->mounts, [&](const sp::MountOp& m) { return m.src == src && m.dst == dst; });
    };
    expect(static_cast<bool>(has_bind("/run/user/1/ssh", "/tmp/.xlings-ssh-agent")));
    expect(static_cast<bool>(has_bind("/tmp/.X11-unix", "/tmp/.X11-unix")));
    // Ungranted, none of it is there.
    auto none = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), HomeView{"/h"}, bwrap_host(), req());
    expect(!static_cast<bool>(none->env.contains("SSH_AUTH_SOCK")));
}};

UTest SubosPolicy__TheGpuIsWhatTheHostDoorGivesAndItsAbsenceIsSaid{"SubosPolicy.TheGpuIsWhatTheHostDoorGivesAndItsAbsenceIsSaid", tag{"area:subos"}, clause{"ISO-GPU-DOOR"}, [] {
    // Given: each node bound as a device, the view read-only; nothing degraded.
    auto r = req();
    r.grants = {"gpu"};
    r.gpu_nodes = {"/dev/dri", "/dev/nvidiactl"};
    r.gpu_views = {"/sys"};
    auto s = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), HomeView{"/h"}, bwrap_host(), r);
    expect(fatal(static_cast<bool>(s.has_value())));
    auto has = [&](sp::MountKind kind, std::string path) {
        return std::ranges::any_of(s->mounts, [&](const sp::MountOp& m) { return m.kind == kind && m.src == path && m.dst == path; });
    };
    expect(static_cast<bool>(has(sp::MountKind::DevBind, "/dev/dri")));
    expect(static_cast<bool>(has(sp::MountKind::DevBind, "/dev/nvidiactl")));
    expect(static_cast<bool>(has(sp::MountKind::RoBind, "/sys")));
    expect(static_cast<bool>(std::ranges::none_of(s->degraded, [](auto& u) { return u.dimension == "gpu"; })));
    // None given: it enters without, and says why (the door's reason when it gave one).
    auto bare = req();
    bare.grants = {"gpu"};
    bare.gpu_absent = "a device is given to an environment by binding its node, which only Linux's sandboxes do";
    auto without = luban::subos::backend::compile(pol::preset(pol::Preset::Dev), HomeView{"/h"}, bwrap_host(), bare);
    expect(fatal(static_cast<bool>(without.has_value())));
    const auto gpu = std::ranges::find(without->degraded, std::string("gpu"), &sp::Unmet::dimension);
    expect(fatal(gpu != without->degraded.end()));
    expect(eq(gpu->reason, bare.gpu_absent));
    // --no-degrade: refused, the GPU named.
    auto strict = pol::preset(pol::Preset::Dev);
    strict.no_degrade = true;
    auto refused = luban::subos::backend::compile(strict, HomeView{"/h"}, bwrap_host(), bare);
    expect(fatal(!static_cast<bool>(refused.has_value())));
    expect(static_cast<bool>(std::ranges::any_of(refused.error().missing, [](auto& u) { return u.dimension == "gpu"; })));
}};

UTest SubosPolicy__APackageReferenceNeedsItsResolutionAndKeepsIt{"SubosPolicy.APackageReferenceNeedsItsResolutionAndKeepsIt", tag{"area:subos"}, clause{"POL-PACK"}, clause{"POL-UNKNOWN-REFUSED"}, [] {
    namespace p = luban::subos::policy;
    expect(static_cast<bool>(p::is_package_ref("xim:policy-ci-strict@1")));
    expect(!static_cast<bool>(p::is_package_ref("private")));
    // Named but never selected through `subos config`: refused, not guessed.
    expect(!static_cast<bool>(p::from_json(nlohmann::json{{"extends", "xim:policy-ci@1"}})));
    auto doc = nlohmann::json{{"extends", "xim:policy-ci@1"},
                              {"resolved", {{"from", "xim:policy-ci@1.2.0"}, {"sha256", "ab"}, {"base", "locked"}}}};
    auto pol = p::from_json(doc);
    expect(fatal(static_cast<bool>(pol))) << pol.error();
    expect(eq(pol->preset, p::Preset::Locked));
    expect(fatal(static_cast<bool>(pol->package)));
    expect(eq(pol->package->from, "xim:policy-ci@1.2.0"));
    auto back = p::to_json(*pol);
    expect(eq(back["extends"], "xim:policy-ci@1"));
    expect(eq(back["resolved"]["base"], "locked"));
    expect(eq(back["resolved"]["sha256"], "ab"));
}};

UTest SubosPolicy__APackageExtendsAPresetNeverAnotherPackage{"SubosPolicy.APackageExtendsAPresetNeverAnotherPackage", tag{"area:subos"}, clause{"POL-PACK"}, [] {
    namespace p = luban::subos::policy;
    auto ok = p::from_package(nlohmann::json{{"extends", "private"}, {"isolation", {{"net", "none"}}}},
                              "xim:a@1", {"xim:a@1.0.0", "00"});
    expect(fatal(static_cast<bool>(ok))) << ok.error();
    expect(eq(ok->net, p::Net::None));
    expect(eq(ok->extends, "xim:a@1"));
    expect(!static_cast<bool>(p::from_package(nlohmann::json{{"extends", "xim:b@1"}}, "xim:a@1", {"xim:a@1.0.0", "00"})));
    expect(!static_cast<bool>(p::from_package(nlohmann::json{{"resolved", {{"from", "x"}}}}, "xim:a@1", {"xim:a@1.0.0", "00"})));
    // A field this version cannot enforce is refused in a package as anywhere.
    expect(!static_cast<bool>(p::from_package(nlohmann::json{{"isolation", {{"net", "vpn"}}}}, "xim:a@1", {"xim:a@1.0.0", "00"})));
}};

// `layer` (part 2 §3.3) installs into a root's own system scope: it parses
// wherever it appears, is allowed by the decision, and is what tells the entry
// that the instance must be a root (a view refuses to start with it).
UTest SubosPolicy__FetchLayerIsTheRootsOwnScope{"SubosPolicy.FetchLayerIsTheRootsOwnScope", tag{"area:subos"}, clause{"PERM-FETCH-LAYER"}, clause{"POL-UNKNOWN-REFUSED"}, [] {
    namespace p = luban::subos::policy;
    expect(static_cast<bool>(p::fetch_from_string("layer")));
    auto file = p::from_json(nlohmann::json{{"extends", "dev"}, {"permissions", {{"fetch", "layer"}}}});
    expect(fatal(static_cast<bool>(file))) << file.error();
    expect(static_cast<bool>(p::fetches_into_layer(*file)));
    expect(eq(p::decide(*file, {.kind = "fetch", .target = "make", .from_inside = true}).action, p::Action::Allow));
    auto rules = p::from_json(nlohmann::json{{"permissions", {{"fetch", {{"rules",
        nlohmann::json::array({{{"match", "*"}, {"action", "layer"}}})}}}}}});
    expect(fatal(static_cast<bool>(rules)));
    expect(static_cast<bool>(p::fetches_into_layer(*rules)));
    expect(!static_cast<bool>(p::fetches_into_layer(p::preset(p::Preset::Dev))));
    // What this version cannot enforce is still refused.
    expect(!static_cast<bool>(p::from_json(nlohmann::json{{"isolation", {{"net", "vpn"}}}})));
}};

UTest SubosPolicy__MinimumClientVersionsCompareNumericallyAndValidateTheirSyntax{"SubosPolicy.MinimumClientVersionsCompareNumericallyAndValidateTheirSyntax", tag{"area:subos"}, clause{"POLICY-MIN-CLIENT"}, [] {
    const auto compare = [](std::string_view a, std::string_view b, int expected) {
        const auto result = pol::compare_client_versions(a, b);
        expect(fatal(static_cast<bool>(result))) << result.error();
        expect(eq(*result, expected)) << a << " versus " << b;
    };
    compare("2026.10.8.2", "2026.9.30.12", 1);
    compare("2026.10.8.10", "2026.10.8.2", 1);
    compare("2026.10.8.2", "2026.10.8.2", 0);
    compare("0.4.8", "2026.10.8.2", -1);
    compare("1.2.3-rc.2", "1.2.3-rc.10", -1);
    compare("1.2.3-rc.10", "1.2.3", -1);
    compare("1.2.3+build.01", "1.2.3+another", 0);
    compare("1.2.3-9", "1.2.3-alpha", -1);
    compare("1.2.3-alpha", "1.2.3-alpha.1", -1);
    for (std::string_view bad : {"", "latest", "1", "1.2", "v1.2.3", "1.02.3", "1.2.3.",
                                 "1.2.3-", "1.2.3-01", "1.2.3+a..b", "1.2.3+", "1.2.3 ",
                                 "2026.13.8.1", "2026.2.30.1", "2026.10.8.1-rc.1", "1.2.3.4.5",
                                 "18446744073709551616.1.0"})
        expect(!static_cast<bool>(pol::compare_client_versions(bad, "2026.10.8.2"))) << bad;
}};

UTest SubosPolicy__MinimumClientRoundTripsAndRefusesAnOlderClient{"SubosPolicy.MinimumClientRoundTripsAndRefusesAnOlderClient", tag{"area:subos"}, clause{"POLICY-MIN-CLIENT"}, [] {
    auto p = pol::from_json({{"extends", "dev"}, {"min_client", "2026.10.8.2"}});
    expect(fatal(static_cast<bool>(p))) << p.error();
    expect(eq(pol::to_json(*p)["min_client"], "2026.10.8.2"));
    expect(!static_cast<bool>(pol::check_client(*p, "2026.10.8.1")));
    expect(static_cast<bool>(pol::check_client(*p, "2026.10.8.2")));
    expect(static_cast<bool>(pol::check_client(*p, "2026.10.9.1")));
    expect(!static_cast<bool>(pol::check_client(*p, "unknown")));
    expect(!static_cast<bool>(pol::from_json({{"min_client", 42}})));
    expect(!static_cast<bool>(pol::from_json({{"min_client", "bad"}})));
    auto old = pol::from_json({{"extends", "dev"}});
    expect(fatal(static_cast<bool>(old)));
    expect(static_cast<bool>(old->min_client.empty()));
    expect(static_cast<bool>(pol::check_client(*old, "0.4.8")));
}};

UTest SubosPolicy__NewFilesDeclareASchemaFloorAndPreserveStricterMinimums{"SubosPolicy.NewFilesDeclareASchemaFloorAndPreserveStricterMinimums", tag{"area:subos"}, clause{"POLICY-MIN-CLIENT"}, [] {
    namespace store = luban::subos::policy_store;
    auto temp = luban::testkit::Home::isolated("policy-client");
    const HomeView home{temp.dir()};
    expect(fatal(static_cast<bool>(store::write(home, "box", pol::preset(pol::Preset::Dev)))));
    auto p = store::read(home, "box");
    expect(fatal(static_cast<bool>(p && *p)));
    expect(eq((**p).min_client, pol::kPolicyMinClient));
    expect(!static_cast<bool>(store::effective(home, "box", pol::Preset::Locked, {}, "2026.10.8.1")));
    expect(static_cast<bool>(store::effective(home, "box", pol::Preset::Dev, {}, pol::kPolicyMinClient)));
    auto future = **p;
    future.min_client = "2099.1.1.1";
    expect(fatal(static_cast<bool>(store::write(home, "box", future))));
    expect(fatal(static_cast<bool>(store::write(home, "box", pol::preset(pol::Preset::Dev)))));
    p = store::read(home, "box");
    expect(fatal(static_cast<bool>(p && *p)));
    expect(eq((**p).min_client, "2099.1.1.1"));
    expect(!static_cast<bool>(store::read(home, "box", pol::kPolicyMinClient)));
}};

UTest SubosPolicy__MissingPolicyIsLegacyButPresentInvalidStateRefuses{"SubosPolicy.MissingPolicyIsLegacyButPresentInvalidStateRefuses", tag{"area:subos"}, clause{"POL-UNKNOWN-REFUSED"}, clause{"POLICY-MIN-CLIENT"}, [] {
    namespace store = luban::subos::policy_store;
    auto temp = luban::testkit::Home::isolated("policy-state");
    const HomeView home{temp.dir()};
    const auto path = home.policy_file("box");
    expect(!static_cast<bool>(store::has_file(home, "box")));
    auto missing = store::read(home, "box");
    expect(fatal(static_cast<bool>(missing)));
    expect(!static_cast<bool>(*missing));
    std::filesystem::create_directories(path);
    expect(static_cast<bool>(store::has_file(home, "box")));
    expect(!static_cast<bool>(store::read(home, "box")));
    expect(!static_cast<bool>(store::write(home, "box", pol::preset(pol::Preset::Dev))));
    std::filesystem::remove(path);
    const std::string broken = "{invalid policy";
    luban::testkit::write_file(path, broken);
    expect(!static_cast<bool>(store::write(home, "box", pol::preset(pol::Preset::Dev))));
    expect(eq(luban::testkit::read_file(path), broken));
    if constexpr (luban::testkit::is_posix) {
        std::filesystem::remove(path);
        std::filesystem::create_symlink("missing-policy-target", path);
        expect(static_cast<bool>(store::has_file(home, "box")));
        expect(!static_cast<bool>(store::read(home, "box")));
        expect(!static_cast<bool>(store::effective(home, "box", std::nullopt, {}, pol::kPolicyMinClient)));
        expect(!static_cast<bool>(store::write(home, "box", pol::preset(pol::Preset::Dev))));
        expect(eq(std::filesystem::read_symlink(path), "missing-policy-target"));
    }
}};
