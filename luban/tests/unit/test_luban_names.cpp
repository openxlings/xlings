// A name while it is made (design 2026-10-21 §7.3, J7): two makings never
// take one name -- two processes, or two of the window's tasks in one.
import xlings.test.support;
import std;
import luban.service;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace svc = luban::service;
namespace tk = xlings::test;

UTest LubanNames__OneProcessDoesNotTakeOverItsOwnMaking{"LubanNames.OneProcessDoesNotTakeOverItsOwnMaking", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-NAME-RESERVE"}, [] {
    auto home = tk::Home::isolated("luban-names");
    auto first = svc::reserve_name(home.dir(), "desk");
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error();
    expect(static_cast<bool>(svc::name_reserved(home.dir(), "desk")));
    auto second = svc::reserve_name(home.dir(), "desk");
    expect(fatal(!static_cast<bool>(second.has_value()))) << "a second task of the same window took over the first's name";
    expect(ne(second.error().find("is being made"), std::string::npos)) << second.error();
    { auto done = std::move(*first); }   // the first making ends
    expect(!static_cast<bool>(svc::name_reserved(home.dir(), "desk")));
    auto again = svc::reserve_name(home.dir(), "desk");
    expect(static_cast<bool>(again.has_value())) << "the name is free once its making ended";
}};

UTest LubanNames__AReservationOfAProcessThatIsGoneIsTakenOver{"LubanNames.AReservationOfAProcessThatIsGoneIsTakenOver", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-NAME-RESERVE"}, [] {
    auto home = tk::Home::isolated("luban-names-stale");
    const auto dir = home.dir() / "run" / "luban" / "names";
    std::filesystem::create_directories(dir);
    // The old format: a process id alone, of a process that is no longer.
    tk::write_file(dir / "desk", "999999999\n");
    expect(!static_cast<bool>(svc::name_reserved(home.dir(), "desk")));
    auto taken = svc::reserve_name(home.dir(), "desk");
    expect(static_cast<bool>(taken.has_value())) << (taken ? "" : taken.error());
}};

UTest LubanNames__WhatACancelledMakingSetAsideIsListedAndRemoved{"LubanNames.WhatACancelledMakingSetAsideIsListedAndRemoved", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CANCEL"}, [] {
    auto home = tk::Home::isolated("luban-unfinished");
    const auto in_home = home.dir() / "subos" / ".unfinished-desk-4242";
    const auto in_domain = home.dir() / "domains" / "xlings" / "private" / "subos" / ".unfinished-box-7";
    std::filesystem::create_directories(in_home / "root" / "usr");
    std::filesystem::create_directories(in_domain / "home");
    std::filesystem::create_directories(home.dir() / "subos" / "kept");
    const auto left = svc::unfinished(home.dir());
    expect(fatal(eq(left.size(), 2u)));
    expect(eq(left[0].name, "box"));
    expect(eq(left[1].name, "desk"));
    expect(eq(svc::remove_unfinished(home.dir()), 2u));
    expect(!static_cast<bool>(std::filesystem::exists(in_home)));
    expect(!static_cast<bool>(std::filesystem::exists(in_domain)));
    expect(static_cast<bool>(std::filesystem::exists(home.dir() / "subos" / "kept"))) << "only what was set aside";
}};
