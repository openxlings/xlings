// The home's format (design §4): which client understands which layout, what
// a switch to an older one is told, and steps that each stay their own
// failure domain.
import luban.testkit;
import std;
import xlings.home.format;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace fmt = xlings::home::format;
namespace fs = std::filesystem;

UTest HomeFormat__VersionsCompareAsNumbersPartByPart{"HomeFormat.VersionsCompareAsNumbersPartByPart", tag{"area:self"}, clause{"HOME-FORMAT-SWITCH-NOTE"}, [] {
    expect(lt(fmt::compare_versions("0.4.40", "2026.10.9.1"), 0));
    expect(lt(fmt::compare_versions("2026.10.9.2", "2026.10.10.1"), 0)) << "10 > 9, not as text";
    expect(eq(fmt::compare_versions("v2026.10.12.3", "2026.10.12.3"), 0));
    expect(eq(fmt::compare_versions("2026.10.12", "2026.10.12.0"), 0));
    expect(gt(fmt::compare_versions("2026.10.12.4", "2026.10.12.3"), 0));
}};

UTest HomeFormat__AnOlderClientIsToldWhatItWillNotSee{"HomeFormat.AnOlderClientIsToldWhatItWillNotSee", tag{"area:self"}, clause{"HOME-FORMAT-SWITCH-NOTE"}, [] {
    expect(!static_cast<bool>(fmt::client_format("0.4.40").gates));
    expect(eq(fmt::client_format("2026.10.9.1").knows, 2));
    expect(!static_cast<bool>(fmt::switch_note(fmt::kLayout, "2026.10.12.3"))) << "the same layout says nothing";
    auto note = fmt::switch_note(2, "0.4.40");
    expect(fatal(static_cast<bool>(note)));
    expect(!static_cast<bool>(note->read_only)) << "a client that does not read the layout still writes";
    expect(ne(note->text.find("Luban environments"), std::string::npos)) << note->text;
    // A client that reads the layout and knows a lower one only reads the home.
    auto gated = fmt::switch_note(fmt::kLayout + 1, "2026.10.12.3");
    expect(fatal(static_cast<bool>(gated)));
    expect(static_cast<bool>(gated->read_only));
    expect(ne(gated->text.find("only reads it"), std::string::npos)) << gated->text;
}};

UTest HomeFormat__AFailingStepStopsNoOther{"HomeFormat.AFailingStepStopsNoOther", tag{"area:self"}, clause{"HOME-FORMAT-STEPS"}, [] {
    auto home = luban::testkit::Home::isolated("home-format-steps");
    int ran = 0;
    const std::array<fmt::Step, 4> steps{{
        {"throws", nullptr, [](const fs::path&) -> std::expected<std::string, std::string> {
             throw std::runtime_error("boom");
         }},
        {"fails", nullptr, [](const fs::path&) -> std::expected<std::string, std::string> {
             return std::unexpected("no");
         }},
        {"not-needed", [](const fs::path&) { return false; },
         [&](const fs::path&) -> std::expected<std::string, std::string> { ++ran; return "ran"; }},
        {"works", [](const fs::path&) { return true; },
         [&](const fs::path&) -> std::expected<std::string, std::string> { ++ran; return "done"; }},
    }};
    const auto report = fmt::run(home.dir(), steps);
    expect(eq(ran, 1));
    expect(fatal(eq(report.failed.size(), 2u)));
    expect(eq(report.failed[0].second, "boom"));
    expect(fatal(eq(report.done.size(), 1u)));
    expect(eq(report.done[0].first, "works"));
    expect(static_cast<bool>(fmt::told(fmt::Problem::Decision)));
    expect(!static_cast<bool>(fmt::told(fmt::Problem::Recipe)));
}};

// An upgrade keeps the state files its steps declare before it changes them, and a step that fails
// puts back what it declared as it was before that step -- not before the upgrade, which would undo
// an earlier step that succeeded (design 2026-12-17 D146).
UTest HomeFormat__AnUpgradeKeepsWhatItRewritesAndAFailedStepPutsItBack{"HomeFormat.AnUpgradeKeepsWhatItRewritesAndAFailedStepPutsItBack", tag{"area:self"}, clause{"UPGRADE-BACKUP"}, clause{"UPGRADE-STEP-ROLLBACK"}, [] {
    auto h = luban::testkit::Home::isolated("home-format-backup");
    const auto home = h.dir();
    const auto file = home / ".xlings.json";
    luban::testkit::write_file(file, "{\"v\":0}");
    const auto declared = [file](const fs::path&) { return std::vector<fs::path>{file}; };
    const auto put = [file](std::string text) {
        return [file, text](const fs::path&) -> std::expected<std::string, std::string> {
            std::ofstream(file, std::ios::trunc) << text;
            return std::string("wrote");
        };
    };
    const std::array<fmt::Step, 2> steps{{
        {"first", [](const fs::path&) { return true; }, put("{\"v\":1}"), declared},
        {"second", [](const fs::path&) { return true; },
         [file](const fs::path&) -> std::expected<std::string, std::string> {
             std::ofstream(file, std::ios::trunc) << "{\"v\":broken";
             return std::unexpected("failed half way");
         },
         declared},
    }};
    const auto report = fmt::run(home, steps, {.from = "1.0", .to = "2.0"});
    expect(eq(report.done.size(), std::size_t{1}));
    expect(eq(report.failed.size(), std::size_t{1}));
    std::ifstream in(file);
    const std::string now((std::istreambuf_iterator<char>(in)), {});
    expect(eq(now, std::string("{\"v\":1}"))) << "the second step is undone, the first kept: " << now;
    expect(fatal(!report.backup.empty()));
    std::ifstream kept(report.backup / ".xlings.json");
    const std::string before((std::istreambuf_iterator<char>(kept)), {});
    expect(eq(before, std::string("{\"v\":0}")));
    expect(fs::exists(report.backup / "manifest.json"));
    expect(eq(fmt::backups(home).size(), std::size_t{1}));
}};

// Each step is asked whether it is needed when its turn comes: an earlier step can make it needed.
UTest HomeFormat__AnEarlierStepCanMakeALaterOneNeeded{"HomeFormat.AnEarlierStepCanMakeALaterOneNeeded", tag{"area:self"}, clause{"HOME-FORMAT-STEPS"}, [] {
    auto h = luban::testkit::Home::isolated("home-format-order");
    const auto marker = h.dir() / "moved";
    const std::array<fmt::Step, 2> steps{{
        {"moves", [](const fs::path&) { return true; },
         [marker](const fs::path&) -> std::expected<std::string, std::string> {
             luban::testkit::write_file(marker, "x");
             return std::string("moved");
         }},
        {"follows", [marker](const fs::path&) { return fs::exists(marker); },
         [](const fs::path&) -> std::expected<std::string, std::string> { return std::string("followed"); }},
    }};
    const auto report = fmt::run(h.dir(), steps);
    expect(fatal(eq(report.done.size(), 2u)));
    expect(eq(report.done[1].first, "follows"));
}};
