// The home's format (design §4): which client understands which layout, what
// a switch to an older one is told, and steps that each stay their own
// failure domain.
import xlings.test.support;
import std;
import xlings.home.format;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fmt = xlings::home::format;
namespace fs = std::filesystem;

Suite HomeFormat__VersionsCompareAsNumbersPartByPart{"HomeFormat.VersionsCompareAsNumbersPartByPart", tag{"area:self"}, clause{"HOME-FORMAT-SWITCH-NOTE"}, [] {
    expect(lt(fmt::compare_versions("0.4.40", "2026.10.9.1"), 0));
    expect(lt(fmt::compare_versions("2026.10.9.2", "2026.10.10.1"), 0)) << "10 > 9, not as text";
    expect(eq(fmt::compare_versions("v2026.10.12.3", "2026.10.12.3"), 0));
    expect(eq(fmt::compare_versions("2026.10.12", "2026.10.12.0"), 0));
    expect(gt(fmt::compare_versions("2026.10.12.4", "2026.10.12.3"), 0));
}};

Suite HomeFormat__AnOlderClientIsToldWhatItWillNotSee{"HomeFormat.AnOlderClientIsToldWhatItWillNotSee", tag{"area:self"}, clause{"HOME-FORMAT-SWITCH-NOTE"}, [] {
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

Suite HomeFormat__AFailingStepStopsNoOther{"HomeFormat.AFailingStepStopsNoOther", tag{"area:self"}, clause{"HOME-FORMAT-STEPS"}, [] {
    auto home = xlings::test::Home::isolated("home-format-steps");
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
