// Unit tests for owner-anchored shim dispatch (0.4.48).
// Design: .agents/docs/2026-06-04-shim-owner-anchoring-design.md
import std;
import xlings.core.xvm.shim;
import xlings.core.xvm.db;
import xlings.core.home_identity;
import luban.platform;

import mcpplibs.os;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace cap = luban::testkit::cap;
namespace fs = std::filesystem;

namespace {

constexpr const char* kXlingsBin = mcpplibs::os::is_windows ? "xlings.exe" : "xlings";

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path()
             / ("xlings-anchor-test-" + std::to_string(
                   std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void touch(const fs::path& p, std::string_view content = "x") {
    fs::create_directories(p.parent_path());
    std::ofstream os(p);
    os << content;
}

// Build a minimal structural home at `root`: .xlings.json + bin/xlings +
// subos/default/bin. Returns the subos bin dir.
fs::path make_home(const fs::path& root, std::string_view versionsJson = "{}") {
    touch(root / ".xlings.json",
          std::string("{ \"activeSubos\": \"default\", \"versions\": ")
              + std::string(versionsJson) + " }");
    touch(root / "bin" / kXlingsBin);
    auto bin = root / "subos" / "default" / "bin";
    fs::create_directories(bin);
    return bin;
}

} // namespace

// ── home_identity::is_home ───────────────────────────────────────────
UTest ShimAnchorHomeRoot__RealHomeMatches{"ShimAnchorHomeRoot.RealHomeMatches", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    make_home(home);
    expect(static_cast<bool>(xlings::home_identity::is_home(home)));
}};

UTest ShimAnchorHomeRoot__SubosDirDoesNotMatch{"ShimAnchorHomeRoot.SubosDirDoesNotMatch", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    make_home(home);
    // subos/current carries a workspace .xlings.json and (as a shim) a
    // bin/xlings — but it has no subos/ inside it.
    auto current = home / "subos" / "current";
    touch(current / ".xlings.json", "{ \"workspace\": {} }");
    touch(current / "bin" / kXlingsBin);
    expect(!static_cast<bool>(xlings::home_identity::is_home(current)));
}};

// #617: every SubOS now has an empty `subos/` of its own, so a SubOS carries
// the whole legacy layout. It is still not a home -- with the parent marked,
// and with the parent recognised only by its layout.
UTest ShimAnchorHomeRoot__SubosWithItsOwnSubosDirIsNotAHome{"ShimAnchorHomeRoot.SubosWithItsOwnSubosDirIsNotAHome", [] {
    TempDir tmp;
    for (bool marked : {false, true}) {
        auto home = tmp.path / (marked ? "marked" : "legacy");
        make_home(home);
        if (marked) expect(fatal(static_cast<bool>(xlings::home_identity::write_marker(home))));
        auto sub = home / "subos" / "v615";
        touch(sub / ".xlings.json", "{ \"workspace\": {} }");
        touch(sub / "bin" / kXlingsBin);
        fs::create_directories(sub / "subos");
        expect(!static_cast<bool>(xlings::home_identity::is_home(sub))) << "marked=" << marked;
        expect(static_cast<bool>(xlings::home_identity::is_home(home))) << "marked=" << marked;
    }
}};

UTest ShimAnchorHomeRoot__ProjectStateDirDoesNotMatch{"ShimAnchorHomeRoot.ProjectStateDirDoesNotMatch", [] {
    TempDir tmp;
    // <project>/.xlings has subos/ but no bin/xlings — a project state
    // dir owns no payloads and must never anchor a shim.
    auto state = tmp.path / "project" / ".xlings";
    touch(state / ".xlings.json", "{}");
    fs::create_directories(state / "subos" / "_" / "bin");
    expect(!static_cast<bool>(xlings::home_identity::is_home(state)));
}};

