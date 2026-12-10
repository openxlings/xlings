import std;
import xlings.core.version_order;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using namespace xlings::version_order;

Suite VersionOrder__FourComponentRevisionIsNumeric{"VersionOrder.FourComponentRevisionIsNumeric", [] {
    expect(static_cast<bool>(compare("2026.8.3.10", "2026.8.3.9") > 0));
    expect(static_cast<bool>(compare("2026.8.3.2", "2026.8.3.10") < 0));
}};

Suite VersionOrder__SemanticVersionsRemainNumeric{"VersionOrder.SemanticVersionsRemainNumeric", [] {
    std::vector<std::string> versions{"0.0.9", "0.0.100", "0.0.11"};
    sort_desc(versions);
    expect(eq(versions, (std::vector<std::string>{"0.0.100", "0.0.11", "0.0.9"})));
}};

Suite VersionOrder__MissingNumericComponentsCompareAsZero{"VersionOrder.MissingNumericComponentsCompareAsZero", [] {
    expect(static_cast<bool>(compare("1.2", "1.2.0") == 0));
    expect(static_cast<bool>(compare("1.2", "1.2.1") < 0));
}};

Suite VersionOrder__NonVersionsSortDeterministicallyAfterVersions{"VersionOrder.NonVersionsSortDeterministicallyAfterVersions", [] {
    std::vector<std::string> versions{
        "res_versioned", "latest", "2.0.0", "1.0.0"};
    sort_desc(versions);
    expect(eq(versions[0], "2.0.0"));
    expect(eq(versions[1], "1.0.0"));
    expect(eq(versions[2], "res_versioned"));
    expect(eq(versions[3], "latest"));
}};

Suite VersionOrder__ResourceSentinelsAreInternal{"VersionOrder.ResourceSentinelsAreInternal", [] {
    expect(static_cast<bool>(is_internal_key("res_versioned")));
    expect(!static_cast<bool>(is_internal_key("2026.8.3.1")));
    expect(!static_cast<bool>(is_internal_key("latest")));
}};
