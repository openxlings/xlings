// The telemetry kit (base/libs/telemetry; design 2026-10-22 §8.1): metrics
// by name are exact under threads and their quantiles bounded; the flight
// recorder keeps the last records in order; the log writes one object a
// line, filters by level, rotates, and the recorder still holds what the
// file's level left out; spans feed histograms and, while profiling, a
// trace; a dump gathers everything and names a provider that failed;
// `control` is the whole interface.
import xlings.test.support;
import std;
import luban.telemetry;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = luban::telemetry::Json;

namespace {

std::vector<Json> lines_of(const fs::path& p) {
    std::ifstream in(p);
    std::vector<Json> out;
    for (std::string line; std::getline(in, line);) out.push_back(Json::parse(line));
    return out;
}

}  // namespace

UTest Telemetry__MetricsAreExactUnderThreadsAndQuantilesBounded{"Telemetry.MetricsAreExactUnderThreadsAndQuantilesBounded", tag{"luban"}, tag{"area:luban"}, clause{"TELEMETRY-METRICS"}, [] {
    luban::telemetry::Registry r;
    auto& c = r.counter("t.calls");
    auto& h = r.histogram("t.latency");
    auto& g = r.gauge("t.queue");
    {
        std::vector<std::jthread> ts;
        for (int t = 0; t < 8; ++t)
            ts.emplace_back([&] {
                for (std::uint64_t k = 1; k <= 10'000; ++k) {
                    c.add();
                    h.record(k);
                    g.add(1);
                    g.add(-1);
                }
            });
    }
    expect(eq(c.value(), 80'000u));
    expect(eq(h.count(), 80'000u));
    expect(eq(h.sum(), 8u * 10'000u * 10'001u / 2u));
    expect(eq(h.max(), 10'000u));
    expect(eq(g.value(), 0));
    expect(ge(g.high(), 1));
    // The median of 1..10000 is 5000, in [4096, 8192): reported as that bucket's upper bound.
    expect(eq(h.quantile(0.5), 8191u));
    expect(eq(h.quantile(1.0), 10'000u));   // never above the largest seen
    expect(eq(&r.counter("t.calls"), &c));  // one instrument a name

    const auto s = r.snapshot();
    expect(eq(s["counters"]["t.calls"], 80'000u));
    expect(eq(s["histograms"]["t.latency"]["unit"], "ns"));
    expect(eq(s["histograms"]["t.latency"]["count"], 80'000u));
    expect(static_cast<bool>(s["histograms"]["t.latency"]["buckets"].is_array()));
    expect(eq(s["gauges"]["t.queue"]["value"], 0));
    r.reset();
    expect(eq(c.value(), 0u));
    expect(eq(h.count(), 0u));
    expect(eq(h.quantile(0.5), 0u));
}};

UTest Telemetry__TheRecorderKeepsTheLastInOrder{"Telemetry.TheRecorderKeepsTheLastInOrder", tag{"luban"}, tag{"area:luban"}, clause{"TELEMETRY-RECORDER"}, [] {
    luban::telemetry::Recorder rec(4);
    for (int k = 0; k < 10; ++k) rec.add(luban::telemetry::Record{.name = std::to_string(k)});
    expect(eq(rec.total(), 10u));
    const auto all = rec.last();
    expect(fatal(eq(all.size(), 4u)));
    expect(eq(all.front().name, "6"));
    expect(eq(all.back().name, "9"));
    const auto two = rec.last(2);
    expect(fatal(eq(two.size(), 2u)));
    expect(eq(two[0].name, "8"));
    expect(eq(two[1].name, "9"));
    luban::telemetry::Recorder few(8);
    few.add(luban::telemetry::Record{.name = "a"});
    few.add(luban::telemetry::Record{.name = "b"});
    expect(fatal(eq(few.last().size(), 2u)));
    expect(eq(few.last()[0].name, "a"));
}};

UTest Telemetry__TheLogIsOneObjectALineFilteredRotatedAndRecorded{"Telemetry.TheLogIsOneObjectALineFilteredRotatedAndRecorded", tag{"luban"}, tag{"area:luban"}, clause{"TELEMETRY-LOG"}, [] {
    auto home = tk::Home::isolated("telemetry-log");
    const auto file = home.root() / "logs" / "t.ndjson";
    luban::telemetry::Log log({.file = file, .level = luban::telemetry::Level::info, .component = "test", .rotate_bytes = 400, .keep = 2});
    expect(fatal(static_cast<bool>(log.is_open())));
    log.debug("only-recorded", {{"k", 1}});
    log.info("connect", {{"node", "n1"}});
    log.warn("slow", {{"queued", 42}});
    auto lines = lines_of(file);
    expect(fatal(eq(lines.size(), 2u)));
    expect(eq(lines[0]["event"], "connect"));
    expect(eq(lines[0]["component"], "test"));
    expect(eq(lines[0]["level"], "info"));
    expect(eq(lines[0]["node"], "n1"));
    expect(static_cast<bool>(lines[0].contains("ts")));
    expect(eq(lines[1]["queued"], 42));
    // The debug line is not in the file, but the flight recorder has it.
    bool recorded = false;
    for (const auto& r : luban::telemetry::recorder().last(64))
        recorded = recorded || (r.name == "only-recorded" && r.category == "test" && r.level == luban::telemetry::Level::debug);
    expect(static_cast<bool>(recorded));
    // Past 400 bytes the file moves to .1, then .2; never more than `keep`.
    for (int k = 0; k < 40; ++k) log.info("fill", {{"k", k}, {"pad", std::string(40, 'x')}});
    expect(static_cast<bool>(fs::exists(file.string() + ".1")));
    expect(static_cast<bool>(fs::exists(file.string() + ".2")));
    expect(!static_cast<bool>(fs::exists(file.string() + ".3")));
    expect(lt(fs::file_size(file), 400u));
    for (const auto& l : lines_of(file.string() + ".1")) expect(eq(l["event"], "fill"));
    // A level asked at run time.
    log.set_level(luban::telemetry::Level::warn);
    const auto before = lines_of(file).size();
    log.info("quiet");
    expect(eq(lines_of(file).size(), before));
    // A file it cannot write is said on the recorder, not thrown.
    fs::create_directories(home.root() / "a-dir.ndjson");
    luban::telemetry::Log bad({.file = home.root() / "a-dir.ndjson", .component = "bad"});
    expect(!static_cast<bool>(bad.is_open()));
    bad.error("lost");
    bool said = false;
    for (const auto& r : luban::telemetry::recorder().last(64)) said = said || (r.name == "log-unwritable" && r.category == "bad");
    expect(static_cast<bool>(said));
}};

UTest Telemetry__SpansFeedHistogramsAndWhileProfilingATrace{"Telemetry.SpansFeedHistogramsAndWhileProfilingATrace", tag{"luban"}, tag{"area:luban"}, clause{"TELEMETRY-PROFILE"}, [] {
    luban::telemetry::name_thread("test-main");
    auto& h = luban::telemetry::metrics().histogram("t.span.work");
    h.reset();
    luban::telemetry::set_profiling(false);
    const auto before = luban::telemetry::recorder().total();
    { luban::telemetry::Span s("work", &h, "test"); }
    expect(eq(h.count(), 1u));
    expect(eq(luban::telemetry::recorder().total(), before));   // off: no record
    { luban::telemetry::Span s("nothing", &h, "test"); s.discard(); }
    expect(eq(h.count(), 1u));

    expect(eq(luban::telemetry::control("profile on")["profiling"], true));
    {
        luban::telemetry::Span outer("frame", &h, "test");
        luban::telemetry::Span inner("compose", nullptr, "test");
        luban::telemetry::mark("sent", "test", {{"bytes", 10}});
    }
    expect(eq(luban::telemetry::control("profile off")["profiling"], false));
    expect(eq(h.count(), 2u));

    const auto trace = luban::telemetry::control("trace");
    expect(fatal(static_cast<bool>(trace["traceEvents"].is_array())));
    bool frame = false, compose = false, sent = false, thread_named = false;
    for (const auto& e : trace["traceEvents"]) {
        if (e["ph"] == "X" && e["name"] == "frame") frame = e["dur"].get<double>() >= 0.0 && e["cat"] == "test";
        if (e["ph"] == "X" && e["name"] == "compose") compose = true;
        if (e["ph"] == "i" && e["name"] == "sent") sent = e["args"]["bytes"] == 10;
        if (e["ph"] == "M" && e["name"] == "thread_name" && e["args"]["name"] == "test-main") thread_named = true;
    }
    expect(static_cast<bool>(frame));
    expect(static_cast<bool>(compose));
    expect(static_cast<bool>(sent));
    expect(static_cast<bool>(thread_named));
}};

UTest Telemetry__ADumpGathersEverythingAndNamesAFailedProvider{"Telemetry.ADumpGathersEverythingAndNamesAFailedProvider", tag{"luban"}, tag{"area:luban"}, clause{"TELEMETRY-DUMP"}, [] {
    auto home = tk::Home::isolated("telemetry-dump");
    luban::telemetry::identify("telemetry-test");
    luban::telemetry::metrics().counter("t.dump.seen").add(3);
    luban::telemetry::provide("test.windows", [] { return Json{{"open", 2}}; });
    luban::telemetry::provide("test.broken", []() -> Json { throw std::runtime_error("the list is locked"); });
    luban::telemetry::log().info("before-the-dump");

    const auto d = luban::telemetry::dump();
    expect(eq(d["telemetry"], "0.1"));
    expect(eq(d["program"], "telemetry-test"));
    expect(eq(d["metrics"]["counters"]["t.dump.seen"], 3u));
    expect(eq(d["state"]["test.windows"]["open"], 2));
    expect(ne(d["state"]["test.broken"]["error"].get<std::string>().find("the list is locked"), std::string::npos));
    bool before = false;
    for (const auto& r : d["recent"]) before = before || r["name"] == "before-the-dump";
    expect(static_cast<bool>(before));
    expect(static_cast<bool>(d.contains("uptime_ns")));

    luban::telemetry::withdraw("test.broken");
    expect(!static_cast<bool>(luban::telemetry::dump()["state"].contains("test.broken")));

    const auto written = luban::telemetry::dump_to(home.root() / "dumps");
    expect(fatal(static_cast<bool>(written.has_value()))) << written.error();
    expect(static_cast<bool>(written->filename().string().starts_with("telemetry-test-")));
    std::ifstream in(*written);
    const auto back = Json::parse(in);
    expect(eq(back["state"]["test.windows"]["open"], 2));

    // The interface, one word or two.
    expect(static_cast<bool>(luban::telemetry::control("metrics")["metrics"]["counters"].contains("t.dump.seen")));
    expect(le(luban::telemetry::control("recent 3")["recent"].size(), 3u));
    expect(eq(luban::telemetry::control("level debug")["level"], "debug"));
    expect(eq(luban::telemetry::log().level(), luban::telemetry::Level::debug));
    luban::telemetry::log().set_level(luban::telemetry::Level::info);
    const auto unknown = luban::telemetry::control("make coffee");
    expect(static_cast<bool>(unknown.contains("error")));
    expect(static_cast<bool>(unknown["requests"].is_array()));
    expect(eq(luban::telemetry::control("reset")["reset"], true));
    expect(eq(luban::telemetry::metrics().counter("t.dump.seen").value(), 0u));
    luban::telemetry::withdraw("test.windows");
}};
