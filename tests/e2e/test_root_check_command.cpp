// `xlings subos __check`, the command of a Luban system's self-check (design 2026-10-16 L §11): it
// answers only inside a system.
import luban.testkit;
import std;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

E2E RootCheck__TheCommandAnswersOnlyInsideASystem{"RootCheck.TheCommandAnswersOnlyInsideASystem", tag{"area:luban"}, clause{"LUBAN-SELF-CHECK"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Luban systems are Linux").str());
    if (fs::exists("/etc/xlings/usr")) skip((std::ostringstream{} << "this host is a Luban system").str());
    auto home = tk::Home::isolated("root-check-cmd");
    const auto outside = home.xlings({"subos", "__check", "--json"});
    expect(eq(outside.exit_code, 2)) << outside.transcript();
    expect(ne(outside.transcript().find("not a Luban system"), std::string::npos)) << outside.transcript();
    const auto inside = home.xlings({"subos", "__check", "--json", "--fast"}, {{"XLINGS_ROOT_INSTANCE", "box"}});
    const auto lines = inside.json_lines();
    expect(fatal(!static_cast<bool>(lines.empty()))) << inside.transcript();
    const auto& json = lines.back();
    expect(fatal(static_cast<bool>(json.contains("items")))) << inside.transcript();
    expect(eq(inside.exit_code, json["ok"].get<bool>() ? 0 : 1));
}};
