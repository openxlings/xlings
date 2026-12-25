// A program that gives directories may start a shim (#805): it names the descriptors in KAL_PREOPENS and what
// they carry in KAL_GRANT_RIGHTS, both bound to a process number. The entry takes them when it first looks at a
// file and then replaces itself, with its loader or with the program; the number stays, so the next stage
// believed a list whose descriptors were gone.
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
namespace rec = xlings::entry::record;
namespace hc = home_contract;
using namespace std::chrono_literals;

namespace {

// Before the cases: started with XTEST_GIVEN_PROBE=<file>, this binary is the program behind the shim and writes
// what it sees of the two variables.
[[maybe_unused]] const bool kGivenProbe = [] {
    const char* out = std::getenv("XTEST_GIVEN_PROBE");
    if (!out || !*out) return false;
    std::string seen;
    for (const char* name : {"KAL_PREOPENS", "KAL_GRANT_RIGHTS"})
        if (std::getenv(name)) seen += std::string(name) + "\n";
    tk::write_file(out, seen);
    std::fflush(nullptr);
    std::_Exit(0);
}();

// The list names the process that reads it, another process, or there is none. `exec "$0"` keeps the shell's
// number, as a program that gives directories keeps its child's.
struct Given { std::string_view name; std::string_view set; };
constexpr std::array<Given, 3> kGiven{{
    {"this process", R"(export KAL_PREOPENS="$$;3,1,/" KAL_GRANT_RIGHTS="$$;0,0,-1,0,";)"},
    {"another process", R"(export KAL_PREOPENS="1;3,1,/" KAL_GRANT_RIGHTS="1;0,0,-1,0,";)"},
    {"no list", ""},
}};

tk::RunResult start_(const tk::Home& home, const fs::path& shim, std::string_view given,
                     std::map<std::string, std::string> extra = {}) {
    tk::RunOptions o;
    o.argv = {"/bin/sh", "-c", std::format(R"(exec 3</; {} exec "$0" --version)", given), shim.string()};
    o.env = home.env();
    for (auto& [name, value] : extra) o.env[name] = value;
    o.cwd = home.root();
    o.timeout = 60s;
    return tk::run(o);
}

}  // namespace

E2E ShimGivenDirectories__TheProgramIsNotHandedAListTheShimTook{"ShimGivenDirectories.TheProgramIsNotHandedAListTheShimTook", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-GIVEN-DIRECTORIES"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    const fs::path self = luban::platform::get_executable_path();
    const auto program = self.stem().string();
    auto home = hc::seeded("shim-given", {{"probe", std::format(R"LUA(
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

    for (const auto& given : kGiven) {
        const auto out = home.root() / "given.txt";
        std::error_code ec;
        fs::remove(out, ec);
        const auto r = start_(home, shim, given.set, {{"XTEST_GIVEN_PROBE", out.string()}});
        expect(eq(r.exit_code, 0)) << given.name << "\n" << r.transcript();
        expect(fatal(static_cast<bool>(fs::exists(out)))) << given.name << ": the program did not run\n" << r.transcript();
        expect(eq(tk::read_file(out), std::string{})) << given.name << ": the program was handed the list";
    }
}};

// A release's entry is the door, and its shims replace themselves with it as the loader of a program's image.
E2E ShimGivenDirectories__AShimRunsItsImageWhateverListItWasStartedWith{"ShimGivenDirectories.AShimRunsItsImageWhateverListItWasStartedWith", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-GIVEN-DIRECTORIES"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!tk::xlings_is_package()) skip("the program under test is no ok package: there is no image for the door to load");
    const std::string arch = mcpplibs::os::ARCH == mcpplibs::os::architecture::aarch64 ? "aarch64" : "x86_64";
    const auto package = tk::xlings_binary().parent_path().parent_path();

    const auto home = tk::Home::isolated("shim-given-image");
    const auto entry = home.dir() / "bin" / "xlings";
    const auto scope = home.dir() / "subos" / "default";
    const auto image = home.dir() / "data" / "probe.oke";
    for (const auto& dir : {entry.parent_path(), scope / "bin", image.parent_path()}) fs::create_directories(dir);
    fs::copy_file(package / "libexec" / "xlings" / ("linux-" + arch) / "xlings-door", entry);
    // Any image serves: what is judged is that the loader reads it. xlings', asked as `probe`, says so.
    fs::copy_file(package / "lib" / arch / "xlings.oke", image);
    tk::write_file(home.dir() / ".xlings.json", R"({"mirror": "GLOBAL"})");

    // A record as xlings writes one, whose basis the entry compares before it starts the program.
    rec::Record record;
    record.name = "probe";
    record.file = image.string();
    record.format = "ok";
    record.run = {"@loader"};
    record.basis = {rec::basis_of(home.dir() / ".xlings.json")};
    fs::create_directories(rec::record_dir(scope));
    const auto written = rec::write(rec::record_file(scope, "probe"), record);
    expect(fatal(static_cast<bool>(written))) << written.error();
    fs::create_symlink(entry, scope / "bin" / "probe");

    const auto plain = start_(home, scope / "bin" / "probe", "");
    expect(fatal(static_cast<bool>(plain.transcript().contains("probe")))) << plain.transcript();
    for (const auto& given : kGiven) {
        const auto r = start_(home, scope / "bin" / "probe", given.set);
        expect(!r.transcript().contains("beneath no directory")) << given.name << "\n" << r.transcript();
        expect(eq(r.exit_code, plain.exit_code)) << given.name << "\n" << r.transcript();
        expect(eq(r.out + r.err, plain.out + plain.err)) << given.name << "\n" << r.transcript();
    }
}};
