// What a computer can do with Luban (part 4 §6.3), from stated facts: the
// report for Linux, a Mac and a PC is computed here on any platform, so each
// platform's answers -- ready, why not, the next step -- are checked where
// the CI has none of them.
import xlings.test.support;
import std;
import xlings.libs.json;
import openhal;
import luban.service;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace svc = luban::service;
using Json = nlohmann::json;

namespace {

svc::HostFacts facts_(std::string platform, Json isolation) {
    svc::HostFacts f;
    f.platform = std::move(platform);
    f.os = f.platform;
    f.arch = "x86_64";
    f.isolation = std::move(isolation);
    f.app = "/opt/luban-os";
    return f;
}

Json carrier_(std::string name, bool supported, std::string reason = {}, std::string route = {}) {
    return {{"carriers", Json::array({{{"name", name}, {"supported", supported}, {"reason", reason}, {"route", route}}})}};
}

}  // namespace

Suite LubanCapabilities__LinuxRunsBothWaysAndSaysWhenAMachineIsEmulated{"LubanCapabilities.LinuxRunsBothWaysAndSaysWhenAMachineIsEmulated", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, [] {
    auto f = facts_("linux", {{"ok", true}, {"backend", {{"name", "bwrap"}}}});
    f.kvm = true;
    auto c = svc::capabilities(f);
    expect(fatal(ne(c.mode("sandbox"), nullptr)));
    expect(static_cast<bool>(c.mode("sandbox")->ready));
    expect(eq(c.mode("sandbox")->how, "isolated here (bwrap)"));
    expect(static_cast<bool>(c.mode("machine")->ready));
    expect(eq(c.mode("machine")->traits.at("accel"), "kvm"));
    expect(static_cast<bool>(c.mode("desktop")->ready));
    f.kvm = false;
    c = svc::capabilities(f);
    expect(static_cast<bool>(c.mode("machine")->ready));
    expect(ne(c.mode("machine")->how.find("slow"), std::string::npos));
    // Not isolated yet: the one-time setup is the next step.
    c = svc::capabilities(facts_("linux", {{"ok", false}}));
    expect(!static_cast<bool>(c.mode("sandbox")->ready));
    expect(eq(c.mode("sandbox")->route, "luban setup"));
}};

Suite LubanCapabilities__AMacRunsSystemsInItsHostMachine{"LubanCapabilities.AMacRunsSystemsInItsHostMachine", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, [] {
    auto c = svc::capabilities(facts_("macos", carrier_("vz", true)));
    expect(static_cast<bool>(c.mode("sandbox")->ready));
    expect(eq(c.mode("sandbox")->traits.at("carrier"), "vz"));
    expect(ne(c.mode("sandbox")->how.find("Luban host machine"), std::string::npos));
    expect(static_cast<bool>(c.mode("machine")->ready));
    c = svc::capabilities(facts_("macos", carrier_("vz", false, "this Mac has no virtualization here", "luban setup")));
    expect(!static_cast<bool>(c.mode("sandbox")->ready));
    expect(eq(c.mode("sandbox")->reason, "this Mac has no virtualization here"));
    expect(!static_cast<bool>(c.mode("machine")->ready));
    expect(eq(c.mode("machine")->reason, c.mode("sandbox")->reason));
    expect(!static_cast<bool>(c.mode("desktop")->ready));
}};

Suite LubanCapabilities__APcRunsMachinesOnItsHostMachinesKvmWhenWindowsGivesIt{"LubanCapabilities.APcRunsMachinesOnItsHostMachinesKvmWhenWindowsGivesIt", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, [] {
    auto f = facts_("windows", carrier_("wsl2", true));
    // Not started yet: not known, and said so -- never guessed.
    auto c = svc::capabilities(f);
    expect(static_cast<bool>(c.mode("sandbox")->ready));
    expect(!static_cast<bool>(c.mode("machine")->ready));
    expect(ne(c.mode("machine")->reason.find("not known"), std::string::npos));
    f.host_machine_kvm = false;
    c = svc::capabilities(f);
    expect(!static_cast<bool>(c.mode("machine")->ready));
    expect(ne(c.mode("machine")->route.find("nestedVirtualization"), std::string::npos));
    f.host_machine_kvm = true;
    c = svc::capabilities(f);
    expect(static_cast<bool>(c.mode("machine")->ready));
    expect(eq(c.mode("machine")->traits.at("carrier"), "wsl2"));
    // No WSL 2: the carrier's own reason and route.
    c = svc::capabilities(facts_("windows", carrier_("wsl2", false, "WSL 2 is not installed", "luban setup")));
    expect(!static_cast<bool>(c.mode("sandbox")->ready));
    expect(eq(c.mode("sandbox")->reason, "WSL 2 is not installed"));
    expect(eq(c.mode("sandbox")->route, "luban setup"));
}};

// The host machine's xlings, and an update that did not take, are said
// where the sandbox mode is (#724 §4.4): the next use tries it again.
Suite LubanCapabilities__TheHostMachinesXlingsAndALastUpdateThatFailedAreSaid{"LubanCapabilities.TheHostMachinesXlingsAndALastUpdateThatFailedAreSaid", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, clause{"CARRIER-GUEST-CURRENT"}, [] {
    auto f = facts_("windows", carrier_("wsl2", true));
    auto c = svc::capabilities(f);
    expect(!static_cast<bool>(c.mode("sandbox")->traits.contains("guest"))) << "not started yet: nothing to say";
    f.host_machine_xlings = "2026.11.21.1";
    c = svc::capabilities(f);
    expect(eq(c.mode("sandbox")->traits.at("guest"), "2026.11.21.1"));
    expect(ne(c.mode("sandbox")->how.find("its xlings 2026.11.21.1"), std::string::npos)) << c.mode("sandbox")->how;
    f.host_machine_update = "cannot grant the build to the carrier";
    c = svc::capabilities(f);
    expect(static_cast<bool>(c.mode("sandbox")->ready)) << "tried again on its next use";
    expect(ne(c.mode("sandbox")->how.find("did not take: cannot grant"), std::string::npos)) << c.mode("sandbox")->how;
}};

