// `xlings update` asks the publisher, says what the indexes did in one line, and a package's update
// takes the answer of a check made a moment ago (design 2026-12-14 D101).
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

std::size_t lines_(const std::string& text) {
    return static_cast<std::size_t>(std::ranges::count(text, '\n'));
}

}  // namespace

E2E UpdateIndex__TheDefaultSaysWhatTheIndexesDidInOneLineAndTheStepsAreForVerbose{"UpdateIndex.TheDefaultSaysWhatTheIndexesDidInOneLineAndTheStepsAreForVerbose", tag{"area:index"}, tag{"medium"}, clause{"UPDATE-QUIET-DEFAULT"}, [] {
    auto home = tk::Home::isolated("update-quiet");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    const auto quiet = home.xlings({"update"});
    expect(fatal(eq(quiet.exit_code, 0))) << quiet.transcript();
    const auto text = quiet.transcript();
    // One conclusion line; none of the steps a person does not act on.
    expect(ne(text.find("index "), std::string::npos)) << text;
    expect(eq(text.find("[index]"), std::string::npos)) << text;
    expect(eq(text.find("fetching index"), std::string::npos)) << text;
    expect(eq(text.find("updated from artifact"), std::string::npos)) << text;
    expect(le(lines_(text), 4u)) << text;

    const auto verbose = home.xlings({"update", "-v"});
    expect(fatal(eq(verbose.exit_code, 0))) << verbose.transcript();
    expect(ne(verbose.transcript().find("catalog rebuild"), std::string::npos)) << verbose.transcript();
}};

E2E UpdateIndex__APackagesUpdateTakesACheckOfAMomentAgoAndAnUninstalledOneNeedsNone{"UpdateIndex.APackagesUpdateTakesACheckOfAMomentAgoAndAnUninstalledOneNeedsNone", tag{"area:index"}, tag{"medium"}, clause{"INDEX-TTL"}, [] {
    auto home = tk::Home::isolated("update-ttl");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));

    // A package that is not installed is said so before the index is asked.
    const auto absent = home.xlings({"update", "xim:fixture-tool", "-y"});
    expect(eq(absent.exit_code, 0)) << absent.transcript();
    expect(ne(absent.transcript().find("is not installed"), std::string::npos)) << absent.transcript();
    expect(eq(absent.transcript().find("index "), std::string::npos)) << absent.transcript();

    // The index is asked once by a bare update, and the time is kept.
    expect(fatal(eq(home.xlings({"update"}).exit_code, 0)));
    expect(fatal(static_cast<bool>(fs::exists(home.dir() / "data/index-checked.json"))));
    expect(fatal(eq(home.xlings({"install", "xim:fixture-tool@1.0.0", "-y"}).exit_code, 0)));

    // Within the TTL a package's update takes that answer.
    const auto within = home.xlings({"update", "xim:fixture-tool", "-y"});
    expect(fatal(eq(within.exit_code, 0))) << within.transcript();
    expect(ne(within.transcript().find("up to date (checked"), std::string::npos)) << within.transcript();

    // With a TTL of 0 the index is asked every time.
    expect(fatal(eq(home.xlings({"config", "--index-ttl", "0"}).exit_code, 0)));
    const auto every = home.xlings({"update", "xim:fixture-tool", "-y"});
    expect(fatal(eq(every.exit_code, 0))) << every.transcript();
    expect(eq(every.transcript().find("(checked"), std::string::npos)) << every.transcript();
}};
