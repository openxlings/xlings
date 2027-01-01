// Release budgets from Part 1 §21.1 and Part 2 §15. Candidate and baseline
// use the same blocking fork/exec/wait runner; testkit's polling is not timed.
import luban.testkit;
import xlings.test.support.presenter;
import std;
import nlohmann.json;
import luban.platform;
import luban.okelf;
import luban.subos.caps;
import luban.subos.ports;
import luban.subos.spec;
import luban.subos.backend.provider;
import luban.subos.backend;
import luban.subos.policy;
import luban.subos.home_view;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace p = luban::platform;
namespace subos = luban::subos;
using Json = nlohmann::json;

namespace {

bool static_candidate() {
    const auto elf = luban::okelf::read(tk::xlings_binary());
    return elf && elf->interpreter.empty();
}

struct Box {
    tk::Home home = tk::Home::isolated("perf");
    Box() {
        if (!home.seed_sandbox_backend()) throw std::runtime_error("no real sandbox backend");
        // A single-file candidate installs its store image on a cold home's first run; an isolated
        // home starts with a config already, so give it that installed store before timing. The
        // budgets measure the command's dispatch, not the carried container's load.
        const auto seedConfig = tk::read_file(home.dir() / ".xlings.json");
        fs::remove(home.dir() / ".xlings.json");
        const auto bootstrapped = home.xlings({"--version"});
        if (bootstrapped.exit_code != 0) throw std::runtime_error(bootstrapped.transcript());
        tk::write_file(home.dir() / ".xlings.json", seedConfig);
        const auto created = home.xlings({"subos", "new", "box"});
        if (created.exit_code != 0) throw std::runtime_error(created.transcript());
        fs::create_directories(home.dir() / "bin");
        tk::place_entry(home.dir() / "bin/xlings");
    }
    ~Box() { (void)home.xlings({"subos", "stop", "box", "-y"}); }
    bool running() const { return fs::exists(home.dir() / "run/subos/box/session.json"); }
    std::vector<std::string> exec(std::string name, std::vector<std::string> command) const {
        std::vector<std::string> argv{tk::xlings_binary().string(), "subos", "exec", std::move(name), "--sandbox=bwrap", "--"};
        argv.insert(argv.end(), command.begin(), command.end());
        return argv;
    }
};

struct Environment {
    std::map<std::string, std::string> previous = tk::inherited_env();
    std::map<std::string, std::string> applied;
    fs::path cwd = fs::current_path();
    Environment(const std::map<std::string, std::string>& values, const fs::path& directory)
        : applied(values) {
        fs::current_path(directory);
        for (const auto& [name, value] : previous) p::unset_env_variable(name);
        for (const auto& [name, value] : applied) p::set_env_variable(name, value);
    }
    ~Environment() {
        for (const auto& [name, value] : applied) p::unset_env_variable(name);
        for (const auto& [name, value] : previous) p::set_env_variable(name, value);
        std::error_code ignored;
        fs::current_path(cwd, ignored);
    }
};

long long measured(const std::vector<std::string>& argv,
                   const std::map<std::string, std::string>& environment, const fs::path& cwd) {
    Environment restored{environment, cwd};
    const auto started = std::chrono::steady_clock::now();
    const int result = p::run_argv(argv);
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started).count();
    if (result != 0) throw std::runtime_error("performance command failed: " + Json(argv).dump() + " exit=" + std::to_string(result));
    return elapsed;
}

long long median_of(std::vector<long long> values) {
    std::ranges::sort(values);
    return values.at(values.size() / 2);
}

struct Samples {
    std::vector<long long> candidate, baseline, overhead;
    long long median() const { return median_of(overhead); }
    // A budget is what xlings may add on the machine it was set on (a hosted
    // ubuntu-24.04 runner, 2026-10, where the direct baseline took
    // `reference_us`). On a slower machine everything is slower, the direct
    // baseline as much as xlings: measured on two runner generations, the
    // baseline and every overhead moved by the same 1.3x. The budget moves
    // with the baseline, never below its own value, at most twice.
    long long budget(long long nominal_us, long long reference_us) const {
        const double factor = std::clamp(static_cast<double>(median_of(baseline)) / reference_us, 1.0, 2.0);
        return static_cast<long long>(nominal_us * factor);
    }
    void print(std::string_view label, long long budget) const {
        std::cout << Json{{"perf", label}, {"candidate_us", candidate}, {"baseline_us", baseline},
                         {"paired_overhead_us", overhead}, {"median_overhead_us", median()},
                         {"budget_us", budget}}.dump() << '\n';
    }
};

// One line per stage of a case, written before the stage starts (xlings#780: a case ended with 139
// once in acceptance and nothing said how far it had come).
void stage_(std::string_view label, std::string_view what) {
    std::cerr << "[" << label << "] " << what << std::endl;
}

