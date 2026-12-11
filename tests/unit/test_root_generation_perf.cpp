import xlings.test.support;
import std;
import xlings.subos.rootfs;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;

namespace {

// A build instrumented with sanitizers measures its instrumentation, not the generation: the lane
// that runs one says so (XLINGS_TEST_INSTRUMENTED=1, tools/ci), and its budgets are not asserted.
bool instrumented() {
    const char* v = std::getenv("XLINGS_TEST_INSTRUMENTED");
    return v && std::string_view(v) == "1";
}

}  // namespace

namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace rf = xlings::subos::rootfs;

UTest RootGenerationPerf__ThreeHundredPayloadsMeetBuildAndSwitchBudgets{"RootGenerationPerf.ThreeHundredPayloadsMeetBuildAndSwitchBudgets", tag{"area:subos"}, tag{"medium"}, clause{"PERF-GEN-BUILD"}, clause{"PERF-GEN-SWITCH"}, clause{"ROOT-SWITCH-SCALE"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("generation-perf");
    const auto scope = home.dir() / "subos/box";
    rf::Inputs inputs;
    for (int i = 0; i != 300; ++i) {
        const auto payload = home.dir() / "data/xpkgs" / std::format("fixture-x-tool-{}/1", i);
        const auto name = std::format("tool-{}", i);
        tk::write_file(payload / "bin" / name, "#!/bin/sh\nexit 0\n");
        fs::permissions(payload / "bin" / name, fs::perms::owner_all);
        tk::write_file(payload / "lib" / std::format("libtool-{}.so", i), "fixture library\n");
        inputs.payloads.push_back(payload);
        inputs.programs.push_back({name, payload / "bin" / name});
    }
    std::vector<long long> builds, switches;
    std::vector<int> generations;
    for (int sample = 0; sample != 3; ++sample) {
        inputs.programs.push_back(
            {std::format("sample-{}", sample), inputs.programs.front().target});
        const auto started = std::chrono::steady_clock::now();
        const auto plan = rf::plan(inputs);
        expect(fatal(ge(plan.links.size(), 600u))) << "the full payload projection must be measured";
        const auto generation = rf::commit(scope, plan, "performance sample");
        expect(fatal(static_cast<bool>(generation))) << generation.error();
        builds.push_back(std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count());
        generations.push_back(*generation);
        expect(eq(fs::read_symlink(rf::usr_of(scope) / "bin/tool-299"), inputs.programs[299].target));
        expect(eq(fs::read_symlink(rf::usr_of(scope) / "lib/libtool-299.so"), inputs.payloads[299] / "lib/libtool-299.so"));
    }
    std::vector<long long> durable;
    for (const int generation : generations) {
        // The check (inventory, payloads, the rename) apart from the device's
        // flush latency, then the same switch durably.
        auto started = std::chrono::steady_clock::now();
        auto switched = rf::switch_to(scope, generation, rf::Flush::Deferred);
        expect(fatal(static_cast<bool>(switched))) << switched.error();
        switches.push_back(std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - started)
                               .count());
        started = std::chrono::steady_clock::now();
        switched = rf::switch_to(scope, generation);
        expect(fatal(static_cast<bool>(switched))) << switched.error();
        durable.push_back(std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::steady_clock::now() - started).count());
        expect(fatal(static_cast<bool>(rf::current(scope))));
        expect(eq(*rf::current(scope), generation));
    }
    std::ranges::sort(builds);
    std::ranges::sort(switches);
    std::ranges::sort(durable);
    std::cout << "generation_300_payloads build_median_us=" << builds[1]
              << " checked_switch_median_us=" << switches[1]
              << " durable_switch_median_us=" << durable[1] << '\n';
    if (instrumented())
        skip("instrumented workload validated; runtime timing budgets require the mandatory "
             "static performance lane");
    expect(le(builds[1], 1'000'000));
    expect(le(switches[1], 10'000));
}};