// The marker alone makes a home, whatever the layout; a legacy home is adopted
// once and keeps its identity.
UTest ShimAnchorHomeRoot__MarkerIsTheDeclarationAndAdoptionWritesItOnce{"ShimAnchorHomeRoot.MarkerIsTheDeclarationAndAdoptionWritesItOnce", [] {
    TempDir tmp;
    auto bare = tmp.path / "bare";
    fs::create_directories(bare);
    expect(!static_cast<bool>(xlings::home_identity::is_home(bare)));
    expect(fatal(static_cast<bool>(xlings::home_identity::write_marker(bare))));
    expect(static_cast<bool>(xlings::home_identity::is_home(bare)));

    auto legacy = tmp.path / "legacy";
    make_home(legacy);
    expect(!static_cast<bool>(xlings::home_identity::has_marker(legacy)));
    expect(static_cast<bool>(xlings::home_identity::adopt_legacy_home(legacy)));
    expect(fatal(static_cast<bool>(xlings::home_identity::has_marker(legacy))));
    std::ifstream first(xlings::home_identity::marker_path(legacy));
    const std::string before{std::istreambuf_iterator<char>(first), {}};
    expect(static_cast<bool>(xlings::home_identity::adopt_legacy_home(legacy)));
    std::ifstream second(xlings::home_identity::marker_path(legacy));
    const std::string after{std::istreambuf_iterator<char>(second), {}};
    expect(eq(before, after));

    // A SubOS is never adopted, whatever it contains.
    auto sub = legacy / "subos" / "s1";
    touch(sub / ".xlings.json", "{}");
    touch(sub / "bin" / kXlingsBin);
    fs::create_directories(sub / "subos");
    expect(!static_cast<bool>(xlings::home_identity::adopt_legacy_home(sub)));
    expect(!static_cast<bool>(xlings::home_identity::has_marker(sub)));
}};

// ── resolve_owner_home ───────────────────────────────────────────────
UTest ShimAnchorOwner__ShimInSubosBinAnchorsToHome{"ShimAnchorOwner.ShimInSubosBinAnchorsToHome", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    auto bin = make_home(home);
    auto shim = bin / "tool";
    touch(shim);

    auto owner = xlings::xvm::resolve_owner_home(shim);
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(fs::weakly_canonical(*owner), fs::weakly_canonical(home)));
}};

UTest ShimAnchorOwner__NestedHomeAnchorsToInnermost{"ShimAnchorOwner.NestedHomeAnchorsToInnermost", [] {
    TempDir tmp;
    auto outer = tmp.path / "outer";
    make_home(outer);
    auto inner = outer / "data" / "xpkgs" / "xim-x-embed" / "0.0.1" / "registry";
    auto innerBin = make_home(inner);
    auto shim = innerBin / "tool";
    touch(shim);

    auto owner = xlings::xvm::resolve_owner_home(shim);
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(fs::weakly_canonical(*owner), fs::weakly_canonical(inner)));
}};

UTest ShimAnchorOwner__OrphanShimHasNoOwner{"ShimAnchorOwner.OrphanShimHasNoOwner", [] {
    TempDir tmp;
    auto shim = tmp.path / "loose" / "tool";
    touch(shim);
    // Walks up into the temp dir and beyond — no home signature anywhere
    // on the way (the walk stops at filesystem root).
    auto owner = xlings::xvm::resolve_owner_home(shim);
    expect(!static_cast<bool>(owner.has_value()));
}};

UTest ShimAnchorOwner__ABareNameIsTheShimOnPathNotTheEntrysHome{"ShimAnchorOwner.ABareNameIsTheShimOnPathNotTheEntrysHome", [] {
    // Part 2 J48: a user's view runs the system's xlings through shims of its
    // own; a shell gives argv[0] as the bare name, and the entry's home (the
    // system's) answered for the shim.
    if constexpr (os::is_windows) skip("shims are not links on Windows");
    TempDir tmp;
    auto system = tmp.path / "system";
    make_home(system);
    auto view = tmp.path / "view";
    auto viewBin = make_home(view);
    fs::create_symlink(system / "bin" / kXlingsBin, viewBin / "tool");
    const char* before = std::getenv("PATH");
    const std::string saved = before ? before : "";
    luban::platform::set_env_variable("PATH", viewBin.string() + ":" + saved);
    auto owner = xlings::xvm::resolve_owner_home("tool");
    luban::platform::set_env_variable("PATH", saved);
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(fs::weakly_canonical(*owner), fs::weakly_canonical(view)));
}};

// ── home_knows_program ───────────────────────────────────────────────
UTest ShimAnchorKnows__DirectKeyMatch{"ShimAnchorKnows.DirectKeyMatch", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    make_home(home, R"({
        "git": { "type": "program",
                 "versions": { "2.51.1": { "path": "data/xpkgs/g" } } }
    })");
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home, "git")));
    expect(!static_cast<bool>(xlings::xvm::home_knows_program(home, "python")));
}};

