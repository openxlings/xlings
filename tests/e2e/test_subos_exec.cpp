// Running commands in an instance from outside it (C12, design §12): the
// exec surface, its exit-code table, hot sessions, throwaway instances, file
// copies, and the interface capability agents use.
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
    tk::Home home = tk::Home::isolated("exec");
    Box() {
        home.seed_sandbox_backend();
        auto r = home.xlings({"subos", "new", "box"});
        if (r.exit_code != 0) expect(false) << r.transcript();
    }
    tk::RunResult exec(std::vector<std::string> args) const {
        std::vector<std::string> a{"subos", "exec"};
        a.insert(a.end(), args.begin(), args.end());
        return home.xlings(a);
    }
};

}  // namespace

E2E SubosExec__ArgvIsPassedVerbatimAndTheExitCodeIsTheCommands{"SubosExec.ArgvIsPassedVerbatimAndTheExitCodeIsTheCommands", tag{"area:subos"}, tag{"medium"}, clause{"F16"}, clause{"EXIT-CMD"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    Box box;
    // No shell between us and the command: the space and the quote arrive as
    // one argument each, untouched.
    auto r = box.exec({"box", "--", "/bin/sh", "-c", "printf '[%s]' \"$1\"; exit 5", "sh",
                       "a b 'c'"});
    expect(eq(r.exit_code, 5)) << r.transcript();
    expect(eq(r.out, "[a b 'c']"));
    expect(eq(r.err.find("entering"), std::string::npos)) << "exec announces nothing";
}};

E2E SubosExec__TheExitCodeTable{"SubosExec.TheExitCodeTable", tag{"area:subos"}, tag{"medium"}, clause{"EXIT-125"}, clause{"EXIT-126"}, clause{"EXIT-127"}, clause{"EXIT-124"}, clause{"EXIT-SIGNAL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    expect(eq(box.exec({"nosuch", "--", "true"}).exit_code, 125)) << "no such instance";
    expect(eq(box.exec({"box", "--sandbox", "--", "no-such-program"}).exit_code, 127));
    expect(eq(box.exec({"box", "--sandbox", "--", "/etc/passwd"}).exit_code, 126));
    expect(eq(box.exec({"box", "--sandbox", "--timeout", "1", "--", "sleep", "30"}).exit_code, 124));
    expect(eq(box.exec({"box", "--sandbox", "--", "/bin/sh", "-c", "kill -TERM $$"}).exit_code, 128 + 15));
    auto j = box.exec({"box", "--sandbox", "--json", "--", "/bin/sh", "-c", "exit 3"});
    expect(eq(j.exit_code, 3));
    auto last = j.err.substr(j.err.rfind('{'));
    auto result = nlohmann::json::parse(last, nullptr, false);
    expect(fatal(!static_cast<bool>(result.is_discarded()))) << j.transcript();
    expect(eq(result["exit"], 3));
    expect(eq(result["mode"], "sandbox"));
}};

E2E SubosExec__StartRunsAHotSessionThatExecJoinsAndStopEnds{"SubosExec.StartRunsAHotSessionThatExecJoinsAndStopEnds", tag{"area:subos"}, tag{"medium"}, clause{"SES-START-STOP"}, clause{"SES-JOIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto s = box.home.xlings({"subos", "start", "box", "--ttl", "60"});
    expect(fatal(eq(s.exit_code, 0))) << s.transcript();
    // Two commands, one session: what the first leaves in /tmp the second sees.
    expect(eq(box.exec({"box", "--", "/bin/sh", "-c", "echo hot > /tmp/state"}).exit_code, 0));
    auto r = box.exec({"box", "--", "cat", "/tmp/state"});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(eq(r.out, "hot\n"));
    expect(eq(box.home.xlings({"subos", "stop", "box", "-y"}).exit_code, 0));
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "run" / "subos" / "box" / "session.json")));
}};

