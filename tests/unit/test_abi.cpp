// One default runtime per environment (Luban OS part 3 §4): a home's runtime
// indirection points at the pinned or newest runtime it has, switches with
// one rename, and says what changed and why.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.abi;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace rt = xlings::abi;

namespace {
void glibc(const fs::path& home, std::string_view version) {
    const auto lib = home / "data/xpkgs/xim-x-glibc" / version / "lib64";
    tk::write_file(lib / "ld-linux-x86-64.so.2", std::format("loader {}", version));
    tk::write_file(lib / "libc.so.6", std::format("libc {}", version));
    tk::write_file(lib / "libm.so.6", std::format("libm {}", version));
}
void gcc_runtime(const fs::path& home, std::string_view version) {
    const auto lib = home / "data/xpkgs/xim-x-gcc-runtime" / version / "lib64";
    tk::write_file(lib / "libstdc++.so.6", std::format("libstdc++ {}", version));
    tk::write_file(lib / "libgcc_s.so.1", std::format("libgcc_s {}", version));
}
std::string through(const fs::path& home, std::string_view file) {
    return tk::read_file(home / "abi/linux-x86_64-glibc" / file);
}
}  // namespace

UTest Abi__AHomesRuntimeIsItsNewestOrItsPinAndSwitchesWholeWithOneRename{"Abi.AHomesRuntimeIsItsNewestOrItsPinAndSwitchesWholeWithOneRename", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, clause{"RUNTIME-PIN"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the runtime indirection is Linux's").str());
    auto home = tk::Home::isolated("abi-home");
    const auto h = home.dir();
    // Nothing installed: an empty generation, so a root can mount over it.
    auto first = rt::refresh(h, "first");
    expect(fatal(static_cast<bool>(first))) << first.error();
    expect(static_cast<bool>(fs::is_symlink(h / "abi")));

    glibc(h, "2.39");
    glibc(h, "2.44.3");
    gcc_runtime(h, "15.1.0");
    auto moved = rt::refresh(h, "install xz");
    expect(fatal(static_cast<bool>(moved))) << moved.error();
    expect(static_cast<bool>(moved->changed));
    expect(eq(through(h, "libc.so.6"), "libc 2.44.3")) << "the newest installed";
    expect(eq(through(h, "ld-linux-x86-64.so.2"), "loader 2.44.3")) << "loader and libc from one payload";
    expect(eq(through(h, "libstdc++.so.6"), "libstdc++ 15.1.0")) << "the C++ runtime beside it";
    expect(fatal(eq(moved->what.size(), 1u)));
    expect(ne(moved->what.front().find("2.44.3"), std::string::npos)) << moved->what.front();

    // Asked again with nothing new: nothing written.
    auto same = rt::refresh(h, "again");
    expect(fatal(static_cast<bool>(same)));
    expect(!static_cast<bool>(same->changed));

    // A pin, and back to the newest.
    auto doc = nlohmann::json::parse(tk::read_file(h / ".xlings.json"), nullptr, false);
    if (!doc.is_object()) doc = nlohmann::json::object();
    doc["runtime"] = {{"glibc", "2.39"}};
    tk::write_file(h / ".xlings.json", doc.dump());
    expect(fatal(static_cast<bool>(rt::refresh(h, "pin"))));
    expect(eq(through(h, "libc.so.6"), "libc 2.39"));
    doc.erase("runtime");
    tk::write_file(h / ".xlings.json", doc.dump());
    expect(fatal(static_cast<bool>(rt::refresh(h, "unpin"))));
    expect(eq(through(h, "libc.so.6"), "libc 2.44.3"));

    // What it is and how it got there: the state file and the log.
    const auto state = nlohmann::json::parse(tk::read_file(h / "abi.json"));
    expect(eq(state["families"]["linux-x86_64-glibc"]["libc"], "glibc@2.44.3"));
    const auto log = tk::read_file(h / "logs/abi.ndjson");
    expect(ne(log.find("\"reason\":\"pin\""), std::string::npos)) << log;
    expect(ne(log.find("\"reason\":\"unpin\""), std::string::npos)) << log;
    // Old generations are kept for a rollback by pin, three of them.
    std::size_t generations = 0;
    for (auto& e : fs::directory_iterator(h / "abi.gen")) generations += e.is_directory() ? 1 : 0;
    expect(le(generations, 3u));
}};

