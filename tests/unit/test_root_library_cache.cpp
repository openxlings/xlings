import xlings.test.support;
import std;
import xlings.subos.library_cache;
import xlings.subos.caps;
import xlings.platform.root_mount;
import xlings.libs.elfread;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace lc = xlings::subos::library_cache;
namespace fs = std::filesystem;

Suite RootLibraryCache__GeneratorSeesTheRootReadOnlyAndWritesOnlyOwnedStaging{"RootLibraryCache.GeneratorSeesTheRootReadOnlyAndWritesOnlyOwnedStaging", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    const std::vector<xlings::platform::root_mount::Binding> bindings{
        {"/private/skeleton", "/owned/home"},
        {"/owned/home/data/xpkgs/xim-x-glibc/2.42", "/owned/home/data/xpkgs/xim-x-glibc/2.42"}};
    const auto argv =
        lc::command("/owned/root", {"/owned/home"}, "/owned/staging", "/measured/bwrap", bindings);
    const auto has = [&](std::initializer_list<std::string> words) {
        return std::ranges::search(argv, words).begin() != argv.end();
    };
    expect(static_cast<bool>(has({"--ro-bind", "/owned/root", "/"})));
    expect(static_cast<bool>(has({"--ro-bind", "/private/skeleton", "/owned/home"})));
    expect(!static_cast<bool>(has({"--ro-bind", "/owned/home", "/owned/home"})));
    expect(static_cast<bool>(has({"--ro-bind", bindings[1].source.string(), bindings[1].destination.string()})));
    expect(static_cast<bool>(has({"--bind", "/owned/staging", "/run/xlings-ldcache"})));
    expect(!static_cast<bool>(has({"--bind", "/owned/root", "/"})));
    expect(static_cast<bool>(has({"--", "/usr/bin/ldconfig", "-X", "-i", "-C", "/run/xlings-ldcache/ld.so.cache"})));
    expect(static_cast<bool>(has({"-f", "/etc/ld.so.conf", "/usr/lib", "/usr/lib64"})));
    expect(static_cast<bool>(has({"--unshare-all"})));
    const auto position = [&](std::initializer_list<std::string> words) {
        return std::ranges::search(argv, words).begin();
    };
    expect(fatal(static_cast<bool>(has({"--tmpfs", "/run"}))));
    expect(fatal(static_cast<bool>(has({"--remount-ro", "/run"}))));
    expect(lt(position({"--ro-bind", "/owned/root", "/"}), position({"--tmpfs", "/run"})));
    expect(lt(position({"--tmpfs", "/run"}), position({"--ro-bind", "/private/skeleton", "/owned/home"})));
    expect(lt(position({"--ro-bind", bindings[1].source.string(), bindings[1].destination.string()}), position({"--bind", "/owned/staging", "/run/xlings-ldcache"})));
    expect(lt(position({"--bind", "/owned/staging", "/run/xlings-ldcache"}), position({"--remount-ro", "/run"})));
}};

Suite RootLibraryCache__RunningRootKeepsItsDirectGeneratorCommand{"RootLibraryCache.RunningRootKeepsItsDirectGeneratorCommand", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    const std::vector<std::string> expected{"/usr/bin/ldconfig", "-X", "-i", "-C",
        (fs::path("/owned/staging") / "ld.so.cache").string(), "-f", "/etc/ld.so.conf",
        "/usr/lib", "/usr/lib64"};
    expect(eq(lc::command("/", {"/owned/home"}, "/owned/staging", "/unused/bwrap"), expected));
}};