Suite LubanCapabilities__WhatCouldNotBeAskedIsSaidAndTheJsonCarriesItAll{"LubanCapabilities.WhatCouldNotBeAskedIsSaidAndTheJsonCarriesItAll", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, [] {
    auto f = facts_("linux", Json());
    f.isolation.reset();
    f.app.clear();
    f.devices.push_back(svc::Devices{.kind = openhal::Kind::Gpu, .unreadable = "no /sys here"});
    f.devices.push_back(svc::Devices{.kind = openhal::Kind::Display,
                                     .devices = {openhal::Device{openhal::Kind::Display, "HDMI-A-1@card0", "U2723QE", "DEL",
                                                                 {{"resolution", "3840x2160"}}}}});
    const auto c = svc::capabilities(f);
    expect(!static_cast<bool>(c.mode("sandbox")->ready));
    expect(!static_cast<bool>(c.mode("sandbox")->reason.empty()));
    expect(eq(c.mode("desktop")->route, "xlings install luban-os"));
    const auto j = svc::to_json(c);
    expect(fatal(eq(j["modes"].size(), 3u)));
    expect(eq(j["modes"][0]["name"], "sandbox"));
    expect(!static_cast<bool>(j["modes"][0]["reason"].get<std::string>().empty()));
    expect(eq(j["devices"]["gpu"]["unreadable"], "no /sys here"));
    expect(eq(j["devices"]["display"][0]["traits"]["resolution"], "3840x2160"));
}};

// `xlings install luban-os` puts the app among the home's programs (its active
// SubOS), not beside luban: the report and `--display window` find it there.
Suite LubanCapabilities__TheInstalledAppIsFoundWhereXlingsPutsIt{"LubanCapabilities.TheInstalledAppIsFoundWhereXlingsPutsIt", tag{"luban"}, tag{"area:luban"}, clause{"PLATFORM-CAPS"}, [] {
    auto home = xlings::test::Home::isolated("caps-app");
    const auto name = xlings::test::is_windows ? "luban-os.exe" : "luban-os";
    expect(static_cast<bool>(svc::luban_os_app(home.dir()).empty()));
    const auto bin = home.dir() / "subos" / "current" / "bin";
    std::filesystem::create_directories(bin);
    std::ofstream(bin / name) << "app";
    expect(eq(svc::luban_os_app(home.dir()), bin / name));
}};

// What going in shows first (design 2026-10-18 §8): the desktop set, else the
// first one there, else the console; a desktop set and not there is the
// console with why and the next step -- never silent (E20).
Suite LubanEnterPlan__ADesktopSetAndNotThereIsTheConsoleWithWhy{"LubanEnterPlan.ADesktopSetAndNotThereIsTheConsoleWithWhy", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-SETTINGS"}, [] {
    luban::service::Environment e;
    e.name = "box";
    auto plan = luban::service::enter_plan(e);
    expect(eq(plan.target, "console"));
    expect(static_cast<bool>(plan.why.empty())) << "a system without a desktop has nothing to explain";
    e.desktops = {"labwc", "xdesk-classic"};
    plan = luban::service::enter_plan(e);
    expect(eq(plan.target, "desktop"));
    expect(eq(plan.session, "labwc"));
    e.settings.desktop = "xdesk-classic";
    expect(eq(luban::service::enter_plan(e).session, "xdesk-classic"));
    e.settings.desktop = "none";
    plan = luban::service::enter_plan(e);
    expect(eq(plan.target, "console"));
    expect(static_cast<bool>(plan.why.empty()));
    e.settings.desktop = "kde";
    plan = luban::service::enter_plan(e);
    expect(eq(plan.target, "console"));
    expect(ne(plan.why.find("kde"), std::string::npos)) << plan.why;
    expect(ne(plan.why.find("labwc, xdesk-classic"), std::string::npos)) << plan.why;
    expect(ne(plan.why.find("luban config box --desktop"), std::string::npos)) << plan.why;
}};

// A system set to its console enters it whatever desktops it has; a session
// renamed answers to its old name (design 2026-10-18 §8, §15.3).
Suite LubanEnterPlan__TheConsoleWhenSetAndARenamedSessionByItsOldName{"LubanEnterPlan.TheConsoleWhenSetAndARenamedSessionByItsOldName", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-SETTINGS"}, clause{"LUBAN-DESKTOP-SWITCH"}, [] {
    luban::service::Environment e;
    e.name = "box";
    e.desktops = {"labwc"};
    e.settings.enter = "console";
    expect(eq(luban::service::enter_plan(e).target, "console"));
    expect(static_cast<bool>(luban::service::enter_plan(e).why.empty()));
    e.settings.enter = "desktop";
    e.settings.desktop = "labwc-desktop";
    expect(eq(luban::service::enter_plan(e).target, "console")) << "an old name nothing answers to";
    e.aliases["labwc-desktop"] = "labwc";
    const auto plan = luban::service::enter_plan(e);
    expect(eq(plan.target, "desktop"));
    expect(eq(plan.session, "labwc"));
}};