UTest ShimAnchorKnows__FilenameStemMatch{"ShimAnchorKnows.FilenameStemMatch", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    // The file carries the suffix this system gives a program (none but on Windows).
    make_home(home, std::format(R"({{
        "python3": {{ "type": "program", "filename": "python{}",
                     "versions": {{ "3.12.0": {{ "path": "data/xpkgs/p" }} }} }}
    }})", luban::platform::exe_suffix()));
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home, "python")));
}};

UTest ShimAnchorKnows__EmptyVersionsIsNotAHit{"ShimAnchorKnows.EmptyVersionsIsNotAHit", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    make_home(home, R"({ "git": { "type": "program", "versions": {} } })");
    expect(!static_cast<bool>(xlings::xvm::home_knows_program(home, "git")));
}};

UTest ShimAnchorKnows__MissingConfigIsNotAHit{"ShimAnchorKnows.MissingConfigIsNotAHit", [] {
    TempDir tmp;
    expect(!static_cast<bool>(xlings::xvm::home_knows_program(tmp.path / "nope", "git")));
}};

// ── resolve_dispatch_home (chain ordering) ───────────────────────────

namespace {

struct EnvGuard {
    std::string key;
    std::string old;
    EnvGuard(const std::string& k, const std::string& v) : key(k) {
        if (const char* o = std::getenv(k.c_str())) old = o;
        luban::platform::set_env_variable(k, v);
    }
    ~EnvGuard() { luban::platform::set_env_variable(key, old); }
};

} // namespace

UTest ShimAnchorChain__OwnerWinsOverEnv{"ShimAnchorChain.OwnerWinsOverEnv", [] {
    TempDir tmp;
    auto ownerHome = tmp.path / "owner";
    auto ownerBin = make_home(ownerHome, R"({
        "tool": { "type": "program",
                  "versions": { "1.0.0": { "path": "data/xpkgs/t" } } }
    })");
    auto envHome = tmp.path / "env";
    make_home(envHome, R"({
        "tool": { "type": "program",
                  "versions": { "9.9.9": { "path": "data/xpkgs/t" } } }
    })");
    auto shim = ownerBin / "tool";
    touch(shim);

    EnvGuard g1("XLINGS_HOME", envHome.string());
    EnvGuard g2("XLINGS_SHIM_ANCHOR", "");
    auto chosen = xlings::xvm::resolve_dispatch_home(
        "tool", shim.string().c_str());
    expect(fatal(static_cast<bool>(chosen.has_value())));
    expect(eq(fs::weakly_canonical(*chosen), fs::weakly_canonical(ownerHome)));
}};

UTest ShimAnchorChain__EnvFallbackWhenOwnerDoesNotKnow{"ShimAnchorChain.EnvFallbackWhenOwnerDoesNotKnow", [] {
    TempDir tmp;
    auto ownerHome = tmp.path / "owner";
    auto ownerBin = make_home(ownerHome, "{}");
    auto envHome = tmp.path / "env";
    make_home(envHome, R"({
        "tool": { "type": "program",
                  "versions": { "1.0.0": { "path": "data/xpkgs/t" } } }
    })");
    auto shim = ownerBin / "tool";
    touch(shim);

    EnvGuard g1("XLINGS_HOME", envHome.string());
    EnvGuard g2("XLINGS_SHIM_ANCHOR", "");
    auto chosen = xlings::xvm::resolve_dispatch_home(
        "tool", shim.string().c_str());
    expect(fatal(static_cast<bool>(chosen.has_value())));
    expect(eq(fs::weakly_canonical(*chosen), fs::weakly_canonical(envHome)));
}};

UTest ShimAnchorChain__OwnerBoundOnTotalMiss{"ShimAnchorChain.OwnerBoundOnTotalMiss", [] {
    TempDir tmp;
    auto ownerHome = tmp.path / "owner";
    auto ownerBin = make_home(ownerHome, "{}");
    auto shim = ownerBin / "tool";
    touch(shim);

    EnvGuard g1("XLINGS_HOME", "");
    EnvGuard g2("XLINGS_SHIM_ANCHOR", "");
    auto chosen = xlings::xvm::resolve_dispatch_home(
        "tool", shim.string().c_str());
    // Nothing knows the tool → bind to the owner so the error names the
    // home this shim belongs to.
    expect(fatal(static_cast<bool>(chosen.has_value())));
    expect(eq(fs::weakly_canonical(*chosen), fs::weakly_canonical(ownerHome)));
}};

