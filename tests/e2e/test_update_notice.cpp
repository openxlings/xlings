// `xlings config --update-notice <BOOL>` turns the newer-xlings line off and
// on (#425, design 2026-11-27 §9.2); anything but true or false is a usage
// error that names the fix.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;

E2E UpdateNotice__TheHomeTurnsItOffAndOn{"UpdateNotice.TheHomeTurnsItOffAndOn", tag{"area:xself"}, clause{"UPDATE-NOTICE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("update-notice-config");
    const auto off = home.xlings({"config", "--update-notice", "false"});
    expect(fatal(eq(off.exit_code, 0))) << off.transcript();
    auto json = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    expect(eq(json.value("updateNotice", true), false)) << json.dump(2);

    const auto bad = home.xlings({"config", "--update-notice", "maybe"});
    expect(eq(bad.exit_code, 2)) << bad.transcript();
    expect(ne(bad.transcript().find("xlings config --update-notice false"), std::string::npos)) << bad.transcript();

    const auto on = home.xlings({"config", "--update-notice", "true"});
    expect(fatal(eq(on.exit_code, 0))) << on.transcript();
    json = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    expect(eq(json.value("updateNotice", false), true)) << json.dump(2);
}};

// Inside a SubOS session the home is the owner's, mounted read-only: `self update` is refused and says
// where it runs (design 2026-12-17 §5.7).
E2E SelfUpdate__IsRefusedInsideASession{"SelfUpdate.IsRefusedInsideASession", tag{"area:xself"}, clause{"SELF-UPDATE-PHASES"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("self-update-session");
    const auto r = home.xlings({"self", "update"}, {{"XLINGS_SUBOS_MODE", "sandbox"}});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(ne(r.transcript().find("outside the session"), std::string::npos)) << r.transcript();
}};

// `self migrate --dry-run` names the steps an upgrade would run and the files they would rewrite, and
// changes nothing; `self migrate` runs them (design 2026-12-17 D155).
E2E SelfMigrate__NamesTheStepsAndRunsThem{"SelfMigrate.NamesTheStepsAndRunsThem", tag{"area:xself"}, clause{"SELF-MIGRATE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("self-migrate");
    const auto config = home.dir() / ".xlings.json";
    auto doc = nlohmann::json::parse(tk::read_file(config));
    doc["hintsSeen"] = nlohmann::json::array({"tui.interactive.first-run"});
    tk::write_file(config, doc.dump(2));
    const auto dry = home.xlings({"self", "migrate", "--dry-run"});
    expect(fatal(eq(dry.exit_code, 0))) << dry.transcript();
    expect(ne(dry.transcript().find("notice-state"), std::string::npos)) << dry.transcript();
    expect(nlohmann::json::parse(tk::read_file(config)).contains("hintsSeen")) << "--dry-run changed the home";
    const auto run = home.xlings({"self", "migrate"});
    expect(fatal(eq(run.exit_code, 0))) << run.transcript();
    expect(!nlohmann::json::parse(tk::read_file(config)).contains("hintsSeen")) << run.transcript();
    const auto notices = nlohmann::json::parse(tk::read_file(home.dir() / "state" / "notices.json"));
    expect(eq(notices["hints"].size(), std::size_t{1})) << notices.dump(2);
    bool kept = false;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(home.dir() / "state" / "upgrade-backups", ec), end; !ec && it != end; it.increment(ec))
        kept = kept || std::filesystem::exists(it->path() / "manifest.json");
    expect(kept) << "the step's files were not kept";
}};
