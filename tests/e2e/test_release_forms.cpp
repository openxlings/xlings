// Release forms (design 2026-12-16): the universal bundle's `self install` bootstraps the same ok
// home the single-file first run makes (image in the store, the contentless host door as entry and
// payload, the home seed, the active ok registration and its shim record), keeps an existing
// home's packages and subos and migrates its old native registration in place; a damaged bundle
// changes nothing.
import std;
import luban.testkit;
import nlohmann.json;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::string host_arch_() {
    return mcpplibs::os::ARCH == mcpplibs::os::architecture::aarch64 ? "aarch64" : "x86_64";
}

constexpr auto kEntryScript = R"SH(#!/bin/sh
# XLINGS_DOOR_LOADER_V1
case "${1:-}" in
  --version) echo "xlings 2026.12.17.1" ;;
  -h|--help) echo "usage: xlings subos"; exit 0 ;;
  __entry-loader)
    case "${4:-}" in *2026.12.17.2*) echo "xlings 2026.12.17.2" ;; *) echo "xlings 2026.12.17.1" ;; esac
    exit 0 ;;
  *) exit 0 ;;
esac
)SH";

fs::path write_bundle_(const fs::path& root, std::string_view version, bool broken = false) {
    const auto bundle = root / std::format("xlings-{}-openkal-bundle", version);
    tk::write_file(bundle / "mcpp-package.json", "{}");
    tk::write_file(bundle / ".xlings.json", Json{
        {"activeSubos", "default"}, {"subos", {{"default", {{"dir", ""}}}}},
        {"version", std::string(version)}, {"need_update", false}, {"mirror", "GLOBAL"}}.dump(2));
    tk::write_file(bundle / "bin" / "xlings", kEntryScript);
    fs::permissions(bundle / "bin" / "xlings",
                    fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                    | fs::perms::others_read | fs::perms::others_exec);
    tk::write_file(bundle / "config" / "themes" / "mono.json", "{\"name\":\"mono\"}\n");
    tk::write_file(bundle / "config" / "themes" / "high-contrast.json", "{\"name\":\"high-contrast\"}\n");
    tk::write_file(bundle / "config" / "themes" / "indigo.json", "{\"name\":\"indigo\"}\n");
    tk::write_file(bundle / "data" / "xim-pkgindex" / "pkgs" / "x" / "x.lua", "-- seed index\n");
    tk::write_file(bundle / "data" / "xim-index-repos" / "xim-indexrepos.json", "{}\n");
    tk::write_file(bundle / "lib" / "x86_64" / "xlings.oke", "image-v1");
    tk::write_file(bundle / "lib" / "aarch64" / "xlings.oke", "image-v1");
    if (!broken) {
        for (const auto& system : {"linux-x86_64", "linux-aarch64", "macos-aarch64", "windows-x86_64"}) {
            const auto door = bundle / "libexec" / "xlings" / system
                / (std::string_view(system).starts_with("windows") ? "xlings-door.exe" : "xlings-door");
            tk::write_file(door, kEntryScript);
            fs::permissions(door, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                                      | fs::perms::others_read | fs::perms::others_exec);
        }
    }
    return bundle;
}

Json read_json_(const fs::path& path) {
    auto doc = Json::parse(tk::read_file(path), nullptr, false);
    expect(fatal(!doc.is_discarded() && doc.is_object())) << path << ": not JSON";
    return doc;
}

tk::RunResult self_install_(const tk::Home& home, const fs::path& bundle) {
    tk::RunOptions o;
    o.argv = {"self", "install"};
    o.cwd = bundle;
    o.env = {{"XLINGS_NON_INTERACTIVE", "1"}, {"NO_COLOR", "1"}, {"XLINGS_INSTALL_MIRROR", "GLOBAL"}};
    return home.xlings(std::move(o));
}

}  // namespace

