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

// One file and its sources: another host is asked beside one that says nothing, and the first that gives it is taken.
UTest Route__ASilentSourceIsNotWaitedOut{"Route.ASilentSourceIsNotWaitedOut", clause{"ROUTE-BOUND"}, [] {
    adaptive::reset_for_tests();
    std::mutex mutex;
    std::vector<std::size_t> asked;
    const auto source = [&](std::size_t i, route::Transfer& transfer, auto&& ends) {
        { const std::scoped_lock lock(mutex); asked.push_back(i); }
        return ends(transfer);
    };
    const auto silent = [](route::Transfer& t) { t.over.wait(false); return route::Given{"cancelled"}; };
    const auto gives = [](route::Transfer&) { return route::Given{}; };
    const auto lacks = [](route::Transfer&) { return route::Given{"HTTP 404"}; };

    // Two addresses of the silent host: the second is not asked while the first is waited for.
    const std::vector<std::string> urls{"https://a.example/v1/x", "https://a.example/latest/x", "https://b.example/x"};
    const auto first = route::first_of(urls, [&](std::size_t i, route::Transfer& t) { return i == 2 ? source(i, t, gives) : source(i, t, silent); }, 1ms);
    expect(fatal(first.has_value())) << first.error();
    expect(eq(*first, 2u));
    expect(eq(asked, std::vector<std::size_t>{0, 2}));
    expect(adaptive::gave_no_answer("https://a.example/other").has_value());
    expect(!adaptive::gave_no_answer("https://b.example/other"));

    // Nobody is asked beside one that answers: a failure passes to the next, and the last failure is told.
    adaptive::reset_for_tests();
    asked.clear();
    const auto none = route::first_of(urls, [&](std::size_t i, route::Transfer& t) { return source(i, t, lacks); });
    expect(fatal(!none.has_value()));
    expect(eq(none.error(), "HTTP 404"));
    expect(eq(asked, std::vector<std::size_t>{0, 1, 2}));

    // This machine is the cause: no other source is asked.
    asked.clear();
    const auto local = route::first_of(urls, [&](std::size_t i, route::Transfer& t) {
        return source(i, t, [](route::Transfer&) { return route::Given{"no space left", true}; });
    });
    expect(!local.has_value() && local.error() == "no space left");
    expect(eq(asked.size(), 1u));
    adaptive::reset_for_tests();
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
    expect(!hold::has_room_for({{TmpOverlay, here, here}, {RoBind, here, here + "/beside-its-own"}}));
}};
