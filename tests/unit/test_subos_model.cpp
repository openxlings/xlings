// xlings.subos.model (C4): how a typed name resolves to an instance. The
// rules moved out of src/core/subos.cpp unchanged; these pin them on names
// alone, without a home.
import std;
import xlings.subos.model;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace m = xlings::subos::model;

namespace {
const std::vector<std::string> kNames{"Dev", "default", "dev-gpu", "py311", "web"};
}

Suite SubosModel__ExactWinsOverEverythingElse{"SubosModel.ExactWinsOverEverythingElse", [] {
    auto r = m::resolve_name("default", kNames);
    expect(eq(r.selected, "default"));
    expect(eq(r.reason, "exact"));
    expect(!static_cast<bool>(r.autoSelected));
}};

Suite SubosModel__UniqueCaseInsensitiveMatchIsAutoSelected{"SubosModel.UniqueCaseInsensitiveMatchIsAutoSelected", [] {
    auto r = m::resolve_name("dev", kNames);
    expect(eq(r.selected, "Dev"));
    expect(eq(r.reason, "case_insensitive_exact"));
    expect(static_cast<bool>(r.autoSelected));
}};

Suite SubosModel__UniquePrefixIsAutoSelectedAndSharedPrefixIsAmbiguous{"SubosModel.UniquePrefixIsAutoSelectedAndSharedPrefixIsAmbiguous", [] {
    auto r = m::resolve_name("py", kNames);
    expect(eq(r.selected, "py311"));
    expect(eq(r.reason, "unique_prefix"));

    auto amb = m::resolve_name("de", kNames);
    expect(static_cast<bool>(amb.selected.empty()));
    expect(eq(amb.reason, "ambiguous"));
    expect(eq(amb.matches, (std::vector<std::string>{"Dev", "default", "dev-gpu"})));
}};

Suite SubosModel__NotFoundSuggestsRelatedNamesFirst{"SubosModel.NotFoundSuggestsRelatedNamesFirst", [] {
    auto r = m::resolve_name("gpu", kNames);
    expect(eq(r.reason, "not_found"));
    expect(fatal(!static_cast<bool>(r.matches.empty())));
    expect(eq(r.matches.front(), "dev-gpu"));
    expect(le(r.matches.size(), 3u));
}};

Suite SubosModel__MissingNameListsEverything{"SubosModel.MissingNameListsEverything", [] {
    auto r = m::resolve_name("", kNames);
    expect(eq(r.reason, "missing_name"));
    expect(eq(r.matches, kNames));
}};

Suite SubosModel__EditDistance{"SubosModel.EditDistance", [] {
    expect(eq(m::edit_distance("kitten", "sitting"), 3u));
    expect(eq(m::edit_distance("", "abc"), 3u));
    expect(eq(m::edit_distance("same", "same"), 0u));
}};
