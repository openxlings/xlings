// How an environment is told (xlings.core.subos.environment; design 2026-12-30 D296): the word of its boundary with
// what the kernel holds, what was asked and is held otherwise with the way to have it, and the parts by a person's names.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.boundary;
import xlings.core.subos.environment;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace bd = luban::subos::boundary;
namespace env = xlings::subos::environment;
using Json = nlohmann::json;

UTest EnvironmentWords__TheBoundaryIsSaidWithWhatTheKernelHolds{"EnvironmentWords.TheBoundaryIsSaidWithWhatTheKernelHolds", tag{"area:subos"}, clause{"SUBOS-START-RECORDED"}, [] {
    const auto said = [](bd::Boundary word, std::vector<std::string> held) { return env::said({.boundary = word, .by_kernel = std::move(held)}); };
    expect(eq(said(bd::Boundary::Kernel, {"files", "programs"}), "kernel, which holds its files and programs"));
    expect(eq(said(bd::Boundary::Kernel, {"files", "programs", "network"}), "kernel, which holds its files, programs and network"));
    expect(eq(said(bd::Boundary::Agreed, {"writes"}), "agreed: the kernel holds its writes alone"));
    expect(eq(said(bd::Boundary::Agreed, {}), "agreed: nothing stops a program from leaving it"));
    expect(eq(said(bd::Boundary::Separate, {"files"}), "separate, a kernel of its own"));
}};

UTest EnvironmentWords__WhatIsHeldOtherwiseHasItsReasonAndTheWayToHaveIt{"EnvironmentWords.WhatIsHeldOtherwiseHasItsReasonAndTheWayToHaveIt", tag{"area:subos"}, clause{"SUBOS-START-RECORDED"}, [] {
    auto held = bd::agreed();
    held.otherwise = {{"fs", "no usable sandbox", "xlings self doctor --isolation"}, {"pid", "no usable sandbox", "xlings self doctor --isolation"},
                      {"net", "pasta is not installed", "install passt (e.g. apt install passt)"}};
    const auto json = bd::to_json(held);
    const auto rows = env::rows(json);
    expect(fatal(eq(rows.size(), 4u)));
    expect(eq(rows[0]["label"], "boundary") && !rows[0].contains("alert"));
    expect(eq(rows[1]["label"], "fs") && rows[1]["alert"] == true && !rows[1].contains("remark"));
    // What is no command to run stands beside what it helps with, and is not offered as one.
    expect(eq(rows[3]["remark"], "install passt (e.g. apt install passt)"));
    const auto next = env::remedies(json["otherwise"]);
    expect(fatal(eq(next.size(), 1u))) << "each command once: " << next.dump();
    expect(eq(next[0]["command"], "xlings self doctor --isolation"));

    const auto parts = env::parts(Json::array({{{"gate", "FsGate"}, {"supported", true}, {"enforced", "kernel"}, {"reason", "a mount namespace"}},
                                               {{"gate", "NetGate"}, {"supported", false}, {"enforced", "none"}, {"reason", "not here yet"}, {"route", "a filter"}},
                                               {{"gate", "ProcessScope"}, {"supported", true}, {"enforced", "advisory"}, {"reason", "a group"}}}));
    expect(eq(parts["rows"][0], Json::array({"files", "kernel", "a mount namespace"})));
    expect(eq(parts["rows"][1], Json::array({"network", "no", "not here yet; a filter"})));
    expect(eq(parts["rows"][2], Json::array({"programs", "agreed", "a group"})));
}};
