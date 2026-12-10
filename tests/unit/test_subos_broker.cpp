// The broker's classification (C15): what the xlings inside may do itself,
// what it sends outside, and what only the owner does.
import std;
import xlings.subos.broker;
import xlings.subos.policy;
import xlings.subos.home_view;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace b = xlings::subos::broker;
namespace pol = xlings::subos::policy;
using T = xlings::subos::situation::Touch;
using V = std::vector<std::string>;

Suite SubosBroker__ReadsStayLocal{"SubosBroker.ReadsStayLocal", [] {
    for (V argv : {V{"list"}, V{"info", "gcc"}, V{"search", "x"}, V{"use", "gcc"},
                   V{"subos", "list"}, V{"subos", "status", "box"}, V{"self", "doctor"},
                   V{"--version"}})
        expect(eq(b::classify(argv, "box").touch, T::Read)) << argv[0];
}};

Suite SubosBroker__ChangesToTheHomeGoToTheBroker{"SubosBroker.ChangesToTheHomeGoToTheBroker", [] {
    auto install = b::classify(V{"install", "gcc", "-y", "cmake"}, "box");
    expect(eq(install.touch, T::Fetch));
    expect(fatal(eq(install.ops.size(), 2u)));
    expect(eq(install.ops[0].target, "gcc"));
    expect(static_cast<bool>(install.ops[0].from_inside));
    expect(eq(b::classify(V{"update"}, "box").ops.front().kind, "index_update"));
    expect(eq(b::classify(V{"update"}, "box").touch, T::Index));
    expect(eq(b::classify(V{"update", "gcc"}, "box").touch, T::Fetch));
    expect(eq(b::classify(V{"__store-add", "xim:gcc@15.1.0"}, "box").touch, T::Fetch));
    expect(eq(b::classify(V{"remove", "gcc"}, "box").touch, T::Instance));
    expect(eq(b::classify(V{"use", "gcc", "15.1.0"}, "box").touch, T::Instance));
}};

Suite SubosBroker__TheOwnersThingsAreRefusedInside{"SubosBroker.TheOwnersThingsAreRefusedInside", [] {
    for (V argv : {V{"self", "update"}, V{"self", "doctor", "--fix"}, V{"subos", "remove", "x"},
                   V{"subos", "config", "box", "--net", "host"}, V{"config", "--mirror", "CN"},
                   V{"install", "x", "--subos", "other"}})
        expect(eq(b::classify(argv, "box").touch, T::Home)) << argv[0] << " " << argv[1];
    expect(eq(b::classify(V{"install", "x", "--subos", "box"}, "box").touch, T::Fetch));
}};

// Activating a version of xlings rewrites the home's entry -- the binary
// every shim in the home runs, the owner's too. Not the instance's to do.
Suite SubosBroker__XlingsItselfIsTheOwners{"SubosBroker.XlingsItselfIsTheOwners", [] {
    for (V argv : {V{"install", "xlings@2026.9.30.1"}, V{"install", "gcc", "xim:xlings"},
                   V{"use", "xlings", "2026.9.30.1"}, V{"update", "xlings"}, V{"remove", "xlings"}})
        expect(eq(b::classify(argv, "box").touch, T::Home)) << argv[0] << " " << argv[1];
    expect(eq(b::classify(V{"use", "xlings"}, "box").touch, T::Read)) << "listing versions";
    expect(eq(b::classify(V{"install", "xlings-tools"}, "box").touch, T::Fetch));
}};

Suite SubosBroker__TheStrictestTargetDecides{"SubosBroker.TheStrictestTargetDecides", [] {
    auto p = pol::preset(pol::Preset::Dev);
    p.fetch_rules.push_back({.match = "evil*", .action = pol::Fetch::Deny});
    auto ok = b::classify(V{"install", "gcc"}, "box");
    expect(eq(b::decide(p, ok).action, pol::Action::Allow));
    auto mixed = b::classify(V{"install", "gcc", "evil-tool"}, "box");
    expect(eq(b::decide(p, mixed).action, pol::Action::Deny));
}};

// The clipboard, without the display: copy and paste are grants of their
// own, decided outside; neither is implied by a preset.
Suite SubosBroker__TheClipboardIsAGrantOfItsOwnAndNeverImplied{"SubosBroker.TheClipboardIsAGrantOfItsOwnAndNeverImplied", [] {
    auto copy = b::classify(V{"__clipboard", "copy"}, "box");
    expect(eq(copy.touch, T::Instance));
    expect(fatal(eq(copy.ops.size(), 1u)));
    expect(eq(copy.ops[0].kind, "grant"));
    expect(eq(copy.ops[0].target, "clipboard"));
    auto paste = b::classify(V{"__clipboard", "paste"}, "box");
    expect(eq(paste.ops.at(0).target, "clipboard-paste"));
    expect(eq(b::classify(V{"__clipboard"}, "box").touch, T::Read)) << "nothing to do";

    auto p = pol::preset(pol::Preset::Private);
    expect(eq(b::decide(p, copy).action, pol::Action::Deny));
    expect(ne(b::decide(p, copy).owner_command.find("--allow clipboard"), std::string::npos));
    p.grants.insert("clipboard");
    expect(eq(b::decide(p, copy).action, pol::Action::Allow));
    expect(eq(b::decide(p, paste).action, pol::Action::Deny)) << "copying out does not let it read the host's";
    expect(!static_cast<bool>(pol::legacy().grants_allowed.contains("clipboard"))) << "never implied by a preset";
    expect(!static_cast<bool>(pol::legacy().grants_allowed.contains("clipboard-paste")));
}};

Suite SubosBroker__ARequestThatCannotBeRecordedIsAnErrorNotAWait{"SubosBroker.ARequestThatCannotBeRecordedIsAnErrorNotAWait", [] {
    // Part 2 J41: an id came back for a request written nowhere.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / std::format("xtest-broker-queue-{}", std::random_device{}());
    fs::create_directories(dir);
    const xlings::subos::HomeView home{dir};
    std::ofstream(dir / "state") << "a file where the state directory goes";
    const auto blocked = b::enqueue(home, "box", V{"install", "jq"}, "fetch=ask");
    expect(!static_cast<bool>(blocked.has_value()));
    fs::remove(dir / "state");
    const auto queued = b::enqueue(home, "box", V{"install", "jq"}, "fetch=ask");
    expect(fatal(static_cast<bool>(queued.has_value()))) << queued.error();
    expect(eq(b::pending(home, "box").size(), 1u));
    std::error_code ec;
    fs::remove_all(dir, ec);
}};
