// Who enters an environment, how it is held, and what is recorded of a start in it (design 2026-12-30): an owner
// that enters its instance is taken at its word, a boundary is said in one of three words, a hook leaves a record
// also where it succeeds, and the home of a system its owner enters is prepared by one verb that starts nothing.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.service.present;
import xlings.core.home.prefix_domain;
import xlings.test.support.presenter;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

tk::Home ready(std::string_view name) {
    auto home = tk::Home::isolated(name);
    tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

std::string owner(Json more) {
    auto file = Json::parse(xlings::test::root_owner());
    file.update(more);
    return file.dump();
}

// The lines of one kind in the journal of the operation `trace`.
std::vector<Json> recorded(const tk::Home& home, std::string_view trace, std::string_view kind) {
    std::vector<Json> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(home.dir() / "logs/ops", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename() != std::format("{}.ndjson", trace)) continue;
        std::istringstream in(tk::read_file(it->path()));
        for (std::string text; std::getline(in, text);)
            if (auto line = Json::parse(text, nullptr, false); line.is_object() && line.value("line", "") == kind) out.push_back(line);
    }
    return out;
}

std::set<std::string> keys(const Json& object) {
    std::set<std::string> out;
    for (auto it = object.begin(); it != object.end(); ++it) out.insert(it.key());
    return out;
}

}  // namespace

E2E Environment__ARootItsOwnerEntersIsMadeWithoutAskingWhetherThisHostCanEnterIt{"Environment.ARootItsOwnerEntersIsMadeWithoutAskingWhetherThisHostCanEnterIt", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-ENTERED-BY"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = ready("entered-by");
    xlings::test::place_presenter(home.dir());
    const std::map<std::string, std::string> traced{{"XLINGS_TRACE", "caps"}};
    // The question is a probe of bwrap: seen where xlings enters the root, never where its owner does.
    auto asked = home.xlings({"subos", "new", "ours", "--rootfs", "--owner", xlings::test::root_owner()}, traced);
    expect(fatal(eq(asked.exit_code, 0))) << asked.transcript();
    expect(asked.err.contains("[trace:caps]")) << asked.transcript();
    auto left = home.xlings({"subos", "new", "theirs", "--rootfs", "--owner", owner({{"enters", "owner"}})}, traced);
    expect(fatal(eq(left.exit_code, 0))) << left.transcript();
    expect(!left.err.contains("[trace:caps]")) << left.transcript();
    expect(luban::subos::rootfs::current(luban::subos::HomeView{home.dir()}.instance("theirs")).has_value()) << "made and presented";

    // It is nobody's to enter but its owner's: each command that would says the owner's.
    for (const auto& command : {std::vector<std::string>{"subos", "use", "theirs"}, {"subos", "use", "theirs", "--cmd", "true"},
                                {"subos", "start", "theirs"}, {"subos", "exec", "theirs", "--", "true"}}) {
        auto refused = home.xlings(command);
        expect(eq(refused.exit_code, command[1] == "exec" ? 125 : 1)) << refused.transcript();
        expect(refused.transcript().contains("luban enter theirs")) << refused.transcript();
    }
    auto status = Json::parse(home.xlings({"subos", "status", "theirs", "--json"}).out, nullptr, false);
    expect(fatal(status.is_object()));
    expect(eq(status.value("entered_by", ""), "owner"));
    expect(!status["effective"].contains("boundary")) << "how its owner holds it is not xlings' to say";
    expect(eq(Json::parse(home.xlings({"subos", "status", "ours", "--json"}).out).value("entered_by", ""), "xlings"));

    // Any other word is an error before anything is made.
    auto odd = home.xlings({"subos", "new", "odd", "--rootfs", "--owner", owner({{"enters", "somebody"}})});
    expect(ne(odd.exit_code, 0));
    expect(odd.transcript().contains("`enters`")) << odd.transcript();
    expect(!fs::exists(home.dir() / "subos/odd"));
}};

