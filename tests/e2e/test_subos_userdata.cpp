// A SubOS's home is user data: only a confirmed deletion of the instance removes it, and every
// flow that repairs or rebuilds touches only derived state (AGENTS.md, subos::userdata::delete_subos).
import luban.testkit;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

E2E SubosUserData__OnlyAConfirmedDeletionRemovesItAndARepairKeepsIt{"SubosUserData.OnlyAConfirmedDeletionRemovesItAndARepairKeepsIt", tag{"area:subos"}, tag{"medium"}, clause{"SUBOS-USERDATA-DELETE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("subos-userdata");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto box = home.dir() / "subos" / "box";
    const auto note = box / "home" / "notes.txt";
    tk::write_file(note, "mine\n");

    // A repair rebuilds what is derived and leaves what the user wrote.
    auto fixed = home.xlings({"self", "doctor", "--fix", "-y"});
    expect(lt(fixed.exit_code, 2)) << fixed.transcript();
    expect(eq(tk::read_file(note), "mine\n")) << "a repair never removes a SubOS's home";

    // Without a confirmation nothing is deleted, and the flag that confirms is named.
    auto refused = home.xlings({"subos", "remove", "box"}, {{"XLINGS_AGENT_MODE", "1"}});
    expect(eq(refused.exit_code, 2)) << refused.transcript();
    expect(ne(refused.transcript().find("-y"), std::string::npos)) << refused.transcript();
    expect(static_cast<bool>(fs::exists(note)));

    // Confirmed, the instance and its home go, and the deletion is recorded with how it was confirmed.
    auto removed = home.xlings({"subos", "remove", "box", "-y"}, {{"XLINGS_AGENT_MODE", "1"}});
    expect(eq(removed.exit_code, 0)) << removed.transcript();
    expect(!static_cast<bool>(fs::exists(box)));
    const auto log = tk::read_file(home.dir() / "logs" / "destructive.ndjson");
    expect(ne(log.find("subos-remove"), std::string::npos)) << log;
    expect(ne(log.find("\"confirmedBy\""), std::string::npos)) << log;
}};
