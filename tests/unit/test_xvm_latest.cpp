import std;
import xlings.core.xvm.db;
import xlings.core.xvm.types;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using namespace xlings::xvm;

// Regression: `xlings use <t> latest` must pick the highest *numeric* version,
// stripping the "<scope>:" prefix. A bootstrap "local:0.4.47" must NOT beat a
// higher real release "0.4.52" (the bug that left `xlings self update` on the
// old local version because lexicographic "local:..." > "0.4.52").
UTest XvmLatest__PrefersHigherReleaseOverLocalScope{"XvmLatest.PrefersHigherReleaseOverLocalScope", [] {
    std::map<std::string, VData> v;
    v["0.4.40"];
    v["0.4.52"];
    v["local:0.4.47"];
    expect(eq(pick_highest_version(v), "0.4.52"));
}};

UTest XvmLatest__LocalScopeWinsOnlyWhenActuallyHighest{"XvmLatest.LocalScopeWinsOnlyWhenActuallyHighest", [] {
    std::map<std::string, VData> v;
    v["0.4.40"];
    v["local:0.4.99"];
    expect(eq(pick_highest_version(v), "local:0.4.99"));
}};

// Another index's package with this command is another package: its higher version is not the later one of this.
UTest XvmLatest__AnotherIndexsPackageIsNotALaterVersion{"XvmLatest.AnotherIndexsPackageIsNotALaterVersion", clause{"PKG-BARE-NAME"}, [] {
    std::map<std::string, VData> v;
    v["1.0.0"];
    v["intel:3.0.0"];
    expect(eq(pick_highest_version(v), "1.0.0"));
    v.erase("1.0.0");
    v["intel:2.0.0"];
    expect(eq(pick_highest_version(v), "intel:3.0.0"));
}};

UTest XvmLatest__PlainNumericOrdering{"XvmLatest.PlainNumericOrdering", [] {
    std::map<std::string, VData> v;
    v["0.4.9"];
    v["0.4.52"];
    v["0.4.10"];
    expect(eq(pick_highest_version(v), "0.4.52"));  // numeric, not lexicographic
}};