UTest Abi__AConsumerIsBoundToTheIndirectionNotToAPayload{"Abi.AConsumerIsBoundToTheIndirectionNotToAPayload", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, [] {
    expect(eq(rt::loader_path("/xlings", "linux-x86_64-glibc", "/x/xim-x-glibc/2.44.3/lib64/ld-linux-x86-64.so.2"), fs::path("/xlings/abi/linux-x86_64-glibc/ld-linux-x86-64.so.2")));
    expect(static_cast<bool>(rt::is_runtime("glibc")));
    expect(static_cast<bool>(rt::is_runtime("gcc-runtime")));
    expect(!static_cast<bool>(rt::is_runtime("openssl"))) << "an ordinary library stays bound by its payload";
}};

// The runtime loader's cache (design 2026-12-18, D165-D167). A host driver's user space opens its
// libraries and their dependencies by bare name; the cache beside each glibc payload's loader holds
// what the home declares through `host_libdirs`. Here `ldconfig` is a script that writes the
// directories it is given, one a line, which is the contract this layer has with it; the case after
// these runs the host's own ldconfig for the format.
namespace {
void record(const fs::path& payload, const nlohmann::json& doc) {
    tk::write_file(payload / ".xlings-resolution.json", doc.dump(2));
}
fs::path library_dir(const fs::path& payload) {
    tk::write_file(payload / "lib" / "libfixture.so.1", "fixture");
    return payload / "lib";
}
fs::path script_ldconfig(const fs::path& glibcPayload) {
    const auto at = glibcPayload / "sbin" / "ldconfig";
    tk::write_file(at, "#!/bin/sh\nout=''\n"
                       "dirs=''\nwhile [ $# -gt 0 ]; do case \"$1\" in\n"
                       "  -C) out=\"$2\"; shift 2;;\n  -f) shift 2;;\n  -X) shift;;\n"
                       "  *) dirs=\"$dirs$1\n\"; shift;;\nesac; done\nprintf '%s' \"$dirs\" > \"$out\"\n");
    fs::permissions(at, fs::perms::owner_all | fs::perms::group_read | fs::perms::others_read);
    return at;
}
// A home with a host link package at two versions, a dependency closure two deep, and a package
// that declares nothing.
struct Declared {
    fs::path older, newer, drm, pci;
};
Declared declare(const fs::path& h) {
    const auto store = h / "data/xpkgs";
    Declared d{store / "xim-x-host-link/0.1.0", store / "xim-x-host-link/0.2.0",
               store / "xim-x-libdrm/2.4.124", store / "xim-x-libpciaccess/0.18"};
    record(d.pci, {{"package", "xim:libpciaccess@0.18"}, {"deps", nlohmann::json::array()}});
    record(d.drm, {{"package", "xim:libdrm@2.4.124"},
                   {"deps", {{{"spec", "xim:libpciaccess"}, {"name", "xim:libpciaccess"}, {"version", "0.18"},
                              {"install_dir", d.pci.string()}, {"libdirs", {library_dir(d.pci).string()}},
                              {"source", "plan-any"}}}}});
    record(d.older, {{"package", "xim:host-link@0.1.0"}, {"host_libdirs", {library_dir(d.older).string()}},
                     {"deps", nlohmann::json::array()}});
    record(d.newer, {{"package", "xim:host-link@0.2.0"}, {"host_libdirs", {library_dir(d.newer).string()}},
                     {"deps", {{{"spec", "xim:glibc@>=2.44.3"}, {"name", "xim:glibc"}, {"version", "2.44.3"},
                                {"install_dir", (store / "xim-x-glibc/2.44.3").string()},
                                {"libdirs", {(h / "abi/linux-x86_64-glibc").string()}}, {"source", "scope"}},
                               {{"spec", "xim:libdrm"}, {"name", "xim:libdrm"}, {"version", "2.4.124"},
                                {"install_dir", d.drm.string()}, {"libdirs", {library_dir(d.drm).string()}},
                                {"source", "plan-any"}}}}});
    const auto other = store / "xim-x-zlib/1.3.1";
    record(other, {{"package", "xim:zlib@1.3.1"}, {"deps", nlohmann::json::array()}});
    library_dir(other);
    return d;
}
}  // namespace