Suite RootLibraryCache__ActualGeneratorUsesPrivateRunAndPreservesMachineState{"RootLibraryCache.ActualGeneratorUsesPrivateRunAndPreservesMachineState", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ROOT-LDCACHE"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Linux mount namespaces").str());
    if (const auto why = tk::probe("bwrap")) skip((std::ostringstream{} << *why).str());
    fs::path generator;
    for (const auto* path : {"/usr/sbin/ldconfig.real", "/sbin/ldconfig.real",
                             "/usr/sbin/ldconfig", "/sbin/ldconfig"}) {
        const auto elf = xlings::elfread::read(path);
        if (elf && elf->interpreter.empty()) { generator = fs::canonical(path); break; }
    }
    expect(fatal(!static_cast<bool>(generator.empty()))) << "this Linux namespace lane needs its static glibc ldconfig";
    auto home = tk::Home::isolated("library-cache-namespace");
    const auto root = home.root() / "machine";
    const auto authority = home.root() / "runtime-authority";
    const auto listing = tk::run({.argv = {generator.string(), "-p"}, .env = home.env()});
    expect(fatal(eq(listing.exit_code, 0))) << listing.transcript();
    fs::path libc;
    std::istringstream lines(listing.out);
    std::string line;
    while (std::getline(lines, line)) {
        const auto name = line.find_first_not_of(" \t");
        const auto separator = line.find(" => ");
        if (name != std::string::npos && line.substr(name).starts_with("libc.so.6 ") &&
            separator != std::string::npos) {
            libc = fs::canonical(line.substr(separator + 4));
            break;
        }
    }
    expect(fatal(!static_cast<bool>(libc.empty()))) << listing.transcript();
    fs::create_directories(root / "usr/bin");
    fs::create_directories(root / "usr/lib");
    fs::create_directories(root / "usr/lib64");
    fs::create_directories(root / "proc");
    fs::create_directories(root / "dev");
    fs::create_directory(authority);
    fs::copy_file(generator, root / "usr/bin/ldconfig");
    fs::copy_file(libc, authority / "libc.so.6");
    tk::write_file(root / "etc/ld.so.conf", "/run/xlings-cache-authority\n");
    tk::write_file(root / "run/user-owned", "retain machine runtime data");
    const auto sourceBefore = tk::read_file(authority / "libc.so.6");
    const std::vector<xlings::platform::root_mount::Binding> bindings{
        {authority, "/run/xlings-cache-authority"}};
    const auto generated = lc::refresh(root, {home.dir()}, "probe", bindings);
    expect(fatal(static_cast<bool>(generated))) << generated.error();
    expect(fatal(static_cast<bool>(*generated)));
    const auto cache = tk::read_file(root / "etc/ld.so.cache");
    expect(ne(cache.find("/run/xlings-cache-authority/libc.so.6"), std::string::npos));
    expect(eq(tk::read_file(root / "run/user-owned"), "retain machine runtime data"));
    expect(!static_cast<bool>(fs::exists(root / "run/xlings-ldcache")));
    expect(!static_cast<bool>(fs::exists(root / "run/xlings-cache-authority")));
    expect(eq(tk::read_file(authority / "libc.so.6"), sourceBefore));
    const auto backend = xlings::subos::caps::probe({home.dir()}, {});
    expect(fatal(static_cast<bool>(backend.bwrap && backend.bwrap->usable)));
    const auto scratch = home.root() / "forbidden-output-staging";
    expect(fatal(static_cast<bool>(fs::create_directory(scratch))));
    auto forbidden = lc::command(root, {home.dir()}, scratch, backend.bwrap->bin, bindings);
    const auto cacheFlag = std::ranges::find(forbidden, "-C");
    expect(fatal(ne(cacheFlag, forbidden.end())));
    *(cacheFlag + 1) = "/run/unowned-cache";
    const auto denied = tk::run({.argv = std::move(forbidden), .env = home.env()});
    expect(ne(denied.exit_code, 0)) << denied.transcript();
    expect(!static_cast<bool>(denied.timed_out)) << denied.transcript();
    expect(eq(denied.signal, 0)) << denied.transcript();
    expect(!static_cast<bool>(fs::exists(root / "run/unowned-cache")));
    expect(!static_cast<bool>(fs::exists(scratch / "ld.so.cache")));
    tk::write_file(root / "etc/ld.so.cache", "user replacement");
    const auto changed = lc::refresh(root, {home.dir()}, "probe", bindings);
    expect(fatal(!static_cast<bool>(changed)));
    expect(eq(tk::read_file(root / "etc/ld.so.cache"), "user replacement"));
}};

Suite RootLibraryCache__MissingGeneratorAndUnknownExistingCacheNeverOverwriteUserFiles{"RootLibraryCache.MissingGeneratorAndUnknownExistingCacheNeverOverwriteUserFiles", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    auto home = tk::Home::isolated("library-cache");
    const auto root = home.root() / "root";
    tk::write_file(root / "etc/ld.so.cache", "user-owned bytes");
    auto missing = lc::refresh(root, {home.root()}, "probe");
    expect(fatal(static_cast<bool>(missing.has_value()))) << missing.error();
    expect(!static_cast<bool>(*missing));
    tk::write_file(root / "usr/bin/ldconfig", "generator placeholder");
    auto malformed = lc::refresh(root, {home.root()}, "probe");
    expect(fatal(!static_cast<bool>(malformed.has_value())));
    expect(ne(malformed.error().find("unknown format"), std::string::npos));
    expect(eq(tk::read_file(root / "etc/ld.so.cache"), "user-owned bytes"));
    expect(!static_cast<bool>(std::filesystem::exists(home.root() / "run/subos/probe")));
}};

Suite RootLibraryCache__ARecognisableCacheStillNeedsProofThatXlingsOwnsIt{"RootLibraryCache.ARecognisableCacheStillNeedsProofThatXlingsOwnsIt", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    auto home = tk::Home::isolated("unowned-library-cache");
    const auto root = home.root() / "root";
    const auto bytes = std::string("glibc-ld.so.cache1.1") + std::string(64, '\0');
    tk::write_file(root / "etc/ld.so.cache", bytes);
    tk::write_file(root / "usr/bin/ldconfig", "generator placeholder");
    const auto result = lc::refresh(root, {home.root()}, "probe");
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(ne(result.error().find("ownership record"), std::string::npos));
    expect(eq(tk::read_file(root / "etc/ld.so.cache"), bytes));
    expect(!static_cast<bool>(std::filesystem::exists(root / "etc/xlings/ldcache.json")));
}};

Suite RootLibraryCache__NonRootGeneratorRefusesAnUnprovedHomeBinding{"RootLibraryCache.NonRootGeneratorRefusesAnUnprovedHomeBinding", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    expect(throws<std::runtime_error>([&] { lc::command("/owned/root", {"/owned/home"}, "/owned/staging", "/measured/bwrap"); }));
}};
