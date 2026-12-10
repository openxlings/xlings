// One progress for making a system (design 2026-10-20 G22, G23): stages with
// their shares, a stage's progress filling its share, a machine starting a
// stage of its own, and the whole never going back.
import xlings.test.support;
import std;
import xlings.libs.json;
import luban.service;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace svc = luban::service;

namespace {
svc::Event progress_(std::string phase, double percent) {
    return svc::Event{.kind = svc::Event::Kind::Progress, .phase = std::move(phase), .percent = percent};
}
}  // namespace

Suite LubanProgress__TheWholeOperationIsOneProgressThatNeverGoesBack{"LubanProgress.TheWholeOperationIsOneProgressThatNeverGoesBack", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-PROGRESS"}, [] {
    // A sandbox: fetch, unpack, configure and verify -- no start (55 + 15 + 15 + 5 = 90).
    svc::Overall o;
    auto e = svc::phase("prepare", "begin", "making box");
    o.take(e);
    expect(eq(e.stage, "fetch"));
    expect(near(e.overall, 0, 1e-9));
    expect(eq(e.stages, (std::vector<std::string>{"fetch", "unpack", "configure", "verify"})));
    expect(eq(e.stage_percent, -1)) << "nothing measured yet: a moving bar";
    // Halfway through 400 MB: half of fetch's 55 of 90.
    nlohmann::json files = nlohmann::json::array({{{"totalBytes", 400e6}, {"downloadedBytes", 200e6}}});
    auto d = svc::Event{.kind = svc::Event::Kind::Data, .data_kind = "download_progress", .data = {{"files", files}}};
    o.take(d);
    expect(eq(d.stage, "fetch"));
    expect(near(d.overall, 27.5 / 90, 1e-9));
    expect(near(d.stage_percent, 0.5, 1e-9));
    expect(eq(d.stage_detail, "200.0 / 400.0 MB"));
    // A stage's measure stops short of its end: the next stage fills it.
    auto x = progress_("extract", 1.0);
    o.take(x);
    expect(eq(x.stage, "unpack"));
    expect(near(x.overall, (55 + 15 * 0.99) / 90, 1e-9));
    auto c = progress_("configure", 0.5);
    c.text = "installed fontconfig";
    o.take(c);
    expect(eq(c.stage, "configure"));
    expect(near(c.overall, 77.5 / 90, 1e-9));
    expect(eq(c.stage_detail, "installed fontconfig"));
    // An install after the system is made (its desktop) is in the stage reached:
    // a download of its own does not take the bar back.
    auto again = progress_("download", 0.1);
    o.take(again);
    expect(eq(again.stage, "configure"));
    expect(ge(again.overall, c.overall));
    auto verify = svc::phase("verify", "done", "box is ready");
    o.take(verify);
    expect(eq(verify.stage, "verify"));
    expect(near(verify.overall, 1.0, 1e-9));
}};

Suite LubanProgress__AMachineStartsInAStageOfItsOwnAndTheOldCheckIsReadAsBefore{"LubanProgress.AMachineStartsInAStageOfItsOwnAndTheOldCheckIsReadAsBefore", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-PROGRESS"}, [] {
    svc::Overall o(true, true, false);
    auto first = svc::phase("prepare", "begin", "starting box");
    o.take(first);
    expect(eq(first.stages, (std::vector<std::string>{"fetch", "unpack", "configure", "start"})));
    // `check` of before, while it has not started: its preflight.
    auto check = svc::phase("check", "begin", "checking this host");
    o.take(check);
    expect(eq(check.stage, "start"));
    auto boot = progress_("boot", 0.5);
    o.take(boot);
    expect(eq(boot.stage, "start"));
    expect(near(boot.overall, (85 + 5) / 95.0, 1e-9));
    // A stage it was not said to have, met: it has it now.
    auto verify = svc::phase("verify", "done", "box is ready");
    o.take(verify);
    expect(eq(verify.stages.back(), "verify"));
    expect(near(verify.overall, 1.0, 1e-9));
    // Few bytes to fetch (the rest already here): fetching is a small share.
    svc::Overall cached;
    nlohmann::json few = nlohmann::json::array({{{"totalBytes", 3e6}, {"downloadedBytes", 3e6}}});
    auto d = svc::Event{.kind = svc::Event::Kind::Data, .data_kind = "download_progress", .data = {{"files", few}}};
    cached.take(d);
    expect(near(d.overall, 55 * 0.15 * 0.99 / (55 * 0.15 + 35), 1e-9));
    expect(eq(svc::Overall::stage_of("check"), 4));
    expect(eq(svc::Overall::stage_of("preflight"), 3));
}};

Suite LubanProgress__AStepEndingDoesNotFillItsStage{"LubanProgress.AStepEndingDoesNotFillItsStage", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-PROGRESS"}, [] {
    // J6: one configuration step done put "configure" at 100% for the 80
    // seconds its desktop then took to install.
    svc::Overall o;
    auto begin = svc::phase("configure", "begin", "configuring box");
    o.take(begin);
    auto step = svc::phase("configure", "done", "configured");
    o.take(step);
    expect(eq(step.stage, "configure"));
    expect(lt(step.stage_percent, 1.0));
    auto desktop = progress_("install", 0.4);
    desktop.text = "installing luban:xdesk";
    o.take(desktop);
    expect(eq(desktop.stage, "configure"));
    expect(near(desktop.stage_percent, 0.4, 1e-9));
    expect(eq(desktop.stage_detail, "installing luban:xdesk"));
    auto verify = svc::phase("verify", "begin", "checking box");
    o.take(verify);
    expect(near(verify.overall, 85.0 / 90, 1e-9)) << "the next stage fills the one before";
    auto end = svc::phase("verify", "done", "box is ready");
    o.take(end);
    expect(near(end.overall, 1.0, 1e-9)) << "the last stage's end is the operation's";
}};