UTest Abi__TheLoaderCacheHoldsWhatTheHomeDeclares{"Abi.TheLoaderCacheHoldsWhatTheHomeDeclares", tag{"area:xim"}, clause{"LOADER-CACHE"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the loader cache is glibc's").str());
    auto home = tk::Home::isolated("abi-cache");
    const auto h = home.dir();
    glibc(h, "2.44.3");
    const auto payload = h / "data/xpkgs/xim-x-glibc/2.44.3";
    script_ldconfig(payload);
    const auto d = declare(h);

    // The newest version of the declaring package; its host directories, then its runtime closure
    // breadth first; the runtime itself is not in it, and what it requires of the runtime is kept.
    const auto libs = rt::host_libs(h);
    expect(fatal(eq(libs.declarers.size(), 1u)));
    expect(eq(libs.declarers.front(), "xim:host-link@0.2.0"));
    const std::vector<fs::path> order{d.newer / "lib", d.drm / "lib", d.pci / "lib"};
    expect(eq(libs.dirs, order));
    expect(fatal(eq(libs.requirements.size(), 1u)));
    expect(eq(libs.requirements.front().package, "glibc"));
    expect(eq(libs.requirements.front().range, ">=2.44.3"));

    // Written by the payload's own ldconfig beside its loader, with the record of what it was made
    // from; the generation links etc/ld.so.cache to it, so both spellings of the loader read one file.
    const auto first = rt::host_cache(h, "install xim:host-link");
    expect(static_cast<bool>(first.changed));
    expect(first.findings.empty()) << (first.findings.empty() ? "" : first.findings.front());
    const auto written = tk::read_file(rt::cache_of(payload));
    expect(eq(written, std::format("{}\n{}\n{}\n", order[0].string(), order[1].string(), order[2].string())));
    expect(static_cast<bool>(fs::is_regular_file(fs::path(rt::cache_of(payload)).concat(".xlings"))));
    expect(static_cast<bool>(fs::is_symlink(h / "abi/etc/ld.so.cache")));
    expect(eq(tk::read_file(h / "abi/etc/ld.so.cache"), written)) << "the generation's link reads the payload's cache";

    // Asked again with nothing changed: nothing written.
    const auto again = rt::host_cache(h, "again");
    expect(!static_cast<bool>(again.changed));
}};

UTest Abi__ALoaderCacheFollowsItsDirectoriesAndGoesWithItsDeclarations{"Abi.ALoaderCacheFollowsItsDirectoriesAndGoesWithItsDeclarations", tag{"area:xim"}, clause{"LOADER-CACHE-CURRENT"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the loader cache is glibc's").str());
    auto home = tk::Home::isolated("abi-cache-current");
    const auto h = home.dir();
    glibc(h, "2.44.3");
    const auto payload = h / "data/xpkgs/xim-x-glibc/2.44.3";
    script_ldconfig(payload);
    const auto d = declare(h);
    expect(fatal(static_cast<bool>(rt::host_cache(h, "install").changed)));

    // A driver changed: its links are replaced, the directory with them. Reported, then rewritten.
    fs::last_write_time(d.newer / "lib", fs::last_write_time(d.newer / "lib") + std::chrono::seconds(5));
    const auto check = rt::host_cache(h, {}, /*write=*/false);
    expect(eq(check.stale.size(), 1u)) << "self doctor's question changes nothing";
    expect(static_cast<bool>(rt::host_cache(h, "driver").changed));
    expect(rt::host_cache(h, {}, false).stale.empty());

    // Nothing declares host libraries any more: the cache this layer made goes, and the link with it.
    fs::remove_all(d.newer);
    fs::remove_all(d.older);
    const auto gone = rt::host_cache(h, "remove xim:host-link");
    expect(static_cast<bool>(gone.changed));
    expect(!static_cast<bool>(fs::exists(rt::cache_of(payload))));
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(h / "abi/etc/ld.so.cache"))));

    // A cache this layer did not make is not its to remove.
    tk::write_file(rt::cache_of(payload), "someone else's");
    expect(!static_cast<bool>(rt::host_cache(h, "again").changed));
    expect(eq(tk::read_file(rt::cache_of(payload)), "someone else's"));
}};