Samples paired(const std::vector<std::string>& candidate, const std::vector<std::string>& baseline,
               const std::map<std::string, std::string>& candidateEnv,
               const std::map<std::string, std::string>& baselineEnv, const fs::path& cwd) {
    for (int warm = 0; warm != 3; ++warm) {
        (void)measured(baseline, baselineEnv, cwd);
        (void)measured(candidate, candidateEnv, cwd);
    }
    Samples samples;
    for (int sample = 0; sample != 11; ++sample) {
        long long actual{}, direct{};
        if (sample % 2 == 0) {
            direct = measured(baseline, baselineEnv, cwd);
            actual = measured(candidate, candidateEnv, cwd);
        } else {
            actual = measured(candidate, candidateEnv, cwd);
            direct = measured(baseline, baselineEnv, cwd);
        }
        samples.candidate.push_back(actual);
        samples.baseline.push_back(direct);
        samples.overhead.push_back(actual - direct);
    }
    return samples;
}

struct DirectBackend {
    std::vector<std::string> argv;
    std::map<std::string, std::string> env;
};

// The pre-supervisor execution shape, generated from the same view policy,
// mounts and namespaces. This is an equivalent direct-provider baseline,
// not a claim to have measured an historical release artifact.
DirectBackend direct_backend(const Box& box, const std::vector<std::string>& command) {
    const luban::subos::HomeView home{box.home.dir()};
    const auto environment = box.home.env();
    const auto caps = luban::subos::caps::probe(home, luban::subos::Ports{});
    luban::subos::spec::Request request{
        .instance = "box", .instance_dir = home.instance("box"), .user = environment.at("USER"),
        .argv = command, .preferred = luban::subos::spec::Backend::Bwrap, .host_env = environment};
    const auto compiled = luban::subos::backend::compile(luban::subos::policy::legacy(), home, caps, request);
    if (!compiled) throw std::runtime_error("direct-provider baseline did not compile");
    if (compiled->backend != luban::subos::spec::Backend::Bwrap || compiled->mounts.empty() || !compiled->unshare_pid)
        throw std::runtime_error("direct-provider baseline omitted the sandbox");
    return {luban::subos::backend::provider::bwrap_argv(*compiled), luban::subos::backend::provider::process_env(*compiled, environment)};
}

} // namespace

E2E SubosPerf__AShimInsideASandboxDispatchesWithoutTheBroker{"SubosPerf.AShimInsideASandboxDispatchesWithoutTheBroker", tag{"area:subos"}, tag{"medium"}, clause{"PERF-SHIM"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:PERF-SHIM"}, [] {
    if (!static_candidate()) skip((std::ostringstream{} << "release performance requires a static candidate").str());
    Box box;
    fs::create_directories(box.home.dir() / "subos/box/bin");
    fs::create_symlink("../../../bin/xlings", box.home.dir() / "subos/box/bin/true");
    const auto script = "shim_path=" + p::shell_quote((box.home.dir() / "subos/box/bin/true").string()) + R"SH(
        printf '%s\n' "$shim_path"
        shim() { i=0; while [ "$i" -lt 40 ]; do "$shim_path" || exit; i=$((i+1)); done; }
        direct() { i=0; while [ "$i" -lt 40 ]; do /bin/true || exit; i=$((i+1)); done; }
        sample=0
        while [ "$sample" -lt 7 ]; do
            a=$(date +%s%N)
            if [ $((sample % 2)) -eq 0 ]; then
                shim; b=$(date +%s%N); direct; c=$(date +%s%N)
                echo $(((b-a)/40/1000)) $(((c-b)/40/1000))
            else
                direct; b=$(date +%s%N); shim; c=$(date +%s%N)
                echo $(((c-b)/40/1000)) $(((b-a)/40/1000))
            fi
            sample=$((sample+1))
        done
    )SH";
    const auto result = box.home.xlings({"subos", "exec", "box", "--sandbox=bwrap", "--", "/bin/sh", "-c", script});
    expect(fatal(eq(result.exit_code, 0))) << result.transcript();
    // `true` may be a shell builtin; the explicit shim path above guarantees
    // every measured shim invocation executes the candidate dispatcher.
    std::istringstream lines(result.out);
    std::string line;
    expect(fatal(static_cast<bool>(std::getline(lines, line))));
    expect(eq(line, (box.home.dir() / "subos/box/bin/true").string()));
    Samples samples;
    while (std::getline(lines, line)) {
        std::istringstream values(line);
        long long shim{}, direct{};
        expect(fatal(static_cast<bool>(values >> shim >> direct))) << line;
        samples.candidate.push_back(shim); samples.baseline.push_back(direct);
        samples.overhead.push_back(shim - direct);
    }
    expect(fatal(eq(samples.overhead.size(), 7u))) << result.transcript();
    const auto budget = samples.budget(10'000, 340);
    samples.print("shim_vs_direct_inside_bwrap", budget);
    expect(lt(samples.median(), budget));
    const auto events = tk::read_file(box.home.dir() / "logs/subos/box/events.ndjson");
    expect(eq(events.find("\"kind\":\"perm\""), std::string::npos)) << events;
}};

