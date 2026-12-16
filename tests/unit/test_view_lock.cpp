// xlings.lock (design 2026-12-15 D117, docs/specs/xlings-lock.md): the rows, their order and form, a
// declared package's closure going in and out, and the check a --locked install makes.
import luban.testkit;
import std;
import xlings.core.view.declaration;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace lock = xlings::view::lock;

namespace {

constexpr auto kLinux = "linux-x86_64";

lock::Node node_(std::string id, std::string version, std::vector<std::string> deps = {}) {
    return {.id = std::move(id), .version = std::move(version), .index = "xim@2026.12.14.2", .sha256 = "ab" + std::string(6, 'c'),
            .deps = std::move(deps)};
}

fs::path file_(std::string_view content) {
    const auto dir = fs::temp_directory_path() / std::format("xtest-lock-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    tk::write_file(dir / "xlings.lock", content);
    return dir / "xlings.lock";
}

}  // namespace

UTest ViewLock__AnAbsentLockIsEmptyAndAnUnreadableOneIsNamed{"ViewLock.AnAbsentLockIsEmptyAndAnUnreadableOneIsNamed", tag{"area:scope"}, clause{"SCOPE-LOCK"}, [] {
    const auto none = lock::read(fs::temp_directory_path() / "xtest-lock-absent" / "xlings.lock");
    expect(fatal(static_cast<bool>(none)));
    expect(none->rows.empty());
    const auto broken = lock::read(file_("[[package]\nid = 1\n"));
    expect(fatal(!static_cast<bool>(broken)));
    expect(ne(broken.error().find("xlings.lock:1"), std::string::npos)) << broken.error();
    expect(ne(broken.error().find("run `xlings install`"), std::string::npos)) << broken.error();
    const auto future = lock::read(file_("version = 2\n"));
    expect(fatal(!static_cast<bool>(future)));
    expect(ne(future.error().find("reads version 1"), std::string::npos)) << future.error();
    const auto bare = lock::read(file_("[[package]]\nid = \"xim:gcc\"\n"));
    expect(fatal(!static_cast<bool>(bare)));
    expect(ne(bare.error().find("needs id, version and platform"), std::string::npos)) << bare.error();
}};

UTest ViewLock__TheFileIsSortedAndFixedInForm{"ViewLock.TheFileIsSortedAndFixedInForm", tag{"area:scope"}, clause{"SCOPE-LOCK"}, [] {
    lock::Lock l;
    const std::vector<std::string> declared{"xim:gcc"};
    lock::record(l, kLinux, std::vector{node_("xim:gcc", "16.1.0", {"xim:glibc"}), node_("xim:glibc", "2.44.3")}, declared);
    const auto text = lock::render(l);
    expect(eq(text, std::string(R"(# Written by xlings; commit it with xlings.toml and do not edit it.
version = 1

[[package]]
id = "xim:gcc"
version = "16.1.0"
platform = "linux-x86_64"
index = "xim@2026.12.14.2"
sha256 = "abcccccc"

[[package]]
id = "xim:glibc"
version = "2.44.3"
platform = "linux-x86_64"
index = "xim@2026.12.14.2"
sha256 = "abcccccc"
dependency_of = ["xim:gcc"]
)")));
    // Read back, it is the same lock; written twice, the second write changes nothing.
    const auto f = file_(text);
    const auto again = lock::read(f);
    expect(fatal(static_cast<bool>(again)));
    expect(eq(*again, l));
    const auto written = lock::write(f, l);
    expect(fatal(static_cast<bool>(written)));
    expect(!*written);
}};

UTest ViewLock__ADeclaredPackagesClosureGoesInAndOut{"ViewLock.ADeclaredPackagesClosureGoesInAndOut", tag{"area:scope"}, clause{"SCOPE-LOCK"}, [] {
    lock::Lock l;
    // gcc and cmake are declared; both need glibc.
    lock::record(l, kLinux, std::vector{node_("xim:gcc", "16.1.0", {"xim:glibc"}), node_("xim:glibc", "2.44.3")},
                 std::vector<std::string>{"xim:gcc"});
    lock::record(l, kLinux, std::vector{node_("xim:cmake", "4.0.1", {"xim:glibc"}), node_("xim:glibc", "2.44.3")},
                 std::vector<std::string>{"xim:gcc", "xim:cmake"});
    expect(eq(l.rows.size(), std::size_t{3}));
    const auto* glibc = lock::find(l, "glibc", kLinux);   // `glibc` and `xim:glibc` are one package
    expect(fatal(glibc != nullptr));
    expect(eq(glibc->dependency_of, std::vector<std::string>{"xim:gcc", "xim:cmake"}));
    // gcc leaves the declaration: glibc stays for cmake, and gcc's own row goes.
    lock::forget(l, kLinux, "xim:gcc", std::vector<std::string>{"xim:cmake"});
    expect(eq(l.rows.size(), std::size_t{2}));
    expect(eq(lock::find(l, "glibc", kLinux)->dependency_of, std::vector<std::string>{"xim:cmake"}));
    expect(lock::find(l, "gcc", kLinux) == nullptr);
    // cmake too: nothing is left.
    lock::forget(l, kLinux, "cmake", {});
    expect(l.rows.empty());
}};

UTest ViewLock__AnotherPlatformAddsItsRowsAndLeavesTheRest{"ViewLock.AnotherPlatformAddsItsRowsAndLeavesTheRest", tag{"area:scope"}, clause{"SCOPE-LOCK"}, [] {
    lock::Lock l;
    const std::vector<std::string> declared{"xim:gcc"};
    lock::record(l, kLinux, std::vector{node_("xim:gcc", "16.1.0")}, declared);
    const auto before = l;
    lock::record(l, "macosx-arm64", std::vector{node_("xim:gcc", "16.1.0")}, declared);
    expect(eq(l.rows.size(), std::size_t{2}));
    expect(eq(*lock::find(l, "xim:gcc", kLinux), *lock::find(before, "xim:gcc", kLinux)));
    const auto d = lock::diff(before, l);
    expect(eq(d.added, 1));
    expect(eq(d.removed, 0));
    expect(eq(d.changed, 0));
    // A new version of the same package on one platform is a change, not an addition.
    lock::record(l, kLinux, std::vector{node_("xim:gcc", "16.2.0")}, declared);
    const auto e = lock::diff(before, l);
    expect(eq(e.changed, 1));
    expect(eq(e.added, 1));
}};

UTest ViewLock__TheCheckNamesWhatTheDeclarationChangedOrMisses{"ViewLock.TheCheckNamesWhatTheDeclarationChangedOrMisses", tag{"area:scope"}, clause{"SCOPE-LOCK"}, [] {
    lock::Lock l;
    lock::record(l, kLinux, std::vector{node_("xim:gcc", "16.1.0")}, std::vector<std::string>{"xim:gcc"});
    const std::vector<lock::Declared> ok{{"gcc", "^16"}, {"xim:gcc", "16.1.0"}};
    expect(lock::check(l, kLinux, ok).empty());
    // A constraint the locked version no longer meets.
    const auto moved = lock::check(l, kLinux, std::vector<lock::Declared>{{"gcc", "^17"}});
    expect(fatal(eq(moved.size(), std::size_t{1})));
    expect(eq(static_cast<int>(moved[0].kind), static_cast<int>(lock::Problem::Kind::Unsatisfied)));
    expect(eq(moved[0].why, std::string("declaration changed: gcc ^17 is locked at 16.1.0")));
    // A package the declaration added.
    const auto added = lock::check(l, kLinux, std::vector<lock::Declared>{{"gcc", "16"}, {"cmake", "4"}});
    expect(fatal(eq(added.size(), std::size_t{1})));
    expect(eq(static_cast<int>(added[0].kind), static_cast<int>(lock::Problem::Kind::NoRow)));
    expect(eq(added[0].why, std::string("declaration changed: cmake")));
    // A platform the lock has no rows for.
    const auto other = lock::check(l, "macosx-arm64", ok);
    expect(fatal(!other.empty()));
    expect(eq(static_cast<int>(other[0].kind), static_cast<int>(lock::Problem::Kind::NoPlatform)));
    expect(eq(other[0].why, std::string("no rows for macosx-arm64")));
    // The version the lock keeps for a declared package, and what a resolver is told to keep.
    expect(eq(lock::pinned(l, kLinux, {"gcc", "^16"}).value_or(""), std::string("16.1.0")));
    expect(!lock::pinned(l, kLinux, {"gcc", "^17"}).has_value());
    expect(eq(lock::pins(l, kLinux).at("gcc"), std::string("16.1.0")));
}};
