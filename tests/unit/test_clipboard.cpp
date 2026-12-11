// The clipboard without the display: OSC 52 through the terminal, and the
// host's clipboard through the broker under grants of their own.


import std;
import xlings.test.support;
import xlings.libs.json;
import xlings.core.clipboard;
import xlings.subos.broker;
import xlings.subos.policy;
import xlings.subos.policy_store;
import xlings.subos.home_view;

import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;
namespace tk = xlings::test;
namespace pol = xlings::subos::policy;

UTest Clipboard__ThroughTheTerminalIsOsc52WithBase64{"Clipboard.ThroughTheTerminalIsOsc52WithBase64", tag{"area:subos"}, clause{"SUBOS-CLIPBOARD"}, [] {
    expect(eq(xlings::clipboard::osc52("hello"), "\x1b]52;c;aGVsbG8=\x07"));
    expect(eq(xlings::clipboard::osc52(""), "\x1b]52;c;\x07"));
    expect(eq(xlings::clipboard::osc52("ab"), "\x1b]52;c;YWI=\x07"));
    expect(eq(xlings::clipboard::osc52("abc"), "\x1b]52;c;YWJj\x07"));
    expect(eq(xlings::clipboard::osc52(std::string("\xff\x00\x10", 3)), "\x1b]52;c;/wAQ\x07"));
}};

UTest Clipboard__TheGrantsAreTheirOwnNeverImpliedAndAPolicyHoldingOneSaysWhichClientReadsIt{"Clipboard.TheGrantsAreTheirOwnNeverImpliedAndAPolicyHoldingOneSaysWhichClientReadsIt", tag{"area:subos"}, clause{"SUBOS-CLIPBOARD"}, [] {
    using V = std::vector<std::string>;
    namespace b = xlings::subos::broker;
    auto copy = b::classify(V{"__clipboard", "copy"}, "box");
    auto paste = b::classify(V{"__clipboard", "paste"}, "box");
    expect(fatal(eq(copy.touch, xlings::subos::situation::Touch::Instance)));
    auto p = pol::preset(pol::Preset::Private);
    expect(eq(b::decide(p, copy).action, pol::Action::Deny));
    p.grants.insert("clipboard");
    expect(eq(b::decide(p, copy).action, pol::Action::Allow));
    expect(eq(b::decide(p, paste).action, pol::Action::Deny));
    expect(!static_cast<bool>(pol::legacy().grants_allowed.contains("clipboard")));

    // A policy file without the clipboard grants is readable by the clients
    // before them; one with them says it needs the client that knows them.
    auto home = tk::Home::isolated("clipboard-policy");
    const xlings::subos::HomeView view{home.dir()};
    expect(fatal(static_cast<bool>(xlings::subos::policy_store::write(view, "plain", pol::preset(pol::Preset::Private)))));
    auto plain = nlohmann::json::parse(tk::read_file(view.policy_file("plain")));
    expect(eq(plain["min_client"], std::string(pol::kPolicyMinClient)));
    expect(fatal(static_cast<bool>(xlings::subos::policy_store::write(view, "granted", p))));
    auto granted = nlohmann::json::parse(tk::read_file(view.policy_file("granted")));
    expect(eq(granted["min_client"], std::string(pol::kClipboardMinClient)));
    // desktop-control (Luban OS design 2026-10-24 §3.4): explicit too, and newer.
    expect(!static_cast<bool>(pol::legacy().grants_allowed.contains("desktop-control")));
    p.grants.insert("desktop-control");
    expect(fatal(static_cast<bool>(xlings::subos::policy_store::write(view, "driven", p))));
    expect(eq(nlohmann::json::parse(tk::read_file(view.policy_file("driven")))["min_client"], std::string(pol::kDesktopControlMinClient)));
}};

UTest Clipboard__TheBridgeIsTheToolsNamesInAGrantedSandboxNeverAShim{"Clipboard.TheBridgeIsTheToolsNamesInAGrantedSandboxNeverAShim", tag{"area:subos"}, clause{"SUBOS-CLIPBOARD"}, [] {
    if constexpr (os::is_windows) skip("the bridge lives in a Linux sandbox");
    using xlings::clipboard::bridge_tool;
    xlings::test::set_env("XLINGS_CLIPBOARD_BRIDGE", "/run/xlings/bin");
    expect(eq(bridge_tool("wl-copy"), std::optional<std::string>("wl-copy"))) << "started by name from PATH";
    expect(eq(bridge_tool("/run/xlings/bin/xclip"), std::optional<std::string>("xclip")));
    expect(!static_cast<bool>(bridge_tool("/home/u/.xlings/subos/box/bin/xclip"))) << "a package's shim of the same name";
    expect(!static_cast<bool>(bridge_tool("xlings")));
    xlings::test::unset_env("XLINGS_CLIPBOARD_BRIDGE");
    expect(!static_cast<bool>(bridge_tool("wl-copy"))) << "not granted: no bridge";
}};