UTest RootGenerationPerf__ThreeThousandPayloadsSwitchWithinTheSameBudget{"RootGenerationPerf.ThreeThousandPayloadsSwitchWithinTheSameBudget", tag{"area:subos"}, tag{"slow"}, clause{"ROOT-SWITCH-SCALE"}, clause{"PERF-GEN-SWITCH"}, only{mcpplibs::mtest::platform::linux}, [] {
    // Ten times the payloads, twice the switch budget: a checked switch
    // compares the recorded change stamps of a generation's directories and
    // stats its payloads; it does not read every link (design part 3 §7.2).
    auto home = tk::Home::isolated("generation-perf-3000");
    const auto scope = home.dir() / "subos/box";
    rf::Plan plan;
    for (int i = 0; i != 3000; ++i) {
        const auto payload = home.dir() / "data/xpkgs" / std::format("fixture-x-tool-{}/1", i);
        tk::write_file(payload / "bin" / std::format("tool-{}", i), "#!/bin/sh\nexit 0\n");
        plan.links.push_back({std::format("usr/bin/tool-{}", i), payload / "bin" / std::format("tool-{}", i), "fixture"});
        plan.links.push_back({std::format("usr/lib/libtool-{}.so", i), payload / "bin" / std::format("tool-{}", i), "fixture"});
    }
    std::vector<int> generations;
    for (int sample = 0; sample != 3; ++sample) {
        auto sampled = plan;
        sampled.links.push_back({std::format("usr/share/sample-{}", sample), "/nonexistent", "fixture"});
        const auto generation = rf::commit(scope, sampled, "performance sample");
        expect(fatal(static_cast<bool>(generation))) << generation.error();
        generations.push_back(*generation);
    }
    std::vector<long long> switches;
    for (const int generation : generations) {
        const auto started = std::chrono::steady_clock::now();
        const auto switched = rf::switch_to(scope, generation, rf::Flush::Deferred);
        expect(fatal(static_cast<bool>(switched))) << switched.error();
        switches.push_back(std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - started).count());
    }
    std::ranges::sort(switches);
    std::cout << "generation_3000_payloads checked_switch_median_us=" << switches[1] << '\n';
    if (instrumented())
        skip("instrumented workload validated; runtime timing budgets require the mandatory "
             "static performance lane");
    // A budget is asserted where timings mean something: the static
    // performance lane runs this case alone (XLINGS_PERF_BUDGETS=1). A lane
    // that runs the suite in parallel measures its own contention -- the same
    // binary read 11.9 ms and 25.3 ms on two runs of one runner.
    if (const char* on = std::getenv("XLINGS_PERF_BUDGETS"); !on || std::string_view(on) != "1")
        skip((std::ostringstream{} << "workload validated; the timing budget is the static performance lane's").str());
    // Ten times the payloads within twice the 300-payload budget: the check
    // stats every payload root once (a rollback must not land on a deleted
    // one), so it grows with the payloads, not with their links. Measured:
    // 1.9 ms optimized, 3.0 ms unoptimized locally, 11.9 ms on a loaded
    // root-lane runner.
    expect(le(switches[1], 20'000));
}};

UTest RootGenerationPerf__OptimizedInventoryStillRefusesUnknownAndReplacedEntries{"RootGenerationPerf.OptimizedInventoryStillRefusesUnknownAndReplacedEntries", tag{"area:subos"}, clause{"ROOT-GEN-ATOMIC"}, clause{"ROOT-ROLLBACK"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("generation-inventory");
    const auto scope = home.dir() / "subos/box";
    const auto source = home.dir() / "data/xpkgs/fixture-x-tool/1/bin/tool";
    tk::write_file(source, "fixture executable");
    const rf::Plan plan{{{"usr/bin/tool", source, "fixture"}}, {}};
    const auto first = rf::commit(scope, plan, "first");
    expect(fatal(static_cast<bool>(first))) << first.error();
    auto changed = plan;
    changed.links.push_back({"usr/bin/other", source, "fixture"});
    const auto second = rf::commit(scope, changed, "second");
    expect(fatal(static_cast<bool>(second))) << second.error();
    const auto firstDir = scope / "root.gen" / std::to_string(*first);
    const auto unexpected = firstDir / "usr/user-directory/personal.txt";
    tk::write_file(unexpected, "user data");
    expect(!static_cast<bool>(rf::switch_to(scope, *first)));
    expect(!static_cast<bool>(rf::validate_generation(scope, *first)));
    expect(eq(rf::current(scope), std::optional<int>(*second)));
    expect(eq(tk::read_file(unexpected), "user data"));
    fs::remove(unexpected);
    fs::remove(unexpected.parent_path());
    const auto recorded = firstDir / "usr/bin/tool";
    fs::remove(recorded);
    tk::write_file(recorded, "user replacement");
    expect(!static_cast<bool>(rf::switch_to(scope, *first)));
    expect(!static_cast<bool>(rf::validate_generation(scope, *first)));
    expect(eq(rf::current(scope), std::optional<int>(*second)));
    expect(eq(tk::read_file(recorded), "user replacement"));
}};
