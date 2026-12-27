// tests/unit/test_xvm_owner.cpp — a payload path is a package identity, and
// the predicate that reads it as one.
//
// WHAT THESE DEFEND. The versions DB is keyed by xvm TARGET — a program name.
// Every other answer to "is this package installed" is keyed by package
// identity. `payload_path_names_another_package` is the bridge, and it is the
// fix for mcpp#533, where a `compat:libdrm` install was skipped because a
// `xim:libdrm` payload at the same upstream version was in the store: the
// install hook never ran, the tree it should have built did not exist, and the
// consumer's build failed four layers away in a linker command line.
//
// ⚠️ MOST OF THESE ASSERT A *false*. The predicate answers "can I PROVE this
// belongs to someone else", not "is this mine", and the difference is the whole
// design: a path that does not parse as a store coordinate proves nothing and
// must be accepted, or every self-managed tool and relocated payload would be
// reclassified as a mismatch and reinstalled forever. A predicate that only
// ever said "foreign" would pass the interesting-looking test below and fail
// every one of the negatives.
import std;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import xlings.core.xvm.types;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace xvm = xlings::xvm;

namespace {

// The layout the installer writes, spelled out rather than composed from a
// helper: the layout IS the contract with coordinate_from_payload_path, and a
// shared helper would let the test and the code drift together.
std::string store_path(std::string_view ns, std::string_view name,
                       std::string_view version) {
    if (ns.empty())
        return std::format("/home/u/.xlings/data/xpkgs/{}/{}", name, version);
    return std::format("/home/u/.xlings/data/xpkgs/{}-x-{}/{}", ns, name,
                       version);
}

}  // namespace

// ─── the case that was wrong ────────────────────────────────────────────────

// mcpp#533 exactly: two packages, same short name, same upstream version, two
// namespaces. Mesa always pulls in the first, so the second was never built.
UTest PayloadOwnership__SameShortNameInAnotherNamespaceIsAnotherPackage{"PayloadOwnership.SameShortNameInAnotherNamespaceIsAnotherPackage", [] {
    const auto ximPayload = store_path("xim", "libdrm", "2.4.123");

    expect(static_cast<bool>(xvm::payload_path_names_another_package(ximPayload, "compat",
                                                        "libdrm")));
    // …and the coordinate recovered from it names the real owner, which is
    // what the diagnostic prints.
    auto coord = xvm::coordinate_from_payload_path(ximPayload);
    expect(fatal(static_cast<bool>(coord.has_value())));
    expect(eq(coord->canonical(), "xim:libdrm@2.4.123"));
}};

// The whole ecosystem shape, not one instance: these short names each occupy
// two or more namespaces in a real store today.
UTest PayloadOwnership__EveryCrossNamespaceShortNameCollisionIsCaught{"PayloadOwnership.EveryCrossNamespaceShortNameCollisionIsCaught", [] {
    struct Row {
        const char* owner;
        const char* asker;
        const char* name;
    };
    const Row rows[] = {
        {"xim", "compat", "expat"},   {"xim", "fromsource", "zlib"},
        {"xim", "local", "cairo"},    {"xim", "scode", "linux-headers"},
        {"compat", "xim", "libffi"},  {"fromsource", "xim", "libpng"},
    };
    for (const auto& r : rows) {
        mcpplibs::mtest::test(std::format("{}", std::format("{} asking about {}:{}", r.owner, r.asker,
                                 r.name))) = [&] {
        expect(static_cast<bool>(xvm::payload_path_names_another_package(
            store_path(r.owner, r.name, "1.0.0"), r.asker, r.name)));
    };
    }
    // Denominator: the loop above must actually have run.
    expect(eq(std::size(rows), 6u));
}};

// ─── the cases that must stay accepted ──────────────────────────────────────
UTest PayloadOwnership__OwnPayloadIsNotForeign{"PayloadOwnership.OwnPayloadIsNotForeign", [] {
    expect(!static_cast<bool>(xvm::payload_path_names_another_package(
        store_path("compat", "libdrm", "2.4.123"), "compat", "libdrm")));
}};