// The host's ldconfig, given what this layer gives the payload's: the file is the loader's cache
// format and names the declared directory's library. Skipped where the host has no glibc ldconfig.
UTest Abi__TheLoaderCacheIsTheLoadersFormat{"Abi.TheLoaderCacheIsTheLoadersFormat", tag{"area:xim"}, clause{"LOADER-CACHE"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the loader cache is glibc's").str());
    std::optional<fs::path> ldconfig;
    for (const auto* c : {"/sbin/ldconfig.real", "/usr/sbin/ldconfig.real", "/sbin/ldconfig", "/usr/sbin/ldconfig"})
        if (fs::is_regular_file(c)) { ldconfig = c; break; }
    std::optional<fs::path> library;
    for (const auto* c : {"/lib/x86_64-linux-gnu/libz.so.1", "/usr/lib/x86_64-linux-gnu/libz.so.1",
                          "/lib/aarch64-linux-gnu/libz.so.1", "/usr/lib/aarch64-linux-gnu/libz.so.1",
                          "/usr/lib64/libz.so.1", "/lib64/libz.so.1", "/usr/lib/libz.so.1"})
        if (fs::exists(c)) { library = fs::canonical(c); break; }
    if (!ldconfig || !library) skip((std::ostringstream{} << "no glibc ldconfig or libz on this host").str());
    auto home = tk::Home::isolated("abi-cache-format");
    const auto h = home.dir();
    glibc(h, "2.44.3");
    const auto payload = h / "data/xpkgs/xim-x-glibc/2.44.3";
    fs::create_directories(payload / "sbin");
    fs::create_symlink(*ldconfig, payload / "sbin" / "ldconfig");
    const auto link = h / "data/xpkgs/xim-x-host-link/0.2.0";
    fs::create_directories(link / "lib");
    fs::copy_file(*library, link / "lib" / "libz.so.1");
    record(link, {{"package", "xim:host-link@0.2.0"}, {"host_libdirs", {(link / "lib").string()}},
                  {"deps", nlohmann::json::array()}});
    const auto made = rt::host_cache(h, "install xim:host-link");
    expect(fatal(static_cast<bool>(made.changed))) << (made.findings.empty() ? "" : made.findings.front());
    const auto bytes = tk::read_file(rt::cache_of(payload));
    expect(ne(bytes.find("glibc-ld.so.cache"), std::string::npos)) << "the loader's cache format";
    expect(ne(bytes.find((link / "lib" / "libz.so.1").string()), std::string::npos)) << "the declared library";
}};

// A family a package states (`exports.runtime.abi`): openkal's run-time, whose directory the home links as a
// whole, so that a program that names it through `<home>/abi/<family>` takes the version the home has.
namespace {
// A provider's payload and its resolution record, as an install writes them.
fs::path provider(const fs::path& home, std::string_view ns, std::string_view name, std::string_view version,
                  std::string_view word = "openkal-x86_64") {
    const auto payload = home / "data/xpkgs" / std::format("{}-x-{}", ns, name) / version;
    tk::write_file(payload / "lib/x86_64/libokrt-1.okso", std::format("{} {}", name, version));
    record(payload, {{"package", std::format("{}:{}@{}", ns, name, version)}, {"deps", nlohmann::json::array()},
                     {"runtime", {{"abi", word}, {"libdirs", {"lib/x86_64"}}}}});
    return payload;
}
std::string bound(const fs::path& home) { return tk::read_file(home / "abi/openkal-x86_64/libokrt-1.okso"); }
void pin(const fs::path& home, const nlohmann::json& pins) {
    auto doc = nlohmann::json::parse(tk::read_file(home / ".xlings.json"), nullptr, false);
    if (!doc.is_object()) doc = nlohmann::json::object();
    if (pins.empty()) doc.erase("runtime");
    else doc["runtime"] = pins;
    tk::write_file(home / ".xlings.json", doc.dump());
}
}  // namespace

UTest Abi__AStatedFamilyIsTheDirectoryOfItsNewestOrPinnedProvider{"Abi.AStatedFamilyIsTheDirectoryOfItsNewestOrPinnedProvider", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, clause{"RUNTIME-PIN"}, [] {
    auto home = tk::Home::isolated("abi-stated");
    const auto h = home.dir();
    provider(h, "xim", "libokrt", "1.0.0");
    expect(fatal(static_cast<bool>(rt::refresh(h, "install libokrt"))));
    expect(eq(bound(h), std::string("libokrt 1.0.0")));
    // A newer version: the same name answers with it, with nothing installed again.
    provider(h, "xim", "libokrt", "1.1.0");
    const auto moved = rt::refresh(h, "update");
    expect(fatal(static_cast<bool>(moved))) << (moved ? std::string() : moved.error());
    expect(eq(bound(h), std::string("libokrt 1.1.0")));
    expect(fatal(eq(moved->what.size(), 1u)));
    expect(moved->what.front().contains("openkal-x86_64 xim:libokrt@1.0.0 -> xim:libokrt@1.1.0")) << moved->what.front();
    pin(h, {{"libokrt", "1.0.0"}});
    expect(fatal(static_cast<bool>(rt::refresh(h, "pin"))));
    expect(eq(bound(h), std::string("libokrt 1.0.0")));
    pin(h, nlohmann::json::object());
    expect(fatal(static_cast<bool>(rt::refresh(h, "unpin"))));
    expect(eq(bound(h), std::string("libokrt 1.1.0")));
    expect(static_cast<bool>(rt::provides_family(h, "libokrt")));
    expect(!static_cast<bool>(rt::provides_family(h, "glibc")));
}};