E2E ReleaseForms__BundleBootstrapMigratesAnOldNativeHomeAndKeepsItsPackages{"ReleaseForms.BundleBootstrapMigratesAnOldNativeHomeAndKeepsItsPackages", tag{"area:xself"}, tag{"medium"}, clause{"BUNDLE-BOOTSTRAP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("release-bundle");
    const auto root = home.root();
    const auto version = "2026.12.17.1";
    const auto bundle = write_bundle_(root, version);

    // An existing home from an old native client: version record, a user package, an active
    // subos with its own data, a user theme and a user setting.
    const auto oldDir = home.dir() / "data" / "xpkgs" / "xim-x-xlings" / "2026.12.5.3";
    tk::write_file(oldDir / "bin" / "xlings", "#!/bin/sh\necho old\n");
    tk::write_file(home.dir() / "data" / "xpkgs" / "xim-x-userpkg" / "1.0.0" / "marker", "user-payload\n");
    tk::write_file(home.dir() / "config" / "themes" / "mine.json", "{\"name\":\"mine\"}\n");
    tk::write_file(home.dir() / "subos" / "default" / "home" / "keep.txt", "user-data\n");
    Json config = {
        {"activeSubos", "default"},
        {"subos", {{"default", {{"dir", ""}}}}},
        {"version", "v2026.12.5.3"},
        {"mirror", "GLOBAL"},
        {"userSetting", "keep-me"},
        {"versions", {
            {"xlings", {{"type", "program"}, {"filename", "xlings"}, {"versions", {
                {"2026.12.5.3", {
                    {"path", (oldDir / "bin").string()},
                    {"kind", "program"}, {"sourceName", "xlings"}, {"destinationName", "xlings"},
                    {"file", ""}, {"format", ""},
                }},
            }}}},
            {"userpkg", {{"type", "program"}, {"filename", "userpkg"}, {"versions", {
                {"1.0.0", {
                    {"path", (home.dir() / "data" / "xpkgs" / "xim-x-userpkg" / "1.0.0").string()},
                    {"kind", "program"}, {"sourceName", "userpkg"}, {"destinationName", "userpkg"},
                }},
            }}}},
        }},
    };
    tk::write_file(home.dir() / ".xlings.json", config.dump(2));
    tk::write_file(home.dir() / "subos" / "default" / ".xlings.json", Json{
        {"workspace", {
            {"xlings", {{"active", "2026.12.5.3"}, {"installed", Json::array({"2026.12.5.3"})}}},
            {"userpkg", {{"active", "1.0.0"}, {"installed", Json::array({"1.0.0"})}}},
        }}}.dump(2));

    const auto installed = self_install_(home, bundle);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();

    // Home config: user fields kept, version moved, new ok registration written and old native
    // registration kept for rollback; the user package is untouched.
    const auto doc = read_json_(home.dir() / ".xlings.json");
    expect(eq(doc.value("userSetting", std::string{}), std::string("keep-me")));
    expect(eq(doc.value("version", std::string{}), std::string("v") + version));
    const auto& xlingsVersions = doc["versions"]["xlings"]["versions"];
    expect(fatal(xlingsVersions.contains(std::string("xim:") + version))) << doc.dump();
    const auto& now = xlingsVersions.at(std::string("xim:") + version);
    expect(eq(now.value("format", std::string{}), std::string("ok")));
    expect(eq(now.value("file", std::string{}), std::string("lib/${arch}/xlings.oke")));
    expect(now.contains("payload"));
    expect(xlingsVersions.contains("2026.12.5.3"));
    expect(doc["versions"].contains("userpkg"));
    expect(fs::exists(home.dir() / "data" / "xpkgs" / "xim-x-userpkg" / "1.0.0" / "marker"));

    // The active workspace moved to the new ok version in the existing subos; the user's package
    // and files are still there.
    const auto subos = read_json_(home.dir() / "subos" / "default" / ".xlings.json");
    expect(eq(subos["workspace"]["xlings"].value("active", std::string{}),
              std::string("xim:") + version));
    expect(eq(subos["workspace"]["userpkg"].value("active", std::string{}), std::string("1.0.0")));
    expect(eq(tk::read_file(home.dir() / "subos" / "default" / "home" / "keep.txt"), "user-data\n"));
    expect(eq(tk::read_file(home.dir() / "config" / "themes" / "mine.json"), "{\"name\":\"mine\"}\n"));
    for (const auto theme : {"mono.json", "high-contrast.json", "indigo.json"})
        expect(fs::exists(home.dir() / "config" / "themes" / theme));
    expect(eq(tk::read_file(home.dir() / "data" / "xpkgs" / "xim-x-xlings" / version
                            / "lib" / host_arch_() / "xlings.oke"), "image-v1"));

    // The entry is the contentless host door, the payload carries a copy, and the shim record
    // names the ok image.
    const auto entry = home.dir() / "bin" / "xlings";
    expect(fatal(fs::exists(entry)));
    expect(tk::read_file(entry).find("XLINGS_DOOR_LOADER_V1") != std::string::npos);
    expect(fs::exists(home.dir() / "data" / "xpkgs" / "xim-x-xlings" / version / "bin" / "xlings"));
    const auto record = read_json_(home.dir() / "subos" / "default" / "shim-records" / "xlings.json");
    expect(eq(record.value("format", std::string{}), std::string("ok")));
    expect(eq(record.value("fallback", true), false));
    expect(eq(record["run"], Json::array({"@loader"})));
    expect(fs::exists(record.value("file", std::string{})));

    // The bundle is no longer a runtime path: deleting it leaves the home entry answering.
    fs::remove_all(bundle);
    tk::RunOptions probe;
    probe.argv = {entry.string(), "--version"};
    probe.env = home.env();
    probe.cwd = root;
    const auto answer = tk::run(probe);
    expect(fatal(eq(answer.exit_code, 0))) << answer.transcript();
    expect(ne(answer.out.find("xlings "), std::string::npos)) << answer.out;

    // The same home passes self doctor: the registration, runner (the entry's libokrun), shims
    // and payloads agree.
    const auto doctor = home.xlings({"self", "doctor"});
    expect(fatal(eq(doctor.exit_code, 0))) << doctor.transcript();
}};