// A different VERSION of the same package is that package's own business. The
// caller has already resolved a version through the DB; this predicate answers
// identity only.
UTest PayloadOwnership__DifferentVersionOfTheSamePackageIsNotForeign{"PayloadOwnership.DifferentVersionOfTheSamePackageIsNotForeign", [] {
    expect(!static_cast<bool>(xvm::payload_path_names_another_package(
        store_path("compat", "libdrm", "2.4.100"), "compat", "libdrm")));
}};

// The compatibility guarantee. Anything that does not parse as a store
// coordinate proves nothing, so the caller keeps its previous behaviour.
UTest PayloadOwnership__UnparseablePathsProveNothing{"PayloadOwnership.UnparseablePathsProveNothing", [] {
    const char* paths[] = {
        "",
        "/usr/local/bin/tool",              // installed outside the store
        "/home/u/.xlings/bin",              // no xpkgs component
        "relative/path/without/xpkgs",
    };
    for (const auto* p : paths) {
        mcpplibs::mtest::test(std::format("{}", p)) = [&] {
        expect(!static_cast<bool>(xvm::payload_path_names_another_package(p, "compat", "libdrm")));
    };
    }
    expect(eq(std::size(paths), 4u));
}};

// An unnamespaced payload (`<store>/xpkgs/<name>/<version>`) is its own
// identity, and asking about it from a namespace is a genuine mismatch —
// but asking about it as unnamespaced is not.
UTest PayloadOwnership__UnnamespacedPayloadsCompareOnTheEmptyNamespace{"PayloadOwnership.UnnamespacedPayloadsCompareOnTheEmptyNamespace", [] {
    const auto bare = store_path("", "libdrm", "2.4.123");
    expect(!static_cast<bool>(xvm::payload_path_names_another_package(bare, "", "libdrm")));
    expect(static_cast<bool>(xvm::payload_path_names_another_package(bare, "compat",
                                                        "libdrm")));
}};

// Windows-written records reach a Linux reader with backslashes, and that
// record is exactly the one nothing else can identify — so the predicate must
// not start guessing there either.
UTest PayloadOwnership__SeparatorStyleDoesNotChangeTheAnswer{"PayloadOwnership.SeparatorStyleDoesNotChangeTheAnswer", [] {
    const std::string win =
        R"(C:\Users\u\.xlings\data\xpkgs\xim-x-libdrm\2.4.123)";
    expect(static_cast<bool>(xvm::payload_path_names_another_package(win, "compat", "libdrm")));
    expect(!static_cast<bool>(xvm::payload_path_names_another_package(win, "xim", "libdrm")));
}};

// A payload path pointing INTO the package (a bindir) still identifies it:
// coordinate_from_payload_path keeps the two components after `xpkgs` and
// discards the rest, and the DB stores bindirs.
UTest PayloadOwnership__BindirPathsStillIdentifyTheOwner{"PayloadOwnership.BindirPathsStillIdentifyTheOwner", [] {
    const auto bindir =
        store_path("xim", "libdrm", "2.4.123") + "/bin";
    expect(static_cast<bool>(xvm::payload_path_names_another_package(bindir, "compat", "libdrm")));
    expect(!static_cast<bool>(xvm::payload_path_names_another_package(bindir, "xim", "libdrm")));
}};

// ── recorded_owner: only what a record proves ────────────────────────────
//
// `owner_candidates` ends with guesses that its caller confirms against the
// catalog. Dispatch and `use` print on the error path with no catalog loaded,
// and 218 of 338 program names on a measured home are not package names -- so
// what they print has to come from a record or not be printed at all.
UTest RecordedOwner__ThePayloadPathNamesThePackageNotTheProgram{"RecordedOwner.ThePayloadPathNamesThePackageNotTheProgram", [] {
    xlings::xvm::VersionDB db;
    db["g++"].versions["11.5.0"].path =
        "/home/u/.xlings/data/xpkgs/xim-x-gcc/11.5.0/bin";
    const auto owner = xlings::xvm::recorded_owner(db, "g++", "11.5.0");
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(owner->canonical(), "xim:gcc@11.5.0"))
        << "`xlings install g++@11.5.0` cannot run; the path says who can";
}};