UTest Abi__ASecondProviderOfAFamilyTakesItOnlyWhenPinned{"Abi.ASecondProviderOfAFamilyTakesItOnlyWhenPinned", tag{"area:xim"}, clause{"RUNTIME-PIN"}, [] {
    auto home = tk::Home::isolated("abi-providers");
    const auto h = home.dir();
    provider(h, "xim", "libokrt", "1.0.0");
    expect(fatal(static_cast<bool>(rt::refresh(h, "first"))));
    // Another package states the word: by name it comes first and its version is higher, and the home keeps
    // the provider it has.
    provider(h, "xim", "acme-okrt", "9.0.0");
    expect(fatal(static_cast<bool>(rt::refresh(h, "second"))));
    expect(eq(bound(h), std::string("libokrt 1.0.0")));
    pin(h, {{"acme-okrt", "9.0.0"}});
    expect(fatal(static_cast<bool>(rt::refresh(h, "pin"))));
    expect(eq(bound(h), std::string("acme-okrt 9.0.0")));
    // The one it has gone, the official index's is preferred to another index's.
    pin(h, nlohmann::json::object());
    provider(h, "other", "aaa-okrt", "2.0.0");
    fs::remove_all(h / "data/xpkgs/xim-x-acme-okrt");
    expect(fatal(static_cast<bool>(rt::refresh(h, "remove"))));
    expect(eq(bound(h), std::string("libokrt 1.0.0")));
}};

UTest Abi__AFamilyIsWhatAPackageStatesAndTheLibcFamiliesStayByName{"Abi.AFamilyIsWhatAPackageStatesAndTheLibcFamiliesStayByName", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, [] {
    expect(static_cast<bool>(rt::states_family("libokrt", "openkal-x86_64")));
    expect(!static_cast<bool>(rt::states_family("glibc", "linux-x86_64-glibc")));
    expect(!static_cast<bool>(rt::states_family("sysroot", "linux-x86_64-glibc"))) << "a libc's family is the libc's";
    expect(!static_cast<bool>(rt::states_family("libokrt", "")));
    expect(!static_cast<bool>(rt::states_family("libokrt", "../x")));
    expect(!static_cast<bool>(rt::states_family("libokrt", "openkal-${arch}"))) << "a word the client did not fill in";

    // What a root holds: the families of its payloads, and of what their records bound through the environment.
    auto home = tk::Home::isolated("abi-root");
    const auto h = home.dir();
    const auto okrt = provider(h, "xim", "libokrt", "1.0.0");
    const auto program = h / "data/xpkgs/xim-x-program/1.0.0";
    record(program, {{"package", "xim:program@1.0.0"},
                     {"deps", {{{"name", "xim:libokrt"}, {"version", "1.0.0"}, {"source", "scope"},
                                {"install_dir", okrt.string()}}}}});
    const std::array payloads{program};
    const auto families = rt::stated_by(payloads);
    expect(fatal(eq(families.size(), 1u)));
    const auto links = rt::links(families);
    expect(fatal(eq(links.size(), 1u)));
    expect(eq(links.front().first, fs::path("openkal-x86_64")));
    expect(eq(links.front().second, okrt / "lib/x86_64"));
}};

// A home of an earlier release has its libc families and no record that states one: nothing of it moves.
UTest Abi__AHomeWithoutAStatedFamilyIsNotWrittenAgain{"Abi.AHomeWithoutAStatedFamilyIsNotWrittenAgain", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the libc families are Linux's").str());
    auto home = tk::Home::isolated("abi-earlier");
    const auto h = home.dir();
    glibc(h, "2.44.3");
    gcc_runtime(h, "15.1.0");
    record(h / "data/xpkgs/xim-x-glibc/2.44.3", {{"package", "xim:glibc@2.44.3"}, {"deps", nlohmann::json::array()}});
    expect(fatal(static_cast<bool>(rt::refresh(h, "as before"))));
    const auto state = tk::read_file(h / "abi.json");
    const auto again = rt::refresh(h, "first command of this release");
    expect(fatal(static_cast<bool>(again)));
    expect(!static_cast<bool>(again->changed));
    expect(eq(fs::read_symlink(h / "abi"), fs::path("abi.gen/1")));
    expect(eq(tk::read_file(h / "abi.json"), state));
}};
