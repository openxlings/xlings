// An environment's edition layer and the plan that moves it to a newer
// edition (Luban OS design part 2 §3.2, §3.3); a policy an upgrade applies
// only when it allows nothing more.
import xlings.test.support;
import std;
import nlohmann.json;
import luban.subos.edition;
import luban.subos.policy;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace ed = luban::subos::edition;
namespace policy = luban::subos::policy;

namespace {

ed::Record core_1() {
    return ed::Record{.ref = "subos:luban-core@2026.10.10.1",
                      .chain = {"subos:luban-tiny@2026.10.10.1"},
                      .packages = {{"xim:gcc", "16.1.0"}, {"xim:openssl", "3.1.5"}, {"xim:claude", "2.1.281"},
                                   {"xim:vim", "8.1.1045"}},
                      .policy = "xim:agent-private@2026.10.10.1"};
}

bool has(const std::vector<ed::Step>& steps, std::string_view key) {
    return std::ranges::any_of(steps, [&](const ed::Step& s) { return s.key == key; });
}

}  // namespace

UTest SubosEdition__TheRecordRoundTripsAndAnInstanceWithoutOneHasNone{"SubosEdition.TheRecordRoundTripsAndAnInstanceWithoutOneHasNone", tag{"area:luban"}, clause{"LUBAN-EDITION-RECORD"}, [] {
    const auto r = core_1();
    const auto back = ed::read(nlohmann::json{{"edition", ed::to_json(r)}});
    expect(fatal(static_cast<bool>(back)));
    expect(eq(back->ref, r.ref));
    expect(eq(back->chain, r.chain));
    expect(eq(back->packages, r.packages));
    expect(eq(back->policy, r.policy));
    expect(!static_cast<bool>(ed::read(nlohmann::json{{"kind", "rootfs"}})));
    // The index of each layer (design 2026-10-18 §4.4); a record from before has none.
    auto indexed = r;
    indexed.index = "awesome";
    indexed.chain_index = std::vector<std::string>(r.chain.size(), "xim");
    const auto read_back = ed::read(nlohmann::json{{"edition", ed::to_json(indexed)}});
    expect(fatal(static_cast<bool>(read_back)));
    expect(eq(read_back->index, "awesome"));
    expect(eq(read_back->chain_index, indexed.chain_index));
    expect(static_cast<bool>(back->index.empty()));
    expect(!static_cast<bool>(ed::to_json(r).contains("index"))) << "nothing written for nothing known";
    expect(eq(ed::split("xim:gcc@16.1.0"), (std::pair<std::string, std::string>{"xim:gcc", "16.1.0"})));
    expect(eq(ed::split("xim:claude"), (std::pair<std::string, std::string>{"xim:claude", ""})));
}};

UTest SubosEdition__AnUpgradeMovesWhatTheEditionBroughtAndLeavesWhatTheUserMoved{"SubosEdition.AnUpgradeMovesWhatTheEditionBroughtAndLeavesWhatTheUserMoved", tag{"area:luban"}, clause{"LUBAN-UPGRADE"}, [] {
    // The user moved gcc to 16.2.0 and installed cmake; the new edition has
    // openssl 3.5.1, gcc 16.1.1, the newest claude, ninja; vim is gone.
    const std::vector<std::string> configured{"xim:gcc@16.1.0", "xim:gcc@16.2.0", "xim:openssl@3.1.5",
                                              "xim:claude@2.1.281", "xim:vim@8.1.1045", "xim:cmake@3.31.0"};
    const std::vector<std::string> next{"xim:gcc@16.1.1", "xim:openssl@3.5.1", "xim:claude", "xim:ninja@1.12.1"};
    const auto plan = ed::plan(core_1(), next, configured);
    expect(static_cast<bool>(has(plan.upgrade, "xim:openssl")));
    expect(static_cast<bool>(has(plan.upgrade, "xim:claude"))) << "an unpinned package follows its newest";
    expect(static_cast<bool>(has(plan.kept, "xim:gcc"))) << "the user moved it: theirs";
    expect(!static_cast<bool>(has(plan.upgrade, "xim:gcc")));
    expect(static_cast<bool>(has(plan.add, "xim:ninja")));
    expect(eq(plan.dropped, std::vector<std::string>{"xim:vim"})) << "left installed, said";
    expect(!static_cast<bool>(has(plan.upgrade, "xim:cmake"))) << "the user's own package is not the edition's";
    // Already at the edition's pins: nothing to do but the unpinned one.
    const auto same = ed::plan(core_1(), {"xim:gcc@16.1.0", "xim:openssl@3.1.5", "xim:vim@8.1.1045"},
                               {"xim:gcc@16.1.0", "xim:openssl@3.1.5", "xim:vim@8.1.1045"});
    expect(static_cast<bool>(same.empty()));
}};