UTest RecordedOwner__TheRecordedProviderWinsOverThePath{"RecordedOwner.TheRecordedProviderWinsOverThePath", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["slang"].versions["0.1.3"];
    data.path = "/home/u/.xlings/data/xpkgs/xim-x-d2x/0.1.3/bin";
    data.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "xim:d2x", .providerVersion = "0.1.3",
        .group = "d2x", .rootTarget = "d2x", .rootVersion = "0.1.3",
    };
    const auto owner = xlings::xvm::recorded_owner(db, "slang", "0.1.3");
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(owner->canonical(), "xim:d2x@0.1.3"));
}};

UTest RecordedOwner__NoRecordIsNoAnswerNotAGuess{"RecordedOwner.NoRecordIsNoAnswerNotAGuess", [] {
    xlings::xvm::VersionDB db;
    // A self-managed tool: registered, but its path is not a store path.
    db["tool"].versions["1.0"].path = "/opt/self-managed/tool";
    expect(!static_cast<bool>(xlings::xvm::recorded_owner(db, "tool", "1.0").has_value()))
        << "the target's own name is the guess owner_candidates offers; "
           "recorded_owner must not";
    expect(!static_cast<bool>(xlings::xvm::recorded_owner(db, "absent", "1.0").has_value()));
    expect(!static_cast<bool>(xlings::xvm::recorded_owner(db, "tool", "9.9").has_value()));
}};

// ── a package's registration, and the identity a scope records ───────────

UTest RegistrationOfPackage__IsAnyOfItsCommandsWhenNoneHasItsName{"RegistrationOfPackage.IsAnyOfItsCommandsWhenNoneHasItsName", [] {
    using Found = std::optional<std::pair<std::string, std::string>>;
    xlings::xvm::VersionDB db;
    db["tldr"].versions["1.7.2"].path = "/home/u/.xlings/data/xpkgs/xim-x-tealdeer/1.7.2/bin";
    // Another package's command of the package's name is not its registration.
    db["tealdeer"].versions["acme:9.0.0"].path = "/home/u/.xlings/data/xpkgs/acme-x-suite/9.0.0/bin";
    db["gcc"].versions["16.1.0"].path = "/home/u/.xlings/data/xpkgs/xim-x-gcc/16.1.0/bin";
    db["g++"].versions["16.1.0"].path = "/home/u/.xlings/data/xpkgs/xim-x-gcc/16.1.0/bin";
    expect(xlings::xvm::registration_of_package(db, "xim:tealdeer", "1.7.2") == Found{{"tldr", "1.7.2"}});
    expect(xlings::xvm::registration_of_package(db, "gcc", "16.1.0") == Found{{"gcc", "16.1.0"}}) << "its own name first";
    expect(!xlings::xvm::registration_of_package(db, "xim:tealdeer", "1.7.1").has_value());
    expect(!xlings::xvm::registration_of_package(db, "xim:plain", "1.0.0").has_value());
}};

UTest CoordinateFromIdentity__NamesThePayloadsPlaceInTheStore{"CoordinateFromIdentity.NamesThePayloadsPlaceInTheStore", [] {
    const auto of = [](std::string_view identity) {
        const auto read = xlings::xvm::coordinate_from_identity(identity);
        return read ? read->store_key() : std::string("none");
    };
    expect(eq(of("xim:gcc@16.1.0"), std::string("xim-x-gcc/16.1.0")));
    expect(eq(of("intel:duo@3.0.0-rc.1"), std::string("intel-x-duo/3.0.0-rc.1")));
    for (const auto* none : {"", "gcc", "@1.0", "gcc@", "xim:@1.0"}) expect(eq(of(none), std::string("none"))) << none;
    const auto bare = xlings::xvm::coordinate_from_identity("gcc@16.1.0");
    const auto named = xlings::xvm::coordinate_from_identity("xim:gcc@16.1.0");
    expect(fatal(bare.has_value() && named.has_value()));
    expect(bare->same_as(*named) && !bare->same_as(*xlings::xvm::coordinate_from_identity("intel:gcc@16.1.0")));
}};
