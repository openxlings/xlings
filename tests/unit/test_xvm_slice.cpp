// The part of a home's records one change reads (design 2026-12-29 §5): the same in a small home and in a large one, and
// closed -- whatever a release in it has to do with is in it.
import luban.testkit;
import std;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.slice;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace xvm = xlings::xvm;

namespace {

void add(xvm::VersionDB& db, const std::string& target, const std::string& package, const std::string& version,
         const std::string& kind = "program", const std::string& place = {}) {
    auto& info = db[target];
    info.type = kind;
    auto& data = info.versions[version];
    data.path = std::format("/home/x/.xlings/data/xpkgs/xim-x-{}/{}/bin", package, version);
    data.kind = kind;
    data.fileSrc = place.empty() ? "" : "share/" + target;
    data.fileDst = place;
}

// gcc and llvm both have `cc`, zlib and zlib-ng the same header; `others` packages have to do with none of them.
xvm::VersionDB home(int others) {
    auto db = xvm::empty_version_db();
    for (const auto* target : {"gcc", "g++", "cc"}) add(db, target, "gcc", "16.1.0");
    for (const auto* target : {"gcc", "g++", "cc"}) add(db, target, "gcc", "15.2.0");
    for (const auto* target : {"clang", "cc"}) add(db, target, "llvm", "23.1.3");
    add(db, "zlib.files.0", "zlib", "1.3.1", "files", "usr/include/zlib.h");
    add(db, "zlib-ng.files.0", "zlib-ng", "2.2.4", "files", "usr/include/zlib.h");
    add(db, "zlib-ng.files.1", "zlib-ng", "2.2.4", "files", "usr/include/zlib-ng.h");
    for (int i = 0; i != others; ++i) {
        const auto name = std::format("other-{}", i);
        add(db, name, name, "1.0.0");
        add(db, name + ".files.0", name, "1.0.0", "files", std::format("usr/share/{}", name));
    }
    return db;
}

using Targets = std::set<std::string>;

UTest TheSameInEveryHome_case{"VersionSlice.WhatAChangeReadsDoesNotGrowWithTheHome", tag{"area:xvm"}, clause{"STATE-BY-RELEASE"}, [] {
    const auto small = home(10), large = home(5000);
    const xvm::Neighbours few(small), many(large);
    for (const auto& change : std::vector<xvm::Neighbours::Change>{
             {.targets = {"clang"}}, {.packages = {"xim:gcc"}}, {.places = {"usr/include/zlib.h"}}, {.targets = {"new"}, .packages = {"xim:new"}}}) {
        const auto of_small = few.around(small, change);
        expect(of_small == many.around(large, change));
        expect(of_small.size() < 10u);
    }
}};

UTest WholeReleases_case{"VersionSlice.EveryReleaseInItIsInItWhole", tag{"area:xvm"}, clause{"STATE-BY-RELEASE"}, [] {
    const auto db = home(10);
    const xvm::Neighbours all(db);
    // The other package's `cc`, and with it the rest of that package, in both versions.
    expect(all.around(db, {.targets = {"clang"}}) == Targets{"cc", "clang", "g++", "gcc"});
    // Who has a place below the one that is taken has to do with it as well.
    const auto below = all.around(db, {.places = {"usr/include"}});
    expect(below.contains("zlib.files.0") && below.contains("zlib-ng.files.0") && below.contains("zlib-ng.files.1"));
    // And who is at a place of what the change names: zlib leaves the header to zlib-ng.
    expect(all.around(db, {.targets = {"zlib.files.0"}}) == Targets{"zlib-ng.files.0", "zlib-ng.files.1", "zlib.files.0"});
    const auto part = xvm::part_of(db, all.around(db, {.packages = {"xim:zlib"}}));
    expect(part.contains("zlib.files.0"));
    expect(part.at("zlib.files.0") == db.at("zlib.files.0"));
}};

UTest RegisteredSince_case{"VersionSlice.WhatWasRegisteredSinceIsFound", tag{"area:xvm"}, clause{"STATE-BY-RELEASE"}, [] {
    auto db = home(10);
    xvm::Neighbours all(db);
    add(db, "mold", "mold", "2.40.0");
    add(db, "cc", "mold", "2.40.0");
    all.add("mold", db.at("mold"));
    all.add("cc", db.at("cc"));
    const auto found = all.around(db, {.targets = {"mold"}});
    expect(found.contains("gcc") && found.contains("clang") && found.contains("mold"));
}};

// A script that python runs: its program is in python's directory, and in python's record with python's own.
UTest AProgramInAnothersDirectory_case{"VersionSlice.AProgramInAnotherPackagesDirectoryIsOfThatReleaseToo", tag{"area:xvm"}, clause{"STATE-BY-RELEASE"}, [] {
    auto db = home(10);
    for (const auto* target : {"python", "python3", "pip"}) add(db, target, "python", "3.15.0");
    xvm::Neighbours all(db);
    const xvm::Neighbours::Change change{.targets = {"meson"}, .packages = {"xim:meson"}};
    const auto before = all.around(db, change);
    expect(before == Targets{"meson"});

    add(db, "meson", "python", "3.15.0");
    db.at("meson").versions.at("3.15.0").bindingGroup = {.provider = "xim:meson", .providerVersion = "1.8.2", .group = "meson"};
    all.add(xvm::part_of(db, before));
    expect(all.whole(db, before) == Targets{"meson", "pip", "python", "python3"});
}};

}  // namespace
