import std;
import xlings.core.semver;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using namespace xlings::semver;

// ── Parse ──
Suite SemverParse__ThreeComponents{"SemverParse.ThreeComponents", [] {
    auto v = parse("15.1.0");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->major, 15));
    expect(eq(v->minor, 1));
    expect(eq(v->patch, 0));
    expect(eq(v->components, 3));
    expect(static_cast<bool>(v->prerelease.empty()));
}};

Suite SemverParse__TwoComponents{"SemverParse.TwoComponents", [] {
    auto v = parse("15.1");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->major, 15));
    expect(eq(v->minor, 1));
    expect(eq(v->patch, 0));
    expect(eq(v->components, 2));
}};

Suite SemverParse__OneComponent{"SemverParse.OneComponent", [] {
    auto v = parse("15");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->major, 15));
    expect(eq(v->components, 1));
}};

Suite SemverParse__Prerelease{"SemverParse.Prerelease", [] {
    auto v = parse("1.3.3-beta.1");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->major, 1));
    expect(eq(v->minor, 3));
    expect(eq(v->patch, 3));
    expect(eq(v->prerelease, "beta.1"));
}};

Suite SemverParse__LargeNumbers{"SemverParse.LargeNumbers", [] {
    auto v = parse("2026.5.7");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->major, 2026));
    expect(eq(v->minor, 5));
    expect(eq(v->patch, 7));
}};

Suite SemverParse__Empty{"SemverParse.Empty", [] {
    expect(!static_cast<bool>(parse("").has_value()));
}};

Suite SemverParse__Letters{"SemverParse.Letters", [] {
    expect(!static_cast<bool>(parse("abc").has_value()));
    expect(!static_cast<bool>(parse("gcc-15").has_value()));
}};

// ── Compare ──
Suite SemverCompare__NumericCorrect{"SemverCompare.NumericCorrect", [] {
    // The bug: lexicographic "9.0" > "15.0", but numeric 9 < 15
    expect(lt(compare("9.0.0", "15.0.0"), 0));
    expect(gt(compare("15.0.0", "9.0.0"), 0));
}};

Suite SemverCompare__BasicOrdering{"SemverCompare.BasicOrdering", [] {
    expect(lt(compare("1.0.0", "2.0.0"), 0));
    expect(lt(compare("1.0.0", "1.1.0"), 0));
    expect(lt(compare("1.0.0", "1.0.1"), 0));
    expect(eq(compare("1.0.0", "1.0.0"), 0));
}};

Suite SemverCompare__PrereleaseIsLower{"SemverCompare.PrereleaseIsLower", [] {
    // semver: 1.0.0-beta < 1.0.0
    expect(lt(compare("1.0.0-beta", "1.0.0"), 0));
    expect(gt(compare("1.0.0", "1.0.0-beta"), 0));
}};

Suite SemverCompare__PrereleaseOrdering{"SemverCompare.PrereleaseOrdering", [] {
    expect(lt(compare("1.0.0-alpha", "1.0.0-beta"), 0));
    expect(lt(compare("1.0.0-beta.1", "1.0.0-beta.2"), 0));
}};

// ── SortDesc ──
Suite SemverSort__DescendingOrder{"SemverSort.DescendingOrder", [] {
    std::vector<std::string> versions = {"1.0.0", "15.1.0", "9.4.0", "2.39", "15.0.0"};
    sort_desc(versions);
    expect(fatal(eq(versions.size(), 5)));
    expect(eq(versions[0], "15.1.0"));
    expect(eq(versions[1], "15.0.0"));
    expect(eq(versions[2], "9.4.0"));
    expect(eq(versions[3], "2.39"));
    expect(eq(versions[4], "1.0.0"));
}};

