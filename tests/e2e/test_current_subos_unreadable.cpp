// The current subos's own .xlings.json unreadable: commands run against it
// survive, doctor names it, nothing overwrites it, and another subos's file
// is not touched (E2E-109 of 2026.9.12, finding F10, once
// current_subos_unreadable_test.sh; #592). Config's writer of the active
// subos used to blank such a file on the first ordinary write.
import std;
import luban.testkit;
import xlings.test.support.home_contract;
import nlohmann.json;
import xlings.core.config;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;
namespace hc = home_contract;

E2E CurrentSubosUnreadable__CommandsSurviveItAndNothingOverwritesIt{"CurrentSubosUnreadable.CommandsSurviveItAndNothingOverwritesIt", tag{"area:subos"}, clause{"CURRENT-SUBOS-UNREADABLE"}, cap::xlings_bin, [] {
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

// The same of the files the state is kept in since 2026.12.29.2, where they are JSON and say something else: each
// command goes on and names the file when it ends, and the repair loses nothing.
E2E CurrentSubosUnreadable__StateOfAnotherShape{"CurrentSubosUnreadable.StateOfAnotherShapeIsNamedAndRepaired", tag{"area:subos"}, cap::xlings_bin, [] {
    auto home = hc::seeded("state-of-another-shape", {{"csugood", hc::recipe({ .name = "csugood" })}});
    expect(fatal(eq(hc::in(home, "default", {"install", "csugood@1.0.0", "-y"}).exit_code, 0)));
    const auto subos = home.dir() / "subos" / "default";
    const auto in_use = [&](std::string_view label) {
        const auto r = hc::in(home, "default", {"use", "csugood"});
        expect(eq(r.exit_code, 0) && r.transcript().contains("1.0.0") && !r.transcript().contains("cannot be read")) << label << "\n" << r.transcript();
    };

    auto selection = Json::parse(tk::read_file(subos / "packages.json"));
    selection["format"] = 2;
    tk::write_file(subos / "packages.json", selection.dump());
    const auto earlier = tk::read_file(subos / ".xlings.json");
    auto r = hc::in(home, "default", {"list"});
    hc::expect_survives("list", r);
    expect(r.transcript().contains("packages.json: of a format this xlings does not know (2)")) << r.transcript();
    hc::expect_survives("self doctor --fix", hc::in(home, "default", {"self", "doctor", "--fix", "-y"}));
    expect(eq(tk::read_file(subos / ".xlings.json"), earlier)) << "the file that was sound was replaced";
    std::vector<std::string> kept;
    for (const auto& entry : fs::directory_iterator(subos)) kept.push_back(entry.path().filename().string());
    expect(std::ranges::any_of(kept, [](const std::string& name) { return name.starts_with("packages.json.corrupt-"); })) << kept;
    in_use("the selection is not the one it was");

    fs::path record;
    for (const auto& entry : fs::directory_iterator(home.dir() / "data" / "releases"))
        if (entry.path().filename().string().contains("csugood@")) record = entry.path();
    expect(fatal(!record.empty())) << "csugood has no record";
    auto release = Json::parse(tk::read_file(record));
    release["commands"] = Json::array({1});
    tk::write_file(record, release.dump());
    fs::remove(home.dir() / "data" / "releases.index");
    r = hc::in(home, "default", {"use", "csugood"});
    hc::expect_survives("use", r);
    expect(r.transcript().contains("csugood@1.0.0 cannot be read") && r.transcript().contains("--reconfig")) << r.transcript();
    hc::expect_survives("install --reconfig", hc::in(home, "default", {"install", "csugood@1.0.0", "--reconfig", "-y"}));
    in_use("the record is not made again");
}};
