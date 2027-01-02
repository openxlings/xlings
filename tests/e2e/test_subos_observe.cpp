// Observability (C22, design §22): what happened in an instance, recorded by
// the supervisor outside it, read back through log / report / the interface,
// and never carrying a secret's value.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

struct Box {
    tk::Home home = tk::Home::isolated("observe");
    Box() {
        home.seed_sandbox_backend();
        auto r = home.xlings({"subos", "new", "box"});
        if (r.exit_code != 0) expect(false) << r.transcript();
    }
    std::vector<nlohmann::json> log(std::string kind) const {
        return home.xlings({"subos", "log", "box", "--json", "--kind", kind, "-n", "1000"}).json_lines();
    }
};

}  // namespace

E2E SubosObserve__EveryProgramALockedSandboxRunsIsRecorded{"SubosObserve.EveryProgramALockedSandboxRunsIsRecorded", tag{"area:subos"}, tag{"medium"}, clause{"OBS-EXEC"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:OBS-EXEC"}, [] {
    Box box;
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox=locked", "--", "/bin/sh", "-c",
                              "ls / >/dev/null; uname >/dev/null; echo done"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    std::vector<std::string> paths;
    for (auto& e : box.log("exec")) paths.push_back(e.value("path", ""));
    auto ran = [&](std::string_view tail) {
        return std::ranges::any_of(paths, [&](auto& p) { return p.ends_with(tail); });
    };
    // The command itself, as the system ran it: started by its descriptor (mcpplibs.os), its record
    // names the file /bin/sh is (dash, say), by whichever directory the system reached it.
    std::error_code ec;
    const auto shell = fs::canonical("/bin/sh", ec).filename().string();
    expect(static_cast<bool>(ran("/sh") || (!shell.empty() && ran("/" + shell)))) << nlohmann::json(paths).dump();
    expect(static_cast<bool>(ran("/ls"))) << nlohmann::json(paths).dump();
    expect(static_cast<bool>(ran("/uname"))) << nlohmann::json(paths).dump();

    auto report = box.home.xlings({"subos", "report", "box", "--json"});
    auto j = nlohmann::json::parse(report.out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << report.transcript();
    expect(fatal(!static_cast<bool>(j["sessions"].empty())));
    expect(ge(j["sessions"].back()["executions"].get<int>(), 3));
    expect(static_cast<bool>(j["sessions"].back()["exec_traced"].get<bool>()));
}};

// Asked for of a sandbox whose policy leaves the choice of who holds it: the record is there whoever does.
E2E SubosObserve__TheProgramsAreRecordedWhoeverHoldsTheSandbox{"SubosObserve.TheProgramsAreRecordedWhoeverHoldsTheSandbox", tag{"area:subos"}, tag{"medium"}, clause{"OBS-EXEC"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox=dev", "--observe", "full", "--", "/bin/sh", "-c", "ls / >/dev/null; echo done"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    const auto ran = box.log("exec");
    expect(std::ranges::any_of(ran, [](const auto& e) { return e.value("path", "").ends_with("/ls"); })) << nlohmann::json(ran).dump();
    const auto report = nlohmann::json::parse(box.home.xlings({"subos", "report", "box", "--json"}).out, nullptr, false);
    expect(fatal(report.is_object() && !report["sessions"].empty()));
    expect(report["sessions"].back()["exec_traced"].get<bool>());
}};

E2E SubosObserve__FilesChangedInAReadWriteMountAreListed{"SubosObserve.FilesChangedInAReadWriteMountAreListed", tag{"area:subos"}, tag{"medium"}, clause{"OBS-FS"}, clause{"OBS-LOG"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto work = box.home.root() / "work";
    fs::create_directories(work);
    tk::write_file(work / "untouched", "x");
    expect(fatal(eq(box.home.xlings({"subos", "config", "box", "--observe", "standard"}).exit_code, 0)));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto r = box.home.xlings({"subos", "exec", "box", "--mount", work.string() + ":/work", "--",
                              "/bin/sh", "-c", "echo new > /work/made; mkdir -p /work/d; echo x > /work/d/f"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    auto fs_events = box.log("fs");
    expect(fatal(!static_cast<bool>(fs_events.empty())));
    auto files = fs_events.back()["files"];
    std::set<std::string> got;
    for (auto& f : files) got.insert(f.get<std::string>());
    expect(static_cast<bool>(got.contains("made"))) << files.dump();
    expect(static_cast<bool>(got.contains("d/f"))) << files.dump();
    expect(!static_cast<bool>(got.contains("untouched"))) << files.dump();
    auto report = box.home.xlings({"subos", "report", "box"});
    expect(ne(report.out.find("files changed in rw mounts"), std::string::npos)) << report.out;
}};

E2E SubosObserve__TheInterfaceReadsTheAudit{"SubosObserve.TheInterfaceReadsTheAudit", tag{"area:subos"}, tag{"medium"}, clause{"OBS-IFACE-EVENTS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    expect(fatal(eq(box.home.xlings({"subos", "exec", "box", "--sandbox", "--", "true"}).exit_code, 0)));
    auto r = box.home.xlings({"interface", "subos_events", "--args",
                              R"({"name":"box","kind":"lifecycle"})"});
    int events = 0;
    for (auto& line : r.json_lines()) {
        if (line.value("dataKind", "") != "subos_event") continue;
        ++events;
        expect(eq(line["payload"]["kind"], "lifecycle"));
    }
    expect(ge(events, 2)) << r.transcript();
}};

E2E SubosObserve__TheAuditHasNamesNeverValues{"SubosObserve.TheAuditHasNamesNeverValues", tag{"area:subos"}, tag{"medium"}, clause{"OBS-REDACT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    expect(fatal(eq(box.home.xlings({"subos", "config", "box", "--env-pass", "GITHUB_TOKEN"}).exit_code, 0)));
    const std::map<std::string, std::string> env{{"GITHUB_TOKEN", "ghp-do-not-record-me"}};
    expect(fatal(eq(box.home.xlings({"subos", "start", "box"}).exit_code, 0)));
    auto r = box.home.xlings({"subos", "exec", "box", "--env", "API_SECRET=also-not-me", "--",
                              "/bin/sh", "-c", "test -n \"$GITHUB_TOKEN\" && echo passed-in"}, env);
    (void)box.home.xlings({"subos", "stop", "box", "-y"});
    expect(ne(r.out.find("passed-in"), std::string::npos)) << r.transcript();
    std::string all;
    for (auto it = fs::recursive_directory_iterator(box.home.dir() / "logs");
         it != std::default_sentinel; ++it)
        if (it->is_regular_file()) all += tk::read_file(it->path());
    expect(ne(all.find("GITHUB_TOKEN"), std::string::npos)) << "the name is recorded";
    expect(eq(all.find("ghp-do-not-record-me"), std::string::npos));
    expect(eq(all.find("also-not-me"), std::string::npos));
}};

E2E SubosObserve__InitialCommandArgumentsAreRedacted{"SubosObserve.InitialCommandArgumentsAreRedacted", tag{"area:subos"}, tag{"medium"}, clause{"OBS-REDACT"}, clause{"OBS-LIFECYCLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox", "--", "/bin/sh", "-c",
                              "test -n \"$1\" && echo executed", "_", "observe-argv-secret"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(ne(r.out.find("executed"), std::string::npos));
    auto events = box.log("lifecycle");
    bool started = false;
    for (const auto& e : events) {
        expect(eq(e.dump().find("observe-argv-secret"), std::string::npos));
        if (e.value("event", "") != "session-start") continue;
        started = true;
        expect(!static_cast<bool>(e["spec"].contains("argv")));
        expect(eq(e["spec"]["program"], "/bin/sh"));
        expect(eq(e["spec"]["argc"], 5));
        const auto session_file = box.home.dir() / "logs" / "subos" / "box" / "sessions"
                                  / (e["session"].get<std::string>() + ".ndjson");
        expect(static_cast<bool>(fs::is_regular_file(session_file)));
        expect(eq(tk::read_file(session_file).find("observe-argv-secret"), std::string::npos));
    }
    expect(static_cast<bool>(started));
}};

E2E SubosObserve__LockedRefusesAnUnwritableAuditBeforeStartingTheCommand{"SubosObserve.LockedRefusesAnUnwritableAuditBeforeStartingTheCommand", tag{"area:subos"}, tag{"medium"}, clause{"OBS-AUDIT-FAIL"}, clause{"OBS-LIFECYCLE"}, clause{"OBS-LOG"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    const auto journal = box.home.dir() / "logs" / "subos" / "box" / "events.ndjson";
    std::error_code ec;
    fs::remove(journal, ec);
    fs::create_directories(journal);
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox=locked", "--", "/bin/sh", "-c",
                              "echo AUDIT_COMMAND_RAN"});
    expect(eq(r.exit_code, 125)) << r.transcript();
    expect(ne(r.err.find("E_AUDIT_WRITE"), std::string::npos)) << r.transcript();
    expect(eq(r.out.find("AUDIT_COMMAND_RAN"), std::string::npos));
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "run" / "subos" / "box" / "session.json")));
}};