// ── Range parsing ──
Suite SemverRange__ExactThreeComponent{"SemverRange.ExactThreeComponent", [] {
    auto r = parse_range("15.1.0");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("15.1.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("15.1.1"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("15.0.0"), *r)));
}};

Suite SemverRange__PrefixOneComponent{"SemverRange.PrefixOneComponent", [] {
    // "15" → [15.0.0, 16.0.0)
    auto r = parse_range("15");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("15.0.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("15.1.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("15.99.99"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("14.9.9"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("16.0.0"), *r)));
}};

Suite SemverRange__PrefixTwoComponent{"SemverRange.PrefixTwoComponent", [] {
    // "15.1" → [15.1.0, 15.2.0)
    auto r = parse_range("15.1");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("15.1.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("15.1.5"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("15.0.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("15.2.0"), *r)));
}};

Suite SemverRange__Caret{"SemverRange.Caret", [] {
    // ^1.2.3 → [1.2.3, 2.0.0)
    auto r = parse_range("^1.2.3");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.2.3"), *r)));
    expect(static_cast<bool>(satisfies(*parse("1.9.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("1.2.2"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("2.0.0"), *r)));
}};

Suite SemverRange__CaretZeroMajor{"SemverRange.CaretZeroMajor", [] {
    // ^0.2.3 → [0.2.3, 0.3.0)
    auto r = parse_range("^0.2.3");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("0.2.3"), *r)));
    expect(static_cast<bool>(satisfies(*parse("0.2.9"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("0.3.0"), *r)));
}};

Suite SemverRange__Tilde{"SemverRange.Tilde", [] {
    // ~1.2.3 → [1.2.3, 1.3.0)
    auto r = parse_range("~1.2.3");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.2.3"), *r)));
    expect(static_cast<bool>(satisfies(*parse("1.2.9"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("1.3.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("1.2.2"), *r)));
}};

Suite SemverRange__Gte{"SemverRange.Gte", [] {
    auto r = parse_range(">=1.0.0");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.0.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("2.0.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("0.9.9"), *r)));
}};

Suite SemverRange__Lt{"SemverRange.Lt", [] {
    auto r = parse_range("<2.0.0");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.9.9"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("2.0.0"), *r)));
}};

Suite SemverRange__CombinedGteLt{"SemverRange.CombinedGteLt", [] {
    // ">=1.0.0 <2.0.0"
    auto r = parse_range(">=1.0.0 <2.0.0");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.0.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("1.5.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("0.9.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("2.0.0"), *r)));
}};

Suite SemverRange__Wildcard{"SemverRange.Wildcard", [] {
    // "1.2.*" → [1.2.0, 1.3.0)
    auto r = parse_range("1.2.*");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.2.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("1.2.5"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("1.3.0"), *r)));
}};

Suite SemverRange__WildcardMajor{"SemverRange.WildcardMajor", [] {
    // "1.*" → [1.0.0, 2.0.0)
    auto r = parse_range("1.*");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(satisfies(*parse("1.0.0"), *r)));
    expect(static_cast<bool>(satisfies(*parse("1.99.0"), *r)));
    expect(!static_cast<bool>(satisfies(*parse("2.0.0"), *r)));
}};

// ── SelectBest ──
Suite SemverSelectBest__BasicSelection{"SemverSelectBest.BasicSelection", [] {
    std::vector<std::string> available = {"13.1.0", "14.2.0", "15.1.0", "16.1.0", "latest"};
    expect(eq(select_best(available, "15"), "15.1.0"));
    expect(eq(select_best(available, "^14.0.0"), "14.2.0"));
    expect(eq(select_best(available, ">=15.0.0"), "16.1.0"));
    expect(eq(select_best(available, ">=15.0.0 <16.0.0"), "15.1.0"));
}};

Suite SemverSelectBest__NoMatch{"SemverSelectBest.NoMatch", [] {
    std::vector<std::string> available = {"1.0.0", "2.0.0"};
    expect(eq(select_best(available, ">=3.0.0"), ""));
}};

Suite SemverSelectBest__SkipsLatest{"SemverSelectBest.SkipsLatest", [] {
    std::vector<std::string> available = {"latest", "1.0.0"};
    expect(eq(select_best(available, ">=1.0.0"), "1.0.0"));
}};

Suite SemverSelectBest__NumericNotLexicographic{"SemverSelectBest.NumericNotLexicographic", [] {
    // Regression: lexicographic "9.4.0" > "15.1.0"
    std::vector<std::string> available = {"9.4.0", "15.1.0", "11.5.0"};
    expect(eq(select_best(available, ">=1.0.0"), "15.1.0"));
}};

// ── ToString ──
Suite SemverToString__RoundTrip{"SemverToString.RoundTrip", [] {
    expect(eq(to_string(*parse("15.1.0")), "15.1.0"));
    expect(eq(to_string(*parse("15.1")), "15.1"));
    expect(eq(to_string(*parse("15")), "15"));
    expect(eq(to_string(*parse("1.3.3-beta.1")), "1.3.3-beta.1"));
}};

// ── SatisfiesExpr ──
//
// The predicate that decides whether an install happens at all: "is the
// version already active good enough for this dependency?"
Suite SemverSatisfiesExpr__EmptyConstraintAcceptsAnything{"SemverSatisfiesExpr.EmptyConstraintAcceptsAnything", [] {
    // A dependency written `xim:mcpp` asks for *some* mcpp, not the newest.
    expect(static_cast<bool>(satisfies_expr("1.0.0", "")));
    expect(static_cast<bool>(satisfies_expr("2026.7.31.2", "")));
    expect(static_cast<bool>(satisfies_expr("15.1.0-musl", "")));
    expect(static_cast<bool>(satisfies_expr("anything", "   ")));
}};

Suite SemverSatisfiesExpr__EmptyVersionSatisfiesNothingConcrete{"SemverSatisfiesExpr.EmptyVersionSatisfiesNothingConcrete", [] {
    expect(!static_cast<bool>(satisfies_expr("", "1.0.0")));
    expect(static_cast<bool>(satisfies_expr("", "")));
}};

Suite SemverSatisfiesExpr__ExactPin{"SemverSatisfiesExpr.ExactPin", [] {
    expect(static_cast<bool>(satisfies_expr("2.39", "2.39")));
    expect(!static_cast<bool>(satisfies_expr("2.38", "2.39")));
    // A flavor tag is a different version, not the same one.
    expect(!static_cast<bool>(satisfies_expr("15.1.0-musl", "15.1.0")));
}};

Suite SemverSatisfiesExpr__BarePrefixIsARange{"SemverSatisfiesExpr.BarePrefixIsARange", [] {
    expect(static_cast<bool>(satisfies_expr("3.11.4", "3")));
    expect(static_cast<bool>(satisfies_expr("3.0.0", "3")));
    expect(!static_cast<bool>(satisfies_expr("4.0.0", "3")));
    expect(!static_cast<bool>(satisfies_expr("2.9.9", "3")));
}};

Suite SemverSatisfiesExpr__PrefixDoesNotMatchAcrossComponentBoundary{"SemverSatisfiesExpr.PrefixDoesNotMatchAcrossComponentBoundary", [] {
    // The bug a plain starts_with test has: "1.1" must not accept "1.10".
    expect(!static_cast<bool>(satisfies_expr("1.10.0", "1.1")));
    expect(static_cast<bool>(satisfies_expr("1.1.9", "1.1")));
}};

Suite SemverSatisfiesExpr__Operators{"SemverSatisfiesExpr.Operators", [] {
    expect(static_cast<bool>(satisfies_expr("1.5.0", "^1.2.3")));
    expect(!static_cast<bool>(satisfies_expr("2.0.0", "^1.2.3")));
    expect(static_cast<bool>(satisfies_expr("1.2.9", "~1.2.3")));
    expect(!static_cast<bool>(satisfies_expr("1.3.0", "~1.2.3")));
    expect(static_cast<bool>(satisfies_expr("1.5.0", ">=1.0.0 <2.0.0")));
    expect(!static_cast<bool>(satisfies_expr("2.5.0", ">=1.0.0 <2.0.0")));
    expect(static_cast<bool>(satisfies_expr("1.2.7", "1.2.*")));
}};

Suite SemverSatisfiesExpr__FourComponentReleaseStampsFallBackToPrefix{"SemverSatisfiesExpr.FourComponentReleaseStampsFallBackToPrefix", [] {
    // xlings' own releases carry four components, which `parse` rejects.
    // Rejecting them here would turn "already satisfied" into "install the
    // latest" for the packages that ship most often.
    expect(static_cast<bool>(satisfies_expr("2026.7.31.2", "2026.7.31.2")));
    expect(static_cast<bool>(satisfies_expr("2026.7.31.2", "2026.7.31")));
    expect(static_cast<bool>(satisfies_expr("2026.7.31.2", "2026.7")));
    expect(!static_cast<bool>(satisfies_expr("2026.7.31.2", "2026.7.30")));
    expect(!static_cast<bool>(satisfies_expr("2026.7.3.1", "2026.7.31")));
}};

Suite SemverSatisfiesExpr__FlavorTagSatisfiesTheNumericRange{"SemverSatisfiesExpr.FlavorTagSatisfiesTheNumericRange", [] {
    // 15.1.0-musl parses as 15.1.0 with a prerelease tag, and is inside "15".
    expect(static_cast<bool>(satisfies_expr("15.1.0-musl", "15")));
    expect(!static_cast<bool>(satisfies_expr("15.1.0-musl", "16")));
}};

// ═══════════════════════════════════════════════════════════════════════
//  Generalized grammar (2026.8.9.2): N-segment versions and alpha segments
//  are IN the grammar — ranges, selection and ordering all see them.
//
//  The motivating production failure: fontconfig 2.15.0.1 was a resolvable
//  KEY but `>=2.15.0.1` matched nothing and select_best skipped the version
//  entirely (xim-pkgindex#582) — writable, installable, unselectable.
// ═══════════════════════════════════════════════════════════════════════
Suite SemverGeneralized__FourComponentsParse{"SemverGeneralized.FourComponentsParse", [] {
    auto v = parse("2.15.0.1");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->major, 2));
    expect(eq(v->minor, 15));
    expect(eq(v->patch, 0));
    expect(eq(v->components, 4));
    expect(eq(to_string(*v), "2.15.0.1"));
}};

Suite SemverGeneralized__FourComponentRangesResolve{"SemverGeneralized.FourComponentRangesResolve", [] {
    expect(static_cast<bool>(satisfies_expr("2.15.0.1", ">=2.15.0.1")));
    expect(!static_cast<bool>(satisfies_expr("2.15.0", ">=2.15.0.1")));   // the old gap
    expect(static_cast<bool>(satisfies_expr("2.16.0", ">=2.15.0.1")));
    expect(static_cast<bool>(satisfies_expr("2.15.0.1", ">=2.15.0")));
    expect(static_cast<bool>(satisfies_expr("2026.8.9.2", ">2026.8.9.1")));
    expect(!static_cast<bool>(satisfies_expr("2026.8.9.1", ">2026.8.9.1")));
}};

Suite SemverGeneralized__SelectBestSeesFourComponents{"SemverGeneralized.SelectBestSeesFourComponents", [] {
    std::vector<std::string> available{"2.15.0", "2.15.0.1", "latest"};
    // Every one of these returned "" or the unsealed 2.15.0 under the old
    // grammar, because 2.15.0.1 was skipped as unparseable.
    expect(eq(select_best(available, ">=2.15.0"), "2.15.0.1"));
    expect(eq(select_best(available, ">=2.15.0.1"), "2.15.0.1"));
    expect(eq(select_best(available, "2.15.0.1"), "2.15.0.1"));
    expect(eq(select_best(available, ">=2.15.0.2"), ""));
}};

Suite SemverGeneralized__CaretAndTildeOnFourComponents{"SemverGeneralized.CaretAndTildeOnFourComponents", [] {
    expect(static_cast<bool>(satisfies_expr("2026.9.0", "^2026.8.9.1")));
    expect(!static_cast<bool>(satisfies_expr("2027.0.0", "^2026.8.9.1")));
    expect(static_cast<bool>(satisfies_expr("2.15.9", "~2.15.0.1")));
    expect(!static_cast<bool>(satisfies_expr("2.16.0", "~2.15.0.1")));
}};

Suite SemverGeneralized__AlphaSegmentsAreANaturalSort{"SemverGeneralized.AlphaSegmentsAreANaturalSort", [] {
    // Boundary-splitting is what makes this numeric where it counts.
    expect(gt(compare("6.5rc10", "6.5rc9"), 0));
    expect(lt(compare("6.5rc2", "6.5rc10"), 0));
    expect(lt(compare("1.0.alpha", "1.0.beta"), 0));
}};

Suite SemverGeneralized__NumericBeatsAlpha{"SemverGeneralized.NumericBeatsAlpha", [] {
    expect(gt(compare("1.0", "1.rc"), 0));
    // A missing segment reads as numeric 0, which also beats alpha:
    // 6.5 is the release, 6.5rc1 came before it.
    expect(gt(compare("6.5", "6.5rc1"), 0));
    expect(gt(compare("1.0.0", "1.0.beta"), 0));
}};

Suite SemverGeneralized__AlphaRangesWork{"SemverGeneralized.AlphaRangesWork", [] {
    expect(static_cast<bool>(satisfies_expr("6.5rc9", ">=6.5rc2")));
    expect(static_cast<bool>(satisfies_expr("6.5rc10", ">=6.5rc9")));
    expect(static_cast<bool>(satisfies_expr("6.5", ">=6.5rc1")));
    expect(!static_cast<bool>(satisfies_expr("6.5rc1", ">=6.5")));
}};

Suite SemverGeneralized__PureAlphaStaysAName{"SemverGeneralized.PureAlphaStaysAName", [] {
    // "latest" and friends are sentinels; a version must contain at least
    // one numeric segment, or every sentinel becomes an (absurdly high or
    // low) version and sorts among the real ones.
    expect(!static_cast<bool>(parse("latest").has_value()));
    expect(!static_cast<bool>(parse("abc").has_value()));
    expect(!static_cast<bool>(parse("gcc-15").has_value()));   // name, not version
    expect(gt(compare("0.0.1", "latest"), 0));    // parseable always wins
}};

Suite SemverGeneralized__MixedFieldsKeepFieldCountSemantics{"SemverGeneralized.MixedFieldsKeepFieldCountSemantics", [] {
    // "6.5rc1" is two FIELDS (bare → prefix range), four segments.
    auto v = parse("6.5rc1");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->components, 2));
    // NOT inside [6.5, 6.6): rc1 sorts BELOW the 6.5 release (alpha loses
    // to the missing-segment zero), the same way semver keeps 1.0.0-rc1
    // out of ">=1.0.0". One ordering, one answer — a version cannot be
    // both below 6.5 in a sort and inside a range that starts at 6.5.
    expect(!static_cast<bool>(satisfies_expr("6.5rc1", "6.5")));
    expect(static_cast<bool>(satisfies_expr("6.5.1", "6.5")));
    expect(!static_cast<bool>(satisfies_expr("6.6", "6.5")));
}};

// #590 — build metadata is not precedence, and a key carrying it is still a
// version. Temurin publishes `25.0.4+7` as its real key and `25.0.4` as an
// alias; a range must be able to see the real one.
Suite SemverParse__BuildMetadataIsIgnored{"SemverParse.BuildMetadataIsIgnored", [] {
    auto v = parse("25.0.4+7");
    expect(fatal(static_cast<bool>(v.has_value())));
    expect(eq(v->raw, "25.0.4+7"));
    expect(static_cast<bool>(satisfies_expr("25.0.4+7", ">=11")));
    expect(static_cast<bool>(satisfies_expr("25.0.4+7", "^25")));
    expect(eq(compare("25.0.4+7", "25.0.4"), 0));
    expect(!static_cast<bool>(parse("+7").has_value()));
}};

Suite SemverSelectBest__PrefersTheConcreteKeyOverNothing{"SemverSelectBest.PrefersTheConcreteKeyOverNothing", [] {
    const std::vector<std::string> available = {"25.0.4+7", "17.0.2+8"};
    expect(eq(select_best(available, ">=11"), "25.0.4+7"));
}};