E2E SubosExec__ATemporaryInstanceGoesAndItsAuditStays{"SubosExec.ATemporaryInstanceGoesAndItsAuditStays", tag{"area:subos"}, tag{"medium"}, clause{"SES-TEMP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    Box box;
    auto r = box.exec({"--temp", "--sandbox", "--json", "--", "/bin/sh", "-c", "echo t; exit 2"});
    expect(eq(r.exit_code, 2)) << r.transcript();
    auto result = nlohmann::json::parse(r.err.substr(r.err.rfind('{')), nullptr, false);
    expect(fatal(!static_cast<bool>(result.is_discarded()))) << r.transcript();
    const auto name = result.value("instance", "");
    expect(fatal(static_cast<bool>(name.starts_with("tmp-")))) << name;
    expect(!static_cast<bool>(fs::exists(box.home.dir() / "subos" / name)));
    expect(static_cast<bool>(fs::exists(box.home.dir() / "logs" / "subos" / name / "events.ndjson")));
    auto list = box.home.xlings({"subos", "list"});
    expect(eq(list.out.find(name), std::string::npos)) << "unregistered too";
}};

E2E SubosExec__CpCopiesIntoAndOutOfTheInstancesOwnTreesOnly{"SubosExec.CpCopiesIntoAndOutOfTheInstancesOwnTreesOnly", tag{"area:subos"}, tag{"medium"}, clause{"SES-CP"}, cap::xlings_bin, [] {
    Box box;
    auto host_file = box.home.root() / "in.txt";
    tk::write_file(host_file, "payload");
    auto in = box.home.xlings({"subos", "cp", host_file.string(), "box:/tmp/"});
    expect(fatal(eq(in.exit_code, 0))) << in.transcript();
    expect(eq(tk::read_file(box.home.dir() / "subos" / "box" / "tmp" / "in.txt"), "payload"));

    auto out_file = box.home.root() / "out.txt";
    auto out = box.home.xlings({"subos", "cp", "box:/tmp/in.txt", out_file.string()});
    expect(fatal(eq(out.exit_code, 0))) << out.transcript();
    expect(eq(tk::read_file(out_file), "payload"));

    auto refused = box.home.xlings({"subos", "cp", host_file.string(), "box:/etc/passwd"});
    expect(ne(refused.exit_code, 0));
}};

// What the instance planted in its own tree must not steer the owner's copy
// (docker's CVE-2018-15664 shape): a link is replaced or copied as a link,
// never written or read through.
E2E SubosExec__CpNeverFollowsALinkTheInstancePlanted{"SubosExec.CpNeverFollowsALinkTheInstancePlanted", tag{"area:subos"}, tag{"medium"}, clause{"SES-CP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, tag{"proves:isolation"}, clause{"isolation:SES-CP"}, cap::native_xlings, [] {
    Box box;
    const auto tmp = box.home.dir() / "subos" / "box" / "tmp";
    const auto victim = box.home.root() / "owner-bashrc";
    const auto victim_dir = box.home.root() / "owner-dir";
    fs::create_directories(tmp);
    fs::create_directories(victim_dir);
    tk::write_file(victim, "owner's own\n");
    fs::create_symlink(victim, tmp / "link");          // as a process inside would
    fs::create_symlink(victim_dir, tmp / "dirlink");
    auto payload = box.home.root() / "payload.txt";
    tk::write_file(payload, "from the owner\n");

    // In, onto the link: the link is replaced, the owner's file untouched.
    auto in = box.home.xlings({"subos", "cp", payload.string(), "box:/tmp/link"});
    expect(eq(in.exit_code, 0)) << in.transcript();
    expect(eq(tk::read_file(victim), "owner's own\n"));
    expect(!static_cast<bool>(fs::is_symlink(tmp / "link")));
    expect(eq(tk::read_file(tmp / "link"), "from the owner\n"));

    // In, through a linked directory: refused, nothing lands outside.
    auto through = box.home.xlings({"subos", "cp", payload.string(), "box:/tmp/dirlink/x"});
    expect(ne(through.exit_code, 0)) << through.transcript();
    expect(!static_cast<bool>(fs::exists(victim_dir / "x")));

    // Out: a link is copied as a link, not as what it points at.
    fs::create_symlink(victim, tmp / "secret");
    const auto got = box.home.root() / "got";
    auto out = box.home.xlings({"subos", "cp", "box:/tmp/secret", got.string()});
    expect(eq(out.exit_code, 0)) << out.transcript();
    expect(static_cast<bool>(fs::is_symlink(got))) << "the link's target was read on the owner's behalf";
}};