E2E SubosObserve__DevWarnsAndContinuesWhenTheAuditCannotBeWritten{"SubosObserve.DevWarnsAndContinuesWhenTheAuditCannotBeWritten", tag{"area:subos"}, tag{"medium"}, clause{"OBS-AUDIT-FAIL"}, clause{"OBS-LIFECYCLE"}, clause{"OBS-LOG"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    const auto journal = box.home.dir() / "logs" / "subos" / "box" / "events.ndjson";
    std::error_code ec;
    fs::remove(journal, ec);
    fs::create_directories(journal);
    auto r = box.home.xlings({"subos", "exec", "box", "--sandbox=dev", "--", "/bin/sh", "-c",
                              "echo AUDIT_COMMAND_RAN"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(ne(r.err.find("E_AUDIT_WRITE"), std::string::npos));
    expect(ne(r.out.find("AUDIT_COMMAND_RAN"), std::string::npos));
}};

E2E SubosObserve__LockedEndsALiveSessionWhenTheAuditBecomesUnwritable{"SubosObserve.LockedEndsALiveSessionWhenTheAuditBecomesUnwritable", tag{"area:subos"}, tag{"medium"}, clause{"OBS-AUDIT-FAIL"}, clause{"OBS-LIFECYCLE"}, clause{"OBS-LOG"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto declared = box.home.xlings({"subos", "config", "box", "--sandbox", "locked"});
    expect(fatal(eq(declared.exit_code, 0))) << declared.transcript();
    auto start = box.home.xlings({"subos", "start", "box"});
    expect(fatal(eq(start.exit_code, 0))) << start.transcript();
    const auto journal = box.home.dir() / "logs" / "subos" / "box" / "events.ndjson";
    expect(fatal(static_cast<bool>(fs::is_regular_file(journal))));
    expect(fatal(static_cast<bool>(fs::remove(journal))));
    fs::create_directory(journal);
    auto r = box.home.xlings({"subos", "exec", "box", "--", "/bin/sh", "-c", "echo AUDIT_COMMAND_RAN"});
    expect(eq(r.exit_code, 125)) << r.transcript();
    expect(ne(r.err.find("E_AUDIT_WRITE"), std::string::npos)) << r.transcript();
    expect(eq(r.out.find("AUDIT_COMMAND_RAN"), std::string::npos));
    const auto session = box.home.dir() / "run" / "subos" / "box" / "session.json";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (fs::exists(session) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    expect(!static_cast<bool>(fs::exists(session))) << "the supervisor must clean up the failed session";
}};
