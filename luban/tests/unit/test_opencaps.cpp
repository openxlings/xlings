// opencaps (luban/specs/opencaps): needs and provisions by name and level;
// a name this side does not know is not met, and says so.
import xlings.test.support;
import std;
import luban.opencaps;
import luban.opencaps.conformance;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
UTest Opencaps__ANeedIsMetByTheSameNameAtItsLevelOrHigher{"Opencaps.ANeedIsMetByTheSameNameAtItsLevelOrHigher", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CAPS"}, [] {
    auto need = luban::opencaps::parse_need("root-layout>=2");
    expect(fatal(static_cast<bool>(need)));
    expect(eq(need->name, "root-layout"));
    expect(eq(need->level, 2));
    expect(eq(luban::opencaps::format(*need), "root-layout>=2"));
    expect(eq(luban::opencaps::parse_need(" agent-display ")->level, 1));
    expect(eq(luban::opencaps::format(*luban::opencaps::parse_need("agent-display")), "agent-display"));
    for (const auto* bad : {"", "Root", "root-layout>=0", "root-layout>=two", "9lives", "root layout"})
        expect(!static_cast<bool>(luban::opencaps::parse_need(bad))) << bad;

    luban::opencaps::Provides window;
    expect(fatal(static_cast<bool>(luban::opencaps::parse_provision("root-layout=1", window))));
    expect(fatal(static_cast<bool>(luban::opencaps::parse_provision("root-layout=2", window))));
    expect(fatal(static_cast<bool>(luban::opencaps::parse_provision("host-gpu", window))));
    expect(eq(window.at("root-layout"), 2)) << "the highest level provided";
    expect(!static_cast<bool>(luban::opencaps::parse_provision("root-layout>=2", window)));

    const std::vector<luban::opencaps::Need> needs{*need, {"host-gpu", 1}, {"agent-display", 1}, {"warp-drive", 1}};
    const auto all = luban::opencaps::check(needs, window);
    expect(fatal(eq(all.size(), 4u)));
    expect(static_cast<bool>(all[0].met()));
    expect(static_cast<bool>(all[1].met()));
    expect(!static_cast<bool>(all[2].met()));
    expect(ne(all[2].why().find("not provided"), std::string::npos)) << all[2].why();
    expect(!static_cast<bool>(all[3].met()));
    expect(!static_cast<bool>(all[3].known));
    expect(ne(all[3].why().find("newer"), std::string::npos)) << "an unknown name: the other side is newer";
    luban::opencaps::Provides old{{"root-layout", 1}};
    const auto behind = luban::opencaps::unmet(std::vector<luban::opencaps::Need>{*need}, old);
    expect(fatal(eq(behind.size(), 1u)));
    expect(eq(behind[0].have, 1));
    expect(ne(behind[0].why().find("root-layout 1 is provided"), std::string::npos)) << behind[0].why();
}};

UTest Opencaps__WhatAPartProvidesIsRegistered{"Opencaps.WhatAPartProvidesIsRegistered", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CAPS"}, [] {
    expect(eq(luban::opencaps::known_level("root-layout"), 2));
    expect(eq(luban::opencaps::known_level("nothing-such"), 0));
    // Every registered name is a valid name, and its levels run from 1 without a gap.
    std::map<std::string, std::set<int>> levels;
    for (const auto& l : luban::opencaps::registry()) {
        expect(static_cast<bool>(luban::opencaps::parse_need(std::format("{}>={}", l.name, l.level)))) << l.name;
        levels[std::string(l.name)].insert(l.level);
    }
    for (const auto& [name, ls] : levels) expect(eq(*ls.rbegin(), static_cast<int>(ls.size()))) << name;
    expect(static_cast<bool>(luban::opencaps::conformance::check({{"root-layout", 2}, {"host-gpu", 1}}).ok()));
    // A system's capability names the package that brings it (design 2026-10-19 §12.2).
    const auto cursor = std::ranges::find(luban::opencaps::registry(), std::string_view("desktop-cursor"), &luban::opencaps::Level::name);
    expect(fatal(ne(cursor, luban::opencaps::registry().end())));
    expect(eq(cursor->package, "luban:cursors"));
    expect(eq(luban::opencaps::known_level("tray-protocol"), 1));
    expect(eq(luban::opencaps::known_level("app-capabilities"), 1));
    const auto bad = luban::opencaps::conformance::check({{"root-layout", 3}, {"made-up", 1}});
    expect(eq(bad.failed.size(), 2u));
}};