E2E ReleaseForms__ABrokenBundleChangesNothing{"ReleaseForms.ABrokenBundleChangesNothing", tag{"area:xself"}, tag{"medium"}, clause{"BUNDLE-BOOTSTRAP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("release-broken-bundle");
    const auto version = "2026.12.17.1";
    const auto bundle = write_bundle_(home.root(), version, /*broken=*/true);
    const auto before = tk::read_file(home.dir() / ".xlings.json");
    const auto installed = self_install_(home, bundle);
    expect(ne(installed.exit_code, 0)) << installed.transcript();
    const auto output = installed.transcript();
    expect(ne(output.find("xlings-2026.12.17.1-openkal-bundle"), std::string::npos)) << output;
    expect(ne(output.find("libexec/xlings/linux-" + host_arch_() + "/xlings-door"), std::string::npos))
        << output;
    expect(eq(tk::read_file(home.dir() / ".xlings.json"), before));
    expect(!fs::exists(home.dir() / "data" / "xpkgs" / "xim-x-xlings" / version));
}};

E2E ReleaseForms__BundleAndCarriedFirstRunRegisterTheSameOkHome{"ReleaseForms.BundleAndCarriedFirstRunRegisterTheSameOkHome", tag{"area:xself"}, tag{"medium"}, clause{"BUNDLE-BOOTSTRAP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto version = "2026.12.17.1";
    // A cold home from the bundle.
    auto bundleHome = tk::Home::isolated("release-bundle-fresh");
    const auto bundle = write_bundle_(bundleHome.root(), version);
    const auto installed = self_install_(bundleHome, bundle);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();

    // A cold home from the single-file first run: the door extracts the snapshot and hands the
    // carried image and entry to the image's hidden bootstrap.
    auto carriedHome = tk::Home::isolated("release-carried-fresh");
    tk::write_file(carriedHome.dir() / ".xlings.json", Json{
        {"activeSubos", "default"}, {"subos", {{"default", {{"dir", ""}}}}},
        {"version", std::string(version)}, {"mirror", "GLOBAL"}}.dump(2));
    tk::write_file(carriedHome.dir() / "config" / "themes" / "mono.json", "{\"name\":\"mono\"}\n");
    tk::write_file(carriedHome.dir() / "data" / "xim-pkgindex" / "pkgs" / "x" / "x.lua", "-- seed index\n");
    const auto staging = carriedHome.root() / "staging";
    tk::write_file(staging / "xlings.oke", "image-v1");
    tk::write_file(staging / "entry", kEntryScript);
    fs::permissions(staging / "entry", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                                            | fs::perms::others_read | fs::perms::others_exec);
    tk::RunOptions boot;
    boot.argv = {"__carried-bootstrap", staging.string(), version, carriedHome.dir().string(),
                 "__door-program", (bundle / "bin" / "xlings").string(), "--version"};
    boot.cwd = carriedHome.root();
    boot.env = {{"XLINGS_NON_INTERACTIVE", "1"}, {"NO_COLOR", "1"}, {"XLINGS_INSTALL_MIRROR", "GLOBAL"}};
    const auto ran = carriedHome.xlings(std::move(boot));
    expect(fatal(eq(ran.exit_code, 0))) << ran.transcript();
    expect(!fs::exists(staging));

    // Both homes hold the same structure: the payload image, contentless entry, active ok
    // registration, and the seed files.
    const auto bundleDoc = read_json_(bundleHome.dir() / ".xlings.json");
    const auto carriedDoc = read_json_(carriedHome.dir() / ".xlings.json");
    for (const auto* doc : {&bundleDoc, &carriedDoc}) {
        expect(eq(doc->value("version", std::string{}), std::string("v") + version));
        const auto& v = (*doc)["versions"]["xlings"]["versions"].at(std::string("xim:") + version);
        expect(eq(v.value("format", std::string{}), std::string("ok")));
        expect(eq(v.value("file", std::string{}), std::string("lib/${arch}/xlings.oke")));
        expect(eq(v.value("kind", std::string{}), std::string("program")));
    }
    for (const auto* home : {&bundleHome, &carriedHome}) {
        expect(tk::read_file(home->dir() / "bin" / "xlings").find("XLINGS_DOOR_LOADER_V1") != std::string::npos);
        expect(fs::exists(home->dir() / "data" / "xpkgs" / "xim-x-xlings" / version / "bin" / "xlings"));
        expect(eq(tk::read_file(home->dir() / "data" / "xpkgs" / "xim-x-xlings" / version
                                / "lib" / host_arch_() / "xlings.oke"), "image-v1"));
        expect(fs::exists(home->dir() / "config" / "themes" / "mono.json"));
        expect(fs::exists(home->dir() / "data" / "xim-pkgindex" / "pkgs"));
        const auto rec = read_json_(home->dir() / "subos" / "default" / "shim-records" / "xlings.json");
        expect(eq(rec.value("format", std::string{}), std::string("ok")));
        expect(eq(rec["run"], Json::array({"@loader"})));
    }
    // The fresh bundle seeded the index snapshot; both agree on the active workspace.
    expect(fs::is_directory(bundleHome.dir() / "data" / "xim-pkgindex" / "pkgs"));
    for (const auto* home : {&bundleHome, &carriedHome}) {
        const auto subos = read_json_(home->dir() / "subos" / "default" / ".xlings.json");
        expect(eq(subos["workspace"]["xlings"].value("active", std::string{}),
                  std::string("xim:") + version));
    }
}};