E2E Environment__AStartIsRecordedWithHowItWasHeld{"Environment.AStartIsRecordedWithHowItWasHeld", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-START-RECORDED"}, cap::xlings_bin, [] {
    auto home = ready("start-recorded");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const std::vector<std::string> nothing = tk::is_windows ? std::vector<std::string>{"cmd", "/c", "exit 0"} : std::vector<std::string>{"true"};
    std::vector<std::string> command{"subos", "exec", "box", "--"};
    command.append_range(nothing);
    auto plain = home.xlings(command, {{"XLINGS_TRACE_ID", "feedfacecafe0101"}});
    expect(fatal(eq(plain.exit_code, 0))) << plain.transcript();
    auto lines = recorded(home, "feedfacecafe0101", "environment");
    expect(fatal(eq(lines.size(), 1u)));
    expect(eq(lines[0].value("instance", ""), "box"));
    expect(eq(lines[0].value("start", ""), "command"));
    expect(eq(lines[0].value("entered_by", ""), "xlings"));
    expect(eq(lines[0].value("boundary", ""), "agreed")) << "an instance without a sandbox is held by nothing, and says so";
    expect(lines[0]["held"].empty());

    // A package's hooks, which succeed: one line for the package, by the same words.
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"}, {{"XLINGS_TRACE_ID", "feedfacecafe0102"}});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    lines = recorded(home, "feedfacecafe0102", "environment");
    const auto hook = std::ranges::find_if(lines, [](const Json& l) { return l.value("start", "") == "hook" && l.value("subject", "") == "fixture-tool"; });
    expect(fatal(hook != lines.end())) << Json(lines).dump();
    expect(std::ranges::contains(std::array{"agreed", "kernel"}, hook->value("boundary", ""))) << hook->dump();
    expect(hook->contains("backend") && hook->contains("otherwise")) << hook->dump();
}};

E2E Environment__ASandboxIsHeldAsItsStatusSays{"Environment.ASandboxIsHeldAsItsStatusSays", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-START-RECORDED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    auto home = ready("held-as-said");
    home.seed_sandbox_backend();
    expect(fatal(eq(home.xlings({"subos", "new", "box", "--sandbox"}).exit_code, 0)));
    const auto status = Json::parse(home.xlings({"subos", "status", "box", "--json"}).out, nullptr, false);
    expect(fatal(status.is_object()));
    const auto said = status["effective"]["boundary"];
    // What is outside is not found and not written: the word is the kernel's, or it is not said.
    const auto outside = home.root() / "outside";
    tk::write_file(outside, "the host's");
    auto ran = home.xlings({"subos", "exec", "box", "--", "sh", "-c", std::format("echo changed > '{}'", outside.string())}, {{"XLINGS_TRACE_ID", "feedfacecafe0103"}});
    const auto lines = recorded(home, "feedfacecafe0103", "environment");
    expect(fatal(eq(lines.size(), 1u))) << ran.transcript();
    expect(eq(lines[0]["boundary"], said["boundary"]));
    expect(eq(lines[0]["held"], said["held"]));
    if (said["boundary"] == "kernel") {
        expect(eq(tk::read_file(outside), "the host's")) << "`kernel` is said, and a program wrote outside";
        expect(std::ranges::contains(said["held"], Json("files")) && std::ranges::contains(said["held"], Json("programs"))) << said.dump();
    }
    const auto shown = home.xlings({"subos", "status", "box"}).transcript();
    expect(shown.contains(said["boundary"].get<std::string>()) && !shown.contains("FsGate") && !shown.contains("bwrap")) << shown;
    const auto whole = home.xlings({"subos", "status", "box", "--verbose"}).transcript();
    expect(whole.contains("PART") && whole.contains("programs")) << whole;
}};