UTest ShimAnchorChain__LegacyModeDisablesAnchoring{"ShimAnchorChain.LegacyModeDisablesAnchoring", [] {
    TempDir tmp;
    auto ownerHome = tmp.path / "owner";
    auto ownerBin = make_home(ownerHome, R"({
        "tool": { "type": "program",
                  "versions": { "1.0.0": { "path": "data/xpkgs/t" } } }
    })");
    auto shim = ownerBin / "tool";
    touch(shim);

    EnvGuard g("XLINGS_SHIM_ANCHOR", "legacy");
    auto chosen = xlings::xvm::resolve_dispatch_home(
        "tool", shim.string().c_str());
    expect(!static_cast<bool>(chosen.has_value()));
}};

// #617: a shim in a SubOS that has a `subos/` of its own anchors to the home
// above it, not to the SubOS.
UTest ShimAnchorOwner__ShimInASubosWithItsOwnSubosDirAnchorsToTheHome{"ShimAnchorOwner.ShimInASubosWithItsOwnSubosDirAnchorsToTheHome", [] {
    TempDir tmp;
    auto home = tmp.path / "home";
    make_home(home);
    auto sub = home / "subos" / "v615";
    touch(sub / ".xlings.json", "{ \"workspace\": {} }");
    touch(sub / "bin" / kXlingsBin);
    fs::create_directories(sub / "subos");
    auto shim = sub / "bin" / "ninja";
    touch(shim);

    auto owner = xlings::xvm::resolve_owner_home(shim);
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(fs::weakly_canonical(*owner), fs::weakly_canonical(home)));
}};

// #624: a home nested under another home's SubOS keeps its own paths. The
// outer home's `subos/<name>/` segment precedes the inner home, and the path
// is the inner home's: normalising it for the inner home's active SubOS must
// leave it alone, while the inner home's own SubOS paths are still re-rooted.
UTest ShimAnchorOwner__NestedHomePathsAreNotReRootedByTheOuterSubos{"ShimAnchorOwner.NestedHomePathsAreNotReRootedByTheOuterSubos", [] {
    TempDir tmp;
    auto outer = tmp.path / ".xlings";
    make_home(outer);
    auto inner = outer / "subos" / "eco" / "work" / "mcpphome" / "registry";
    make_home(inner);
    const auto script = (inner / "data" / "xpkgs" / "xim-x-gcc-specs-config" / "0.0.1"
                         / "gcc-specs-config.lua").string();
    const auto innerActive = (inner / "subos" / "default").string();
    const auto alias = "xlings script " + script;
    expect(eq(xlings::xvm::normalize_subos_paths(alias, inner.string(), innerActive), alias));
    // The inner home's own SubOS path still follows the active SubOS.
    const auto baked = "--sysroot=" + (inner / "subos" / "old").string();
    expect(eq(xlings::xvm::normalize_subos_paths(baked, inner.string(), innerActive), "--sysroot=" + innerActive));
}};

// Deployment S (design part 2 §2.1): the home's entry is a link to a system
// package's binary outside every home. A shim's owner is where the SHIM is,
// not where its link chain ends -- resolving the chain anchored every shim of
// such a home to nothing.
UTest ShimAnchorOwner__AShimOfAHomeWhoseEntryIsASystemBinaryAnchorsToThatHome{"ShimAnchorOwner.AShimOfAHomeWhoseEntryIsASystemBinaryAnchorsToThatHome", [] {
    if constexpr (mcpplibs::os::is_windows) skip((std::ostringstream{} << "symlinked entries are POSIX").str());
    TempDir tmp;
    auto home = tmp.path / "home";
    auto bin = make_home(home);
    auto system = tmp.path / "usr" / "bin" / kXlingsBin;
    touch(system);
    fs::remove(home / "bin" / kXlingsBin);
    fs::create_symlink(system, home / "bin" / kXlingsBin);
    fs::create_symlink(fs::path("..") / ".." / ".." / "bin" / kXlingsBin, bin / "gcc");
    auto owner = xlings::xvm::resolve_owner_home(bin / "gcc");
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(fs::weakly_canonical(*owner), fs::weakly_canonical(home)));

    // A link from outside every home to that shim still reaches the home.
    auto outside = tmp.path / "elsewhere" / "gcc";
    fs::create_directories(outside.parent_path());
    fs::create_symlink(bin / "gcc", outside);
    owner = xlings::xvm::resolve_owner_home(outside);
    expect(fatal(static_cast<bool>(owner.has_value())));
    expect(eq(fs::weakly_canonical(*owner), fs::weakly_canonical(home)));
}};
