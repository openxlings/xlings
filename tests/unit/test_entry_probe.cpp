// The pre-switch probe of an ok-form xlings candidate (design 2026-12-16 §5.4, ENTRY-FLOOR):
// the home's entry loads the candidate image in a temporary home and answers its version; a
// failure returns the reinstall command, writes nothing into the real home, and leaves no
// temporary home behind; an older entry without the loader protocol is not probed.
import std;
import luban.testkit;
import xlings.core.xself.init;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

void write_executable_(const fs::path& path, std::string_view content) {
    tk::write_file(path, content);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                              | fs::perms::others_read | fs::perms::others_exec);
}

std::set<std::string> entries_(const fs::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(dir, ec))
        out.insert(fs::relative(e.path(), dir, ec).generic_string());
    return out;
}

}  // namespace

UTest EntryProbe__ACandidateIsLoadedThroughTheEntryInATemporaryHome{"EntryProbe.ACandidateIsLoadedThroughTheEntryInATemporaryHome", tag{"area:xself"}, clause{"ENTRY-FLOOR"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-probe-ok");
    const auto entry = home.dir() / "bin" / "xlings";
    const auto marker = home.root() / "probe-home.txt";
    write_executable_(entry, std::format(R"SH(#!/bin/sh
# XLINGS_DOOR_LOADER_V1
printf '%s\n' "$2" > "{}"
echo "xlings 2.0.0"
exit 0
)SH", marker.string()));
    const auto image = home.root() / "candidate.okb";
    tk::write_file(image, "okb");
    const auto before = entries_(home.dir());
    const auto configBefore = tk::read_file(home.dir() / ".xlings.json");

    const auto probed = xlings::xself::probe_ok_image(home.dir(), image, "2.0.0");
    expect(fatal(static_cast<bool>(probed))) << (probed ? "" : probed.error());
    const auto probeHome = tk::read_file(marker);
    expect(!probeHome.empty());
    expect(ne(probeHome.substr(0, probeHome.size() - 1), home.dir().string()));
    expect(!fs::exists(fs::path(probeHome.substr(0, probeHome.size() - 1)))) << "temporary probe home was left behind";
    expect(eq(tk::read_file(home.dir() / ".xlings.json"), configBefore));
    expect(eq(entries_(home.dir()), before)) << "the probe wrote into the real home";
}};

UTest EntryProbe__AFailingCandidateLeavesTheHomeAloneAndNamesTheReinstall{"EntryProbe.AFailingCandidateLeavesTheHomeAloneAndNamesTheReinstall", tag{"area:xself"}, clause{"ENTRY-FLOOR"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-probe-fail");
    const auto entry = home.dir() / "bin" / "xlings";
    write_executable_(entry, "#!/bin/sh\n# XLINGS_DOOR_LOADER_V1\necho 'entry protocol too old' >&2\nexit 1\n");
    const auto image = home.root() / "candidate.okb";
    tk::write_file(image, "okb");
    const auto before = entries_(home.dir());
    const auto probed = xlings::xself::probe_ok_image(home.dir(), image, "2.0.0");
    expect(!static_cast<bool>(probed));
    expect(ne(probed.error().find("entry protocol too old"), std::string::npos)) << probed.error();
    expect(ne(probed.error().find("2.0.0"), std::string::npos)) << probed.error();
    expect(ne(probed.error().find("quick_install"), std::string::npos)) << probed.error();
    expect(eq(entries_(home.dir()), before)) << "the failed probe changed the real home";
}};

UTest EntryProbe__AnOldEntryWithoutTheLoaderProtocolIsNotProbed{"EntryProbe.AnOldEntryWithoutTheLoaderProtocolIsNotProbed", tag{"area:xself"}, clause{"ENTRY-FLOOR"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-probe-old");
    const auto entry = home.dir() / "bin" / "xlings";
    const auto marker = home.root() / "old-entry-ran.txt";
    write_executable_(entry, std::format(R"SH(#!/bin/sh
printf 'ran\n' > "{}"
echo "xlings 2.0.0"
)SH", marker.string()));
    const auto image = home.root() / "candidate.okb";
    tk::write_file(image, "okb");
    const auto probed = xlings::xself::probe_ok_image(home.dir(), image, "2.0.0");
    expect(fatal(static_cast<bool>(probed))) << (probed ? "" : probed.error());
    expect(!fs::exists(marker)) << "an old entry was executed for a probe it cannot answer";
}};

UTest EntryProbe__AMissingCandidateImageIsNamed{"EntryProbe.AMissingCandidateImageIsNamed", tag{"area:xself"}, clause{"ENTRY-FLOOR"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-probe-missing");
    write_executable_(home.dir() / "bin" / "xlings", "#!/bin/sh\n# XLINGS_DOOR_LOADER_V1\nexit 0\n");
    const auto image = home.root() / "missing.okb";
    const auto probed = xlings::xself::probe_ok_image(home.dir(), image, "2.0.0");
    expect(!static_cast<bool>(probed));
    expect(ne(probed.error().find("missing.okb"), std::string::npos)) << probed.error();
}};
