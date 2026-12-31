// What one route may take (design 2026-12-31 D336 to D338), and whether a held start has room for what it is given.
import std;
import luban.http;
import luban.platform;
import luban.subos.spec;
import luban.testkit;
import xlings.core.log;
import xlings.core.mirror.adaptive;
import xlings.core.xim.hook_hold;
import xlings.core.xim.route;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace adaptive = xlings::mirror::adaptive;
namespace route = xlings::xim::route;
namespace spec = luban::subos::spec;
using namespace std::chrono_literals;

UTest Route__AHostThatGaveNoAnswerIsLeftOut{"Route.AHostThatGaveNoAnswerIsLeftOut", clause{"ROUTE-BOUND"}, [] {
    adaptive::reset_for_tests();
    luban::http::DownloadOptions opts;
    opts.urls = {"https://a.example/x", "https://b.example/x"};
    expect(route::take(opts, false).has_value());
    expect(eq(opts.urls.size(), 2u));
    expect(eq(opts.connectTimeoutSec, 10));
    expect(eq(opts.idleTimeoutSec, 20));

    // The transfer tells what it was not answered by; the next one does without that host, and says so where it was the only one.
    opts.onUnanswered("https://a.example/x", 9.8);
    opts.onUnanswered("https://c.example:8443/y", 0.01);
    opts.urls = {"https://a.example/z", "https://b.example/z"};
    expect(route::take(opts, false).has_value());
    expect(eq(opts.urls, std::vector<std::string>{"https://b.example/z"}));
    opts.urls = {"https://a.example/z", "https://c.example:8443/z"};
    const auto none = route::take(opts, false);
    expect(fatal(!none.has_value()));
    expect(eq(none.error(), "a.example did not answer in 10 s; c.example:8443 could not be reached"));
    expect(eq(adaptive::silent_hosts(), "a.example did not answer in 10 s; c.example:8443 could not be reached"));
    adaptive::reset_for_tests();
}};

UTest Route__AHostThatGaveSomethingIsNotGivenUp{"Route.AHostThatGaveSomethingIsNotGivenUp", clause{"ROUTE-BOUND"}, [] {
    adaptive::reset_for_tests();
    luban::http::DownloadOptions opts;
    opts.urls = {"https://a.example/x"};
    double seen = 0;
    opts.onProgress = [&](double, double now) { seen = now; };
    expect(route::take(opts, false).has_value());
    opts.onUrlAttempt("https://a.example/x");
    opts.onProgress(100, 40);
    expect(eq(seen, 40.0)) << "whoever asked is still told";
    opts.onUnanswered("https://a.example/y", 10);
    expect(!adaptive::gave_no_answer("https://a.example/y"));
    adaptive::reset_for_tests();
}};

UTest Route__TheTimeOfTheCommandIsTheBoundOfItsRoutes{"Route.TheTimeOfTheCommandIsTheBoundOfItsRoutes", clause{"ANSWER-FIRST"}, [] {
    adaptive::reset_for_tests();
    expect(!route::end() && route::within(10s) == 10s);
    {
        const route::Until whole(route::Clock::now() + 4s);
        expect(le(route::within(10s).count(), 4000));
        {
            const route::Until longer(route::Clock::now() + 60s);
            expect(le(route::within(10s).count(), 4000)) << "what is asked within it has no more";
        }
        luban::http::DownloadOptions opts;
        opts.urls = {"https://a.example/x"};
        expect(route::take(opts, false).has_value());
        expect(le(opts.connectTimeoutSec, 4));
        expect(ge(opts.totalTimeoutSec, 1) && le(opts.totalTimeoutSec, 4));
        const route::Until over(route::Clock::now() - 1s);
        expect(!route::take(opts, false).has_value());
        expect(!route::reach("https://a.example/x").has_value());
    }
    expect(!route::end());
}};

UTest Route__WhatHasComeIsSaidAsATransferLasts{"Route.WhatHasComeIsSaidAsATransferLasts", clause{"ROUTE-BOUND"}, [] {
    std::mutex mutex;
    std::vector<std::string> lines;
    xlings::log::set_sink([&](const xlings::log::Line&, std::string_view plain) {
        const std::scoped_lock lock(mutex);
        if (plain.contains("receiving")) lines.emplace_back(plain);
    });
    {
        route::Wait quick("https://a.example/x");
        quick.had(3 << 20);
        route::Wait wait("https://b.example/x", route::Clock::now() - 30s);
        wait.had(5 << 20);
        wait.had(6 << 20);   // the next line is due when it has lasted a minute
    }
    xlings::log::set_sink({});
    expect(fatal(eq(lines.size(), 1u)));
    expect(lines.front().contains("receiving from b.example, 5.0 MB, 30 s")) << lines.front();
}};

// What holds a hook refuses a write by its mounts or by its rules, and either is told from a place nobody here may write.
UTest HookHold__ARefusedWriteIsKnownByItsPlace{"HookHold.ARefusedWriteIsKnownByItsPlace", clause{"HOOK-BOUNDARY"}, [] {
    using xlings::xim::hook_hold::refused_write;
    const auto here = (std::filesystem::temp_directory_path() / "no-such-directory" / "file").string();
    const auto recipe = std::string("/usr/index/pkgs/s/stray.lua:11: ");
    for (const auto& line : {recipe + here + ": Permission denied", recipe + here + ": Read-only file system",
                             "mkdir: cannot create directory '" + here + "': Permission denied",
                             "Error: EACCES: permission denied, open '" + here + "'"})
        expect(eq(refused_write("before\n" + line + "\nafter"), line));
    expect(eq(refused_write("touch: here: Read-only file system"), "touch: here: Read-only file system"));
    expect(eq(refused_write("touch: here: Permission denied"), "")) << "it may be anyone's refusal";
    expect(eq(refused_write(here + ": No such file or directory"), ""));
    if (const std::filesystem::path root = std::filesystem::temp_directory_path().root_path(); !luban::platform::can_write(root))
        expect(eq(refused_write(recipe + (root / "no-such-directory").string() + ": Permission denied"), "")) << "the person may not write it either";
}};

UTest HookHold__ARootWithoutTheDirectoryHasNoRoom{"HookHold.ARootWithoutTheDirectoryHasNoRoom", clause{"HOOK-BOUNDARY"}, [] {
    using enum spec::MountKind;
    const auto here = std::filesystem::temp_directory_path().generic_string();
    namespace hold = xlings::xim::hook_hold;
    expect(hold::has_room_for({}));
    expect(hold::has_room_for({{Tmpfs, "", here}, {RoBind, here, here + "/made-in-it"}}));
    expect(!hold::has_room_for({{Tmpfs, "", here + "/no-such-directory"}, {RoBind, here, here + "/no-such-directory/x"}}));
    expect(!hold::has_room_for({{RoBind, here, here + "/no-such-file"}}));
}};