E2E SubosPerf__JoiningARunningSessionAddsAtMostFiveMilliseconds{"SubosPerf.JoiningARunningSessionAddsAtMostFiveMilliseconds", tag{"area:subos"}, tag{"medium"}, clause{"PERF-EXEC-HOT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:PERF-EXEC-HOT"}, [] {
    if (!static_candidate()) skip((std::ostringstream{} << "release performance requires a static candidate").str());
    Box box;
    const auto started = box.home.xlings({"subos", "start", "box", "--sandbox=bwrap", "--ttl", "60s"});
    expect(fatal(eq(started.exit_code, 0))) << started.transcript();
    expect(fatal(static_cast<bool>(box.running())));
    const auto session = tk::read_file(box.home.dir() / "run/subos/box/session.json");
    Samples samples;
    expect(fatal(nothrow([&] { samples = paired(box.exec("box", {"/bin/true"}), {"/bin/true"},
                                    box.home.env(), box.home.env(), box.home.root()); })));
    // The direct baseline is a bare start, and a start is mcpplibs.os' since the platform moved onto
    // it: on the same runners it takes 0.42 of what the former start took (1065-1141 us -> 449 us),
    // so the reference, set with the former start (508 us), is that ratio of it.
    const auto budget = samples.budget(5'000, 215);
    samples.print("hot_exec_vs_direct_exec", budget);
    expect(le(samples.median(), budget));
    expect(eq(tk::read_file(box.home.dir() / "run/subos/box/session.json"), session));
}};

E2E SubosPerf__ColdExecAddsAtMostTenMillisecondsToTheDirectProvider{"SubosPerf.ColdExecAddsAtMostTenMillisecondsToTheDirectProvider", tag{"area:subos"}, tag{"medium"}, clause{"PERF-EXEC-COLD"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:PERF-EXEC-COLD"}, [] {
    if (!static_candidate()) skip((std::ostringstream{} << "release performance requires a static candidate").str());
    Box box;
    const auto environment = box.home.env();
    expect(fatal(nothrow([&] { (void)measured(box.exec("box", {"/bin/true"}), environment, box.home.root()); })));
    expect(fatal(!static_cast<bool>(box.running()))) << "cold samples must not join a previous session";
    DirectBackend direct;
    expect(fatal(nothrow([&] { direct = direct_backend(box, {"/bin/true"}); })));
    Samples samples;
    expect(fatal(nothrow([&] { samples = paired(box.exec("box", {"/bin/true"}), direct.argv,
                                    environment, direct.env, box.home.root()); })));
    expect(fatal(!static_cast<bool>(box.running())));
    const auto budget = samples.budget(10'000, 4935);
    samples.print("cold_exec_vs_equivalent_direct_provider", budget);
    expect(le(samples.median(), budget));
}};

E2E SubosPerf__RootEntryWithACheckedPayloadClosureAddsAtMostOneHundredMilliseconds{"SubosPerf.RootEntryWithACheckedPayloadClosureAddsAtMostOneHundredMilliseconds", tag{"area:subos"}, tag{"medium"}, clause{"PERF-ROOT-ENTRY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:PERF-ROOT-ENTRY"}, [] {
    if (!static_candidate()) skip((std::ostringstream{} << "release performance requires a static candidate").str());
    constexpr std::string_view label = "root-perf";
    stage_(label, "the box and the root");
    Box box;
    const auto created = xlings::test::new_root(box.home, "root-perf");
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    stage_(label, "the checked payload closure");
    const auto payload = box.home.dir() / "data/xpkgs/fixture-x-xlings/1.0.0";
    fs::create_directories(payload / "bin");
    tk::place_entry(payload / "bin/xlings");
    tk::write_file(payload / ".xlings-resolution.json", R"({"package":"fixture:xlings@1.0.0","deps":[]})");
    auto primary = Json::parse(tk::read_file(box.home.dir() / ".xlings.json"));
    primary["versions"]["xlings"] = {{"type", "program"},
        {"versions", {{"fixture:1.0.0", {{"path", (payload / "bin").string()}}}}}};
    primary.erase("dbIndex");
    tk::write_file(box.home.dir() / ".xlings.json", primary.dump());
    fs::remove(box.home.dir() / "data/versions.json");
    auto workspace = Json::parse(tk::read_file(box.home.dir() / "subos/root-perf/.xlings.json"));
    workspace["workspace"]["xlings"] = {{"active", "fixture:1.0.0"}, {"installed", {"fixture:1.0.0"}}};
    tk::write_file(box.home.dir() / "subos/root-perf/.xlings.json", workspace.dump());
    Samples samples;
    stage_(label, "paired samples: the root's entry and the view's");
    expect(fatal(nothrow([&] { samples = paired(box.exec("root-perf", {"/usr/bin/xlings", "--version"}),
                                    box.exec("box", {(payload / "bin/xlings").string(), "--version"}),
                                    box.home.env(), box.home.env(), box.home.root()); })));
    stage_(label, "the budget and the root's state");
    const auto budget = samples.budget(100'000, 11608);
    samples.print("root_exact_closure_vs_view_cold_exec", budget);
    expect(le(samples.median(), budget));
    expect(static_cast<bool>(fs::is_symlink(box.home.dir() / "subos/root-perf/root/usr/bin/xlings")));
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "run/subos/root-perf/session.json")));
}};