E2E ReleaseForms__SwitchingBetweenOkAndNativeVersionsKeepsTheDoorAndUpdatesTheRecord{"ReleaseForms.SwitchingBetweenOkAndNativeVersionsKeepsTheDoorAndUpdatesTheRecord", tag{"area:xself"}, tag{"medium"}, clause{"ROLLBACK-FORMATS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto v1 = "2026.12.17.1";
    const auto v2 = "2026.12.17.2";
    const auto v3 = "2026.12.17.3";
    auto home = tk::Home::isolated("release-rollback");
    const auto bundle = write_bundle_(home.root(), v1);
    expect(fatal(eq(self_install_(home, bundle).exit_code, 0)));
    const auto entryBytes = tk::read_file(home.dir() / "bin" / "xlings");

    // A second ok version and a native (platform archive) version registered in the home.
    const auto payload2 = home.dir() / "data" / "xpkgs" / "xim-x-xlings" / v2;
    tk::write_file(payload2 / "lib" / host_arch_() / "xlings.oke", "image-v2");
    tk::write_file(payload2 / "bin" / "xlings", "#!/bin/sh\necho v2\n");
    const auto payload3 = home.dir() / "data" / "xpkgs" / "xim-x-xlings" / v3;
    tk::write_file(payload3 / "bin" / "xlings", "#!/bin/sh\necho native\n");
    fs::permissions(payload3 / "bin" / "xlings",
                    fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                    | fs::perms::others_read | fs::perms::others_exec);
    auto doc = read_json_(home.dir() / ".xlings.json");
    auto& versions = doc["versions"]["xlings"]["versions"];
    auto second = versions.at(std::string("xim:") + v1);
    second["path"] = payload2.string();
    second["payload"] = {{"package", "xim:xlings"}, {"store", "home"}, {"version", v2}};
    second["bindingGroup"]["rootVersion"] = std::string("xim:") + v2;
    second["bindingGroup"]["version"] = v2;
    second["bindingGroup"]["providerVersion"] = v2;
    second["bindingMembers"]["xlings"] = std::string("xim:") + v2;
    versions[std::string("xim:") + v2] = second;
    auto third = versions.at(std::string("xim:") + v1);
    third["path"] = (payload3 / "bin").string();
    third["dir"] = "bin";
    third["payload"] = {{"package", "xim:xlings"}, {"store", "home"}, {"version", v3}};
    third["format"] = "";
    third["file"] = "";
    third["bindingGroup"]["rootVersion"] = std::string("xim:") + v3;
    third["bindingGroup"]["version"] = v3;
    third["bindingGroup"]["providerVersion"] = v3;
    third["bindingMembers"]["xlings"] = std::string("xim:") + v3;
    versions[std::string("xim:") + v3] = third;
    tk::write_file(home.dir() / ".xlings.json", doc.dump(2));
    auto subos = read_json_(home.dir() / "subos" / "default" / ".xlings.json");
    subos["workspace"]["xlings"]["installed"] = Json::array({std::string("xim:") + v1, std::string("xim:") + v2, std::string("xim:") + v3});
    tk::write_file(home.dir() / "subos" / "default" / ".xlings.json", subos.dump(2));

    const auto record = [&] {
        return read_json_(home.dir() / "subos" / "default" / "shim-records" / "xlings.json");
    };
    const auto active = [&] {
        return read_json_(home.dir() / "subos" / "default" / ".xlings.json")["workspace"]["xlings"].value("active", std::string{});
    };

    // ok v1 -> ok v2: the entry stays the door; the record names v2's image.
    const auto to2 = home.xlings({"use", "xlings", v2});
    expect(fatal(eq(to2.exit_code, 0))) << to2.transcript();
    expect(eq(tk::read_file(home.dir() / "bin" / "xlings"), entryBytes));
    expect(eq(active(), std::string("xim:") + v2));
    expect(eq(record().value("format", std::string{}), std::string("ok")));
    expect(ne(record().value("file", std::string{}).find(v2), std::string::npos)) << record().dump();

    // Roll back to native v3: the record becomes native pointing at the payload's binary; the
    // entry is still the door.
    const auto to3 = home.xlings({"use", "xlings", v3});
    expect(fatal(eq(to3.exit_code, 0))) << to3.transcript();
    expect(eq(tk::read_file(home.dir() / "bin" / "xlings"), entryBytes));
    expect(eq(active(), std::string("xim:") + v3));
    expect(eq(record().value("format", std::string{}), std::string("native")));
    expect(record().value("file", std::string{}).ends_with("bin/xlings")) << record().dump();

    // And back to ok v1: the entry never moved; the record names v1's image again.
    const auto back = home.xlings({"use", "xlings", v1});
    expect(fatal(eq(back.exit_code, 0))) << back.transcript();
    expect(eq(tk::read_file(home.dir() / "bin" / "xlings"), entryBytes));
    expect(eq(active(), std::string("xim:") + v1));
    expect(eq(record().value("format", std::string{}), std::string("ok")));
    expect(ne(record().value("file", std::string{}).find(v1), std::string::npos)) << record().dump();
}};

