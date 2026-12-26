// A program started by its shim has the process and the open descriptors the shim was started with, whichever way its
// file was found: by the scope's record, or by xlings' image where there is no record yet (after an install, always
// in a project). The image starts a program with its three streams, so the entry, not the image, becomes it.
// `join <(a) <(b)` said "/dev/fd/63: No such file or directory" in every project, and make's jobserver was gone.
import luban.testkit;
import std;
import mcpplibs.os;
import luban.platform;
import xlings.entry.record;
import xlings.test.support.home_contract;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace hc = home_contract;
namespace rec = xlings::entry::record;
using namespace std::chrono_literals;

namespace {

// Before the cases: started with XTEST_DESCRIPTOR_PROBE=<file>, this binary is the program behind the shim. It writes
// its process number, what descriptor 7 holds, and its arguments as they came.
[[maybe_unused]] const bool kProbe = [] {
    const char* out = std::getenv("XTEST_DESCRIPTOR_PROBE");
    if (!out || !*out) return false;
    std::string held;
    if (std::ifstream in("/dev/fd/7", std::ios::binary); in) std::getline(in, held);
    std::string seen = std::format("{}\n{}\n", luban::platform::get_pid(), held);
    for (const auto& arg : tk::own_arguments() | std::views::drop(1)) seen += arg + "\n";
    tk::write_file(out, seen);
    std::fflush(nullptr);
    std::_Exit(3);
}();

}  // namespace

E2E ShimDescriptors__TheProgramHasTheCallersProcessAndDescriptors{"ShimDescriptors.TheProgramHasTheCallersProcessAndDescriptors", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-DESCRIPTORS"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    const auto program = self.stem().string();
    auto home = hc::seeded("shim-descriptors", {{"probe", std::format(R"LUA(
package = {{ spec = "1", name = "probe", type = "package", archs = {{"x86_64", "aarch64"}},
            programs = {{"{0}"}}, xpm = {{ linux = {{ ["1.0.0"] = {{}} }}, macosx = {{ ["1.0.0"] = {{}} }} }} }}
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install() os.mkdir(pkginfo.install_dir()) return true end
function config() xvm.add("{0}", {{ bindir = "{1}" }}) return true end
)LUA", program, self.parent_path().generic_string())}});
    const auto installed = home.xlings({"install", "probe", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto shim = home.dir() / "subos" / "default" / "bin" / program;
    expect(fatal(static_cast<bool>(fs::exists(shim)))) << installed.transcript();

    const auto project = home.root() / "project";
    fs::create_directories(project);
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    tk::write_file(home.root() / "held.txt", "what the caller holds\n");

    // `exec` keeps the shell's number, so the program's is the one the shell printed. The last argument is no UTF-8.
    struct Start { std::string_view name; fs::path cwd; };
    for (const auto& [name, cwd] : {Start{"the first start after an install", home.root()}, Start{"by the record", home.root()},
                                    Start{"in a project", project}, Start{"in a project again", project}}) {
        const auto out = home.root() / "seen.txt";
        std::error_code ec;
        fs::remove(out, ec);
        tk::RunOptions o;
        o.argv = {"/bin/sh", "-c", R"sh(exec 7<"$1"; echo $$; exec "$0" one 'two words' "$(printf 'a\377b')")sh", shim.string(),
                  (home.root() / "held.txt").string()};
        o.env = home.env();
        o.env["XTEST_DESCRIPTOR_PROBE"] = out.string();
        o.cwd = cwd;
        o.timeout = 60s;
        const auto r = tk::run(o);
        expect(eq(r.exit_code, 3)) << name << "\n" << r.transcript();
        expect(fatal(static_cast<bool>(fs::exists(out)))) << name << ": the program did not run\n" << r.transcript();
        const auto number = r.out.substr(0, r.out.find('\n'));
        expect(eq(tk::read_file(out), number + "\nwhat the caller holds\none\ntwo words\na\377b\n")) << name << "\n" << r.transcript();
    }
    // Nothing of a start is left.
    const auto requests = home.dir() / "data" / "runtimedir" / "exec";
    expect(!fs::exists(requests) || fs::is_empty(requests));
}};

// An image starts itself again by its loader's file, `<file> --argv0=<name> -- <image>`. Those words are the loader's
// under the entry's own name alone: on Windows, where a shim is a file of its own, the image was told the shim's, and
// `mcpp pack` ended with "unknown option: --argv0" (2026.12.26.1). The entry says under XLINGS_ENTRY_DEBUG what it tells.
E2E ShimDescriptors__AnImageIsToldTheHomesEntryAsItsLoader{"ShimDescriptors.AnImageIsToldTheHomesEntryAsItsLoader", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-IMAGE-LOADER"}, cap::xlings_bin, [] {
    if (!tk::xlings_is_package()) skip("the program under test is no ok package: there is no image for the entry to run");
    const std::string arch = mcpplibs::os::ARCH == mcpplibs::os::architecture::aarch64 ? "aarch64" : "x86_64";
    const std::string system = mcpplibs::os::is_windows ? "windows" : mcpplibs::os::is_macos ? "macos" : "linux";
    const auto package = tk::xlings_binary().parent_path().parent_path();
    const auto suffix = std::string(luban::platform::exe_suffix());

    const auto home = tk::Home::isolated("shim-loader");
    const auto entry = home.dir() / "bin" / ("xlings" + suffix);
    const auto scope = home.dir() / "subos" / "default";
    const auto shim = scope / "bin" / ("probe" + suffix);
    const auto image = home.dir() / "data" / "probe.oke";
    for (const auto& dir : {entry.parent_path(), shim.parent_path(), image.parent_path(), rec::record_dir(scope)}) fs::create_directories(dir);
    fs::copy_file(package / "libexec" / "xlings" / (system + "-" + arch) / ("xlings-door" + suffix), entry);
    fs::copy_file(package / "lib" / arch / "xlings.oke", image);
    tk::write_file(home.dir() / ".xlings.json", R"({"mirror": "GLOBAL"})");
    if constexpr (mcpplibs::os::is_windows) fs::create_hard_link(entry, shim);
    else fs::create_symlink(entry, shim);

    rec::Record record;
    record.name = "probe";
    record.file = image.string();
    record.format = "ok";
    record.run = {"@loader"};
    record.basis = {rec::basis_of(home.dir() / ".xlings.json")};
    const auto written = rec::write(rec::record_file(scope, "probe"), record);
    expect(fatal(static_cast<bool>(written))) << written.error();

    tk::RunOptions o;
    o.argv = {shim.string(), "--version"};
    o.env = home.env();
    o.env["XLINGS_ENTRY_DEBUG"] = "1";
    o.cwd = home.root();
    o.timeout = 60s;
    const auto r = tk::run(o);
    const auto said = r.err.find("[entry] loader=");
    expect(fatal(ne(said, std::string::npos))) << r.transcript();
    const fs::path named = r.err.substr(said + 15, r.err.find_first_of("\r\n", said) - said - 15);
    expect(eq(named.stem().string(), std::string("xlings"))) << r.transcript();
    expect(fs::exists(named) && fs::equivalent(named, entry)) << r.transcript();
}};