E2E SubosExec__TheInterfaceRunsArgvAndReturnsTheExitCode{"SubosExec.TheInterfaceRunsArgvAndReturnsTheExitCode", tag{"area:subos"}, tag{"medium"}, clause{"F16"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    Box box;
    nlohmann::json args{{"name", "box"}, {"argv", {"/bin/sh", "-c", "echo from-iface; exit 3"}}};
    auto r = box.home.xlings({"interface", "subos_exec", "--args", args.dump()});
    std::string output;
    std::optional<int> exitCode;
    for (auto& line : r.json_lines()) {
        if (line.value("kind", "") == "data" && line.value("dataKind", "") == "subos_exec_output")
            output += line["payload"].value("data", "");
        if (line.value("kind", "") == "result") exitCode = line.value("exitCode", -1);
    }
    expect(ne(output.find("from-iface"), std::string::npos)) << r.transcript();
    expect(fatal(static_cast<bool>(exitCode.has_value()))) << r.transcript();
    expect(eq(*exitCode, 3));
}};

E2E SubosExec__TheInterfaceSaysWhatASubosDeclaresForItsPrograms{"SubosExec.TheInterfaceSaysWhatASubosDeclaresForItsPrograms", tag{"area:subos"}, tag{"medium"}, clause{"IFACE-SUBOS-ENV"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    Box box;
    // What a package's config declares (subos.env), as it is recorded: the
    // active version's section counts, a dormant one's does not.
    const auto file = box.home.dir() / "subos" / "box" / ".xlings.json";
    auto doc = nlohmann::json::parse(tk::read_file(file), nullptr, false);
    expect(fatal(static_cast<bool>(doc.is_object()))) << tk::read_file(file);
    doc["workspace"]["probe"] = {{"active", "2.0"}};
    doc["subos_info"]["envs"]["probe@2.0"] = nlohmann::json::array(
        {{{"var", "XLINGS_PROBE_DIRS"}, {"op", "prepend"}, {"value", "${subosdir}/share/probe"}}});
    doc["subos_info"]["envs"]["probe@1.0"] = nlohmann::json::array(
        {{{"var", "XLINGS_PROBE_OLD"}, {"op", "set"}, {"value", "${subosdir}/old"}}});
    tk::write_file(file, doc.dump(2));

    auto r = box.home.xlings({"interface", "subos_env", "--args", nlohmann::json{{"name", "box"}}.dump()});
    nlohmann::json vars;
    for (auto& line : r.json_lines())
        if (line.value("kind", "") == "data" && line.value("dataKind", "") == "subos_env")
            vars = line["payload"].value("vars", nlohmann::json::array());
    expect(fatal(eq(vars.size(), 1u))) << r.transcript();
    expect(eq(vars[0].value("var", ""), "XLINGS_PROBE_DIRS"));
    expect(eq(vars[0].value("op", ""), "prepend"));
    expect(eq(fs::path(vars[0].value("value", "")), box.home.dir() / "subos" / "box" / "share" / "probe"));

    auto missing = box.home.xlings({"interface", "subos_env", "--args", nlohmann::json{{"name", "nosuch"}}.dump()});
    bool said = false;
    for (auto& line : missing.json_lines())
        said = said || (line.value("kind", "") == "error" && line.value("message", "").find("nosuch") != std::string::npos);
    expect(static_cast<bool>(said)) << missing.transcript();
}};