UTest SubosEdition__WhatTheEditionBroughtBeforeIsNotTheUsers{"SubosEdition.WhatTheEditionBroughtBeforeIsNotTheUsers", tag{"area:luban"}, clause{"LUBAN-UPGRADE"}, [] {
    // A first upgrade moved openssl 3.1.5 -> 3.5.1 and left 3.1.5 installed;
    // the user installed gcc 16.2.0 beside the edition's 16.1.0.
    auto now = core_1();
    now.packages["xim:openssl"] = "3.5.1";
    now.brought = std::map<std::string, std::vector<std::string>, std::less<>>{{"xim:openssl", {"3.1.5"}}};
    const std::vector<std::string> configured{"xim:gcc@16.1.0", "xim:gcc@16.2.0", "xim:openssl@3.1.5",
                                              "xim:openssl@3.5.1", "xim:claude@2.1.281", "xim:vim@8.1.1045"};
    const auto plan = ed::plan(now, {"xim:gcc@16.1.1", "xim:openssl@3.6.0"}, configured);
    expect(static_cast<bool>(has(plan.upgrade, "xim:openssl"))) << "3.1.5 is the edition's past, not the user's";
    expect(static_cast<bool>(has(plan.kept, "xim:gcc"))) << "16.2.0 the edition never brought: the user's";
    // Without the record of it, 3.1.5 would be the user's.
    now.brought.reset();
    expect(static_cast<bool>(has(ed::plan(now, {"xim:openssl@3.6.0"}, configured).kept, "xim:openssl")));
    // The record keeps it; one from before has none.
    now.brought = std::map<std::string, std::vector<std::string>, std::less<>>{{"xim:openssl", {"3.1.5"}}};
    const auto back = ed::read(nlohmann::json{{"edition", ed::to_json(now)}});
    expect(fatal(static_cast<bool>(back && back->brought)));
    expect(eq(back->brought->at("xim:openssl"), std::vector<std::string>{"3.1.5"}));
    expect(!static_cast<bool>(ed::read(nlohmann::json{{"edition", ed::to_json(core_1())}})->brought));
}};

UTest SubosEdition__APolicyThatAllowsMoreIsLooserAndOneThatAllowsLessIsNot{"SubosEdition.APolicyThatAllowsMoreIsLooserAndOneThatAllowsLessIsNot", tag{"area:luban"}, clause{"LUBAN-UPGRADE-NEVER-LOOSENS"}, [] {
    const auto locked = luban::subos::policy::preset(luban::subos::policy::Preset::Locked);
    const auto priv = luban::subos::policy::preset(luban::subos::policy::Preset::Private);
    expect(static_cast<bool>(luban::subos::policy::loosened(priv, priv).empty()));
    expect(static_cast<bool>(luban::subos::policy::loosened(priv, locked).empty())) << "locked allows nothing private does not";
    const auto looser = luban::subos::policy::loosened(locked, priv);
    expect(!static_cast<bool>(looser.empty()));
    expect(static_cast<bool>(std::ranges::any_of(looser, [](const std::string& l) { return l.starts_with("net "); })));
    auto granted = priv;
    granted.grants.insert("gpu");
    expect(eq(luban::subos::policy::loosened(priv, granted), std::vector<std::string>{"grant + gpu"}));
    auto nested = locked;
    nested.disable_userns = false;
    expect(eq(luban::subos::policy::loosened(locked, nested), std::vector<std::string>{"nested user namespaces allowed"}));
}};