E2E Environment__AContentTableIsWrittenAsItsFormatSays{"Environment.AContentTableIsWrittenAsItsFormatSays", tag{"area:subos"}, tag{"medium"}, clause{"CONTENT-TABLE-FORMAT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = ready("content-table");
    expect(fatal(eq(xlings::test::new_root(home, "box", {}, {}).exit_code, 0)));
    auto installed = home.xlings({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto content = home.dir() / "subos/box/content";
    std::string number = tk::read_file(content / "current");
    std::erase(number, '\n');
    const auto table = Json::parse(tk::read_file(content / (number + ".json")), nullptr, false);
    expect(fatal(table.is_object()));
    const auto sound = luban::subos::service::check_content_table(table);
    expect(sound.has_value()) << sound.error();
    // The fields of opensubos chapter 3, each and no other: a field is added there first.
    using Names = std::set<std::string>;
    expect(eq(table["schema"], 1));
    expect(eq(table["generation"], std::stoi(number)));
    expect(eq(table["scope"], "home:box"));
    expect(keys(table) == Names{"facts", "generation", "links", "presenter", "programs", "schema", "scope", "view", "workspace"}) << Json(keys(table)).dump();
    expect(keys(table["links"]) == Names{"libraries", "payloads", "programs", "runtime", "sysroot_lib", "sysroot_share", "sysroot_usr"}) << table["links"].dump();
    expect(keys(table["view"]) == Names{"homes", "instance", "mounts", "owner", "schema", "scope", "skeleton", "stage", "steps"}) << Json(keys(table["view"])).dump();
    expect(table["programs"].contains("fixture-tool") && !table["links"]["payloads"].empty());
}};

E2E Environment__AGenerationIsNeverWrittenOverByTheOneAfterARollback{"Environment.AGenerationIsNeverWrittenOverByTheOneAfterARollback", tag{"area:subos"}, tag{"medium"}, clause{"CONTENT-TABLE-FORMAT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = ready("content-rises");
    expect(fatal(eq(xlings::test::new_root(home, "box", {}, {}).exit_code, 0)));
    const auto content = home.dir() / "subos/box/content";
    const auto current = [&] { return std::stoi(tk::read_file(content / "current")); };
    const auto change = [&](std::vector<std::string> command) {
        auto r = home.xlings(std::move(command));
        expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    };
    // What the SubOS has, by its own record: the packages, and which of them were configured here.
    const auto has = [&](std::string_view package) {
        const auto record = Json::parse(tk::read_file(home.dir() / "subos/box/packages.json"));
        const auto named = [&](const char* part) {
            const auto keys_ = keys(record.value(part, Json::object()));
            return std::ranges::any_of(keys_, [&](const std::string& key) { return key.contains(package); });
        };
        return named("packages") || named("configured");
    };
    const int empty = current();
    change({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    const int tool = current();
    expect(fatal(gt(tool, empty)));
    const auto kept = tk::read_file(content / std::format("{}.json", tool));

    // Back to before it, and on from there: the number goes on from the highest there is, so what the
    // tool's generation says is still what a return to it restores.
    change({"subos", "__restore", "box", "--content", std::to_string(empty)});
    expect(eq(current(), empty)) << "the content in effect is the one restored";
    // What the rollback took away is in no part of the record, and is installed again when it is asked for.
    expect(!has("fixture-tool"));
    const auto program = home.dir() / "subos/box/root/usr/bin/fixture-tool";
    change({"install", "xim:fixture-tool@1.0.0", "--subos", "box", "-y"});
    expect(fs::exists(fs::symlink_status(program))) << "an install that says it is there already, of what a rollback took away";
    change({"subos", "__restore", "box", "--content", std::to_string(empty)});
    change({"install", "xim:fixture-data@1.0.0", "--subos", "box", "-y"});
    expect(gt(current(), tool)) << "a number was used twice";
    expect(eq(tk::read_file(content / std::format("{}.json", tool)), kept));
    change({"subos", "__restore", "box", "--content", std::to_string(tool)});
    expect(has("fixture-tool") && !has("fixture-data")) << tk::read_file(home.dir() / "subos/box/packages.json");
}};

E2E Environment__TheHomeOfASystemIsPreparedByAVerbThatStartsNothing{"Environment.TheHomeOfASystemIsPreparedByAVerbThatStartsNothing", tag{"area:interface"}, tag{"medium"}, clause{"DOMAIN-PREPARE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    if (fs::exists("/xlings")) skip("this machine has a home at /xlings");
    auto home = ready("domain-prepare");
    const auto prepare = [&](std::string_view at) { return home.xlings({"interface", "domain_prepare", "--args", Json{{"at", at}}.dump()}, {{"XLINGS_TRACE", "caps"}}); };
    const auto record = [](const tk::RunResult& r) {
        for (const auto& line : r.json_lines())
            if (line.value("kind", "") == "data" && line.value("dataKind", "") == "domain") return line["payload"];
        return Json();
    };
    auto made = prepare("/xlings");
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    const auto domain = record(made);
    expect(fatal(domain.is_object())) << made.transcript();
    const fs::path inside = domain.value("home", "");
    expect(eq(domain["at"], "/xlings"));
    expect(fs::equivalent(inside, home.dir() / "domains/xlings/private"));
    expect(fs::equivalent(fs::path(domain.value("downloads", "")), home.dir() / "data/runtimedir"));
    // The roots the client carries, at a path of the domain's own, whatever this machine has.
    expect(eq(domain.value("trust_roots", ""), "/xlings/data/trust/cacert.pem"));
    expect(tk::read_file(inside / "data/trust/cacert.pem").contains("-----BEGIN CERTIFICATE-----"));
    expect(eq(domain["sets"]["XLINGS_HOME"], "/xlings"));
    expect(domain["sets"]["PATH"].get<std::string>().starts_with("/xlings/subos/default/bin:/xlings/bin:"));
    expect(std::ranges::contains(domain["passes"], Json("XLINGS_TRACE_ID")) && !std::ranges::contains(domain["passes"], Json("XLINGS_HOME")));
    expect(fs::is_regular_file(inside / "bin/xlings") && fs::is_regular_file(inside / ".xlings.json") && fs::is_directory(inside / "data/runtimedir") && fs::is_directory(inside / "tmp"));
    expect(!std::ranges::contains(domain["passes"], Json("XLINGS_ACTIVE_SUBOS"))) << "the caller's SubOS is one of another home";
    // Nothing was asked of a sandbox, and no system is recorded.
    expect(!made.err.contains("[trace:caps]")) << made.err;
    expect(!Json::parse(tk::read_file(home.dir() / ".xlings.json")).value("subos", Json::object()).contains("xlings"));

    // Again: what the owner's home says now reaches it, and what is in it stays.
    expect(fatal(eq(home.xlings({"config", "--lang", "zh"}).exit_code, 0)));
    tk::write_file(inside / "subos/kept/marker", "kept");
    expect(fatal(eq(prepare("/xlings").exit_code, 0)));
    expect(eq(Json::parse(tk::read_file(inside / ".xlings.json")).value("language", ""), Json::parse(tk::read_file(home.dir() / ".xlings.json")).value("language", "")));
    expect(eq(tk::read_file(inside / "subos/kept/marker"), "kept"));

    for (const std::string at : {std::string("relative"), std::string("/elsewhere"), fs::canonical(home.dir()).string()}) {
        auto refused = prepare(at);
        expect(ne(refused.exit_code, 0)) << at << "\n" << refused.transcript();
        expect(record(refused).is_null());
    }
}};

E2E Environment__TheRecordOfASystemThatIsGoneIsTakenAwayAndNothingIsStarted{"Environment.TheRecordOfASystemThatIsGoneIsTakenAwayAndNothingIsStarted", tag{"area:subos"}, tag{"medium"}, clause{"DOMAIN-PREPARE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (fs::exists("/xlings")) skip("this machine has a home at /xlings");
    auto home = ready("record-left");
    // A system removed from its own home whose record was left here: a removal cut short, or another program's.
    auto selected = xlings::home::prefix_domain::resolve(home.dir(), "/xlings");
    expect(fatal(selected.has_value()));
    const luban::subos::HomeView view{home.dir()};
    fs::create_directories(view.instance("gone"));
    tk::write_file(view.instance_file("gone"), Json{{"kind", "rootfs"}, {"prefix_domain", Json::parse(xlings::home::prefix_domain::serialize(*selected))}}.dump());
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["subos"]["gone"] = {{"dir", ""}};
    tk::write_file(home.dir() / ".xlings.json", config.dump(2));
    auto stuck = home.xlings({"subos", "exec", "gone", "--", "true"});
    expect(stuck.transcript().contains("xlings subos remove gone")) << stuck.transcript();
    auto removed = home.xlings({"subos", "remove", "gone"}, {{"XLINGS_TRACE", "caps"}});
    expect(fatal(eq(removed.exit_code, 0))) << removed.transcript();
    expect(!removed.err.contains("[trace:caps]")) << removed.err;
    expect(!fs::exists(view.instance("gone")) && !fs::exists(view.instance_file("gone")));
    expect(!Json::parse(tk::read_file(home.dir() / ".xlings.json")).value("subos", Json::object()).contains("gone"));
}};
