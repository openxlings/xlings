// The pre-switch probe of an ok-form xlings candidate (design 2026-12-16 §5.4, ENTRY-FLOOR):
// the home's entry loads the candidate image in a temporary home and answers its version; a
// failure returns the reinstall command, writes nothing into the real home, and leaves no
// temporary home behind; an older entry without the loader protocol is not probed.
import std;
import luban.testkit;
import xlings.core.xself.init;
import xlings.core.xvm.types;
import xlings.core.xvm.runner;
import xlings.core.xim.extract;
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

// What a scope selects next is loaded by the entry the home will have: the launcher of a later release than the home's
// entry, which stands in its payload from here on. An install asked the entry of before, and placed no launcher until
// a root had been written without it.
UTest EntryProbe__TheNextVersionIsLoadedByTheEntryTheHomeWillHave{"EntryProbe.TheNextVersionIsLoadedByTheEntryTheHomeWillHave", tag{"area:xself"}, clause{"ENTRY-FLOOR"}, only{mcpplibs::mtest::platform::linux}, [] {
    const auto door = [](std::string_view release, std::string_view answer) {
        return std::format("#!/bin/sh\n# XLINGS_DOOR_LOADER_V1 XLINGS_DOOR_{}={}\n{}\n", "BUILD", release, answer);
    };
    auto home = tk::Home::isolated("entry-ready");
    write_executable_(home.dir() / "bin" / "xlings", door("1.0.0", "echo 'needs a later openkal' >&2; exit 2"));
    const auto payload = home.dir() / "data/xpkgs/xim-x-xlings/2.0.0";
    const auto system = std::format("libexec/xlings/{}", xlings::xvm::runner::host_format());
    fs::create_directories(payload);
    const std::vector<xlings::xim::TarEntry> entries{
        {.path = "libexec", .mode = 0755, .directory = true}, {.path = "libexec/xlings", .mode = 0755, .directory = true},
        {.path = system, .mode = 0755, .directory = true},
        {.path = system + "/xlings-door", .content = door("2.0.0", "echo 'xlings 2.0.0'"), .mode = 0644}};
    const auto written = xlings::xim::write_tar_gz_entries(payload / "xlings.okb", entries);
    expect(fatal(written.has_value()));
    xlings::xvm::VData version;
    version.path = payload.string();
    version.format = "ok";
    version.file = "xlings.okb";

    const auto ready = xlings::xself::ready_to_activate(home.dir(), version, "2.0.0");
    expect(static_cast<bool>(ready)) << (ready ? "" : ready.error());
    expect(fs::is_regular_file(payload / "bin" / "xlings")) << "its launcher stands in its payload";

    // The entry stays where it is of a later release, and has to load an older version.
    write_executable_(home.dir() / "bin" / "xlings", door("3.0.0", "echo 'refused' >&2; exit 2"));
    const auto older = xlings::xself::ready_to_activate(home.dir(), version, "2.0.0");
    expect(!older && older.error().contains("refused"));
    version.format = "";
    expect(static_cast<bool>(xlings::xself::ready_to_activate(home.dir(), version, "2.0.0")));
}};
