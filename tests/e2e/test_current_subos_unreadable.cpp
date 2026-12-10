// The current subos's own .xlings.json unreadable: commands run against it
// survive, doctor names it, nothing overwrites it, and another subos's file
// is not touched (E2E-109 of 2026.9.12, finding F10, once
// current_subos_unreadable_test.sh; #592). Config's writer of the active
// subos used to blank such a file on the first ordinary write.
import std;
import xlings.test.support;
import xlings.test.support.home_contract;
import xlings.libs.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;
namespace hc = home_contract;

Suite CurrentSubosUnreadable__CommandsSurviveItAndNothingOverwritesIt{"CurrentSubosUnreadable.CommandsSurviveItAndNothingOverwritesIt", tag{"area:subos"}, clause{"CURRENT-SUBOS-UNREADABLE"}, cap::xlings_bin, [] {
    auto home = hc::seeded("current-subos-unreadable",
                           {{"csugood", hc::recipe({ .name = "csugood" })}, {"csusafe", hc::recipe({ .name = "csusafe" })}});
    expect(fatal(eq(hc::in(home, "default", {"subos", "new", "safe"}).exit_code, 0)));
    expect(fatal(eq(hc::in(home, "default", {"install", "csugood@1.0.0", "-y"}).exit_code, 0)));
    expect(fatal(eq(hc::in(home, "safe", {"install", "csusafe@1.0.0", "-y"}).exit_code, 0)));
    const auto safe_ws = home.dir() / "subos" / "safe" / ".xlings.json";
    const auto default_ws = home.dir() / "subos" / "default" / ".xlings.json";
    expect(fatal(static_cast<bool>(fs::exists(safe_ws))));
    expect(fatal(static_cast<bool>(fs::exists(default_ws))));
    tk::write_file(default_ws, "{garbage");
    const auto safe_before = tk::read_file(safe_ws);

    const auto run = [&](std::string_view label, std::vector<std::string> args) {
        const auto r = hc::in(home, "default", std::move(args));
        hc::expect_survives(label, r);
        expect(eq(tk::read_file(safe_ws), safe_before)) << label << ": the safe subos's file changed\n" << r.transcript();
        return r;
    };
    run("list", {"list"});
    run("install csugood", {"install", "csugood@1.0.0", "-y"});
    run("remove csugood", {"remove", "csugood", "-y"});
    const auto doctor = run("self doctor", {"self", "doctor"});
    expect(static_cast<bool>(hc::has_nocase(doctor.transcript(), "unreadable"))) << doctor.transcript();
    expect(static_cast<bool>(hc::has(doctor.transcript(), "default"))) << doctor.transcript();
    run("self doctor --fix --dry-run", {"self", "doctor", "--fix", "--dry-run", "-y"});
    expect(eq(tk::read_file(default_ws), "{garbage")) << "the unreadable file was written over";
}};