E2E ReleaseForms__BundleInstallFromThePackageRootWithoutXlingsHome{"ReleaseForms.BundleInstallFromThePackageRootWithoutXlingsHome", tag{"area:xself"}, tag{"medium"}, clause{"BUNDLE-BOOTSTRAP"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("release-bundle-default-home");
    const auto version = "2026.12.17.1";
    const auto bundle = write_bundle_(home.root(), version);
    // The install script runs the release package's own `bin/xlings self install` from the
    // unpacked bundle with no XLINGS_HOME: the package root is the process's apparent home and
    // project, while the install target is $HOME/.xlings. The cold install must stay on the
    // bundle's snapshot (no sub-index fetch), write the target home, and remove the target's
    // temporary sub-index marker.
    const auto binary = tk::xlings_binary();
    expect(fatal(fs::is_regular_file(binary))) << binary;
    // The ok-package lane runs the tests under the package launcher: copying that script (or its
    // dummy image) does not make a runnable bundle; the dev-binary lane exercises this path.
    const auto manifest = binary.parent_path().parent_path() / "mcpp-package.json";
    if (fs::is_regular_file(manifest)
        && tk::read_file(manifest).find("\"launch\"") != std::string::npos)
        return;
    fs::copy_file(binary, bundle / "bin" / "xlings",
                  fs::copy_options::overwrite_existing);
    fs::copy_file(binary, bundle / "libexec" / "xlings" / ("linux-" + host_arch_()) / "xlings-door",
                  fs::copy_options::overwrite_existing);
    const auto source_marker = bundle / "data" / "xim-index-repos" / "xim-indexrepos.json";
    auto env = home.env();
    env.erase("XLINGS_HOME");
    env["XLINGS_NON_INTERACTIVE"] = "1";
    env["NO_COLOR"] = "1";
    env["XLINGS_INSTALL_MIRROR"] = "GLOBAL";
    tk::RunOptions o;
    o.argv = {(bundle / "bin" / "xlings").string(), "self", "install"};
    o.cwd = bundle;
    o.env = std::move(env);
    const auto installed = tk::run(o);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(installed.out.find("initializing package sub-indexes"), std::string::npos))
        << installed.out;
    expect(fs::exists(home.dir() / "bin" / "xlings"));
    expect(fs::exists(home.dir() / "data" / "xpkgs" / "xim-x-xlings" / version / "lib"
                      / host_arch_() / "xlings.oke"));
    expect(!fs::exists(home.dir() / "data" / "xim-index-repos" / "xim-indexrepos.json"))
        << "the target's temporary marker was left behind";
    expect(fs::exists(source_marker)) << "the source bundle's marker was removed";
    const auto record = read_json_(home.dir() / "subos" / "default" / "shim-records" / "xlings.json");
    expect(eq(record.value("format", std::string{}), std::string("ok")));
}};
