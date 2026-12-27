// A program started by its shim is started under its name, however xlings itself is registered (design 2026-12-27 D242, D243).
// The entry of a release and a native xlings are each one program for every name. Where the home's xlings was registered
// as `bin/xlings`, the entry started that file by its own path, and in a project every program answered as xlings.
import luban.testkit;
import std;
import nlohmann.json;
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
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

// Before the cases: started with XTEST_CLIENT_PROBE=<file>, this binary is a native xlings. It writes the home it was
// given and what it was started as, whole.
[[maybe_unused]] const bool kClient = [] {
    const char* out = std::getenv("XTEST_CLIENT_PROBE");
    if (!out || !*out) return false;
    const char* home = std::getenv("XLINGS_HOME");
    std::string seen = std::string(home ? home : "no home") + "\n";
    for (const auto& arg : tk::own_arguments()) seen += arg + "\n";
    tk::write_file(out, seen);
    std::fflush(nullptr);
    std::_Exit(0);
}();

// xlings' recipe as it was: whatever the payload holds, its `bin/xlings` is the program.
constexpr std::string_view kXlings = R"LUA(
package = { spec = "1", name = "xlings", description = "xlings, registered by its bin directory", type = "package",
  archs = {"x86_64", "aarch64"}, programs = {"xlings"},
  xpm = { linux = { ["@"] = {} }, macosx = { ["@"] = {} } } }
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install() return true end
function config() xvm.add("xlings", { bindir = path.join(pkginfo.install_dir(), "bin") }) return true end
)LUA";

std::string arch_() { return mcpplibs::os::ARCH == mcpplibs::os::architecture::aarch64 ? "aarch64" : "x86_64"; }

fs::path door_() {
    return tk::xlings_binary().parent_path().parent_path() / "libexec" / "xlings"
           / ((mcpplibs::os::is_macos ? "macos-" : "linux-") + arch_()) / "xlings-door";
}

// The home's entry is the release's own file, as the install script leaves it: the package's launcher, which the lane
// installs with, names the image itself.
void take_the_door_(const tk::Home& home) {
    const auto entry = home.dir() / "bin" / "xlings";
    fs::remove(entry);
    fs::copy_file(door_(), entry);
}

tk::RunResult start_(const tk::Home& home, const std::string& program, const fs::path& cwd, std::map<std::string, std::string> extra = {}) {
    tk::RunOptions o;
    o.argv = {(home.dir() / "subos" / "default" / "bin" / program).string(), "--version"};
    o.env = home.env();
    o.env.erase("XLINGS_HOME");   // as a login without the shell profile: the shim's own place says which home it is
    for (auto& [name, value] : extra) o.env[name] = value;
    o.cwd = cwd;
    o.timeout = 60s;
    return tk::run(o);
}

// What the client saw, `out`: this home, under whatever spelling, and the words it was started by.
void expect_client_(const tk::Home& home, const fs::path& out, const std::string& called) {
    const auto seen = tk::read_file(out);
    const auto end = seen.find('\n');
    std::error_code ec;
    expect(fs::equivalent(seen.substr(0, end), home.dir(), ec)) << seen;
    expect(eq(seen.substr(std::min(end, seen.size() - 1) + 1), called + "\n--version\n"));
}

}  // namespace

E2E ShimNames__AReleasesEntryRegisteredAsAProgramKeepsThem{"ShimNames.AReleasesEntryRegisteredAsAProgramKeepsThem", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-NAME-KEPT"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    if (!tk::xlings_is_package()) skip("the program under test is no ok package: it is no release's entry");
    auto recipe = std::string(kXlings);
    const std::string version = "2026.1.1.1";
    for (auto at = recipe.find('@'); at != std::string::npos; at = recipe.find('@', at)) recipe.replace(at, 1, version);
    auto home = hc::seeded("shim-names", {{"steady", hc::recipe({.name = "steady"})}, {"xlings", recipe}});
    // As the install script places a release: its entry and its image, in the store.
    const auto payload = home.dir() / "data" / "xpkgs" / "xim-x-xlings" / version;
    const auto image = fs::path("lib") / arch_() / "xlings.oke";
    const auto package = tk::xlings_binary().parent_path().parent_path();
    for (const auto& [from, to] : {std::pair{door_(), payload / "bin" / "xlings"}, {package / image, payload / image}}) {
        fs::create_directories(to.parent_path());
        fs::copy_file(from, to);
    }
    for (const auto name : {"steady", "xlings"}) {
        const auto installed = home.xlings({"install", name, "-y"});
        expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    }
    const auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    expect(fatal(!config.at("versions").at("xlings").dump().contains("xlings.oke"))) << "registered as a program";
    take_the_door_(home);

    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    for (const auto& cwd : {home.root(), project, project}) {
        const auto r = start_(home, "steady", cwd);
        expect(eq(r.exit_code, 0)) << r.transcript();
        expect(eq(r.out, "steady@1.0.0\n")) << cwd.string() << "\n" << r.transcript();
        const auto itself = start_(home, "xlings", cwd);
        expect(itself.out.starts_with("xlings 20")) << itself.transcript();
    }
}};

E2E ShimNames__ANativeXlingsIsStartedUnderThem{"ShimNames.ANativeXlingsIsStartedUnderThem", tag{"area:xvm"}, tag{"medium"}, clause{"SHIM-NAME-KEPT"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    if (!tk::xlings_is_package()) skip("the program under test is no ok package: it runs its shims itself");
    auto home = hc::seeded("shim-names-native", {{"steady", hc::recipe({.name = "steady"})}});
    const auto installed = home.xlings({"install", "steady", "-y"});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    // The selection of a release before the images: a client, and no image beside it.
    const auto client = home.dir() / "data" / "xpkgs" / "xim-x-xlings" / "2026.1.1.1" / "bin" / "xlings";
    fs::create_directories(client.parent_path());
    fs::copy_file(luban::platform::get_executable_path(), client);
    const auto scope = home.dir() / "subos" / "default";
    rec::Record record;
    record.name = "xlings";
    record.file = client.string();
    record.format = "native";
    record.basis = {rec::basis_of(home.dir() / ".xlings.json")};
    take_the_door_(home);
    const auto written = rec::write(rec::record_file(scope, "xlings"), record);
    expect(fatal(static_cast<bool>(written))) << written.error();

    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n");
    const auto out = home.root() / "seen.txt";
    const auto r = start_(home, "steady", project, {{"XTEST_CLIENT_PROBE", out.string()}});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(fatal(static_cast<bool>(fs::exists(out)))) << r.transcript();
    expect_client_(home, out, (scope / "bin" / "steady").string());
    // Under its own name it is started by its file, as before.
    const auto itself = start_(home, "xlings", project, {{"XTEST_CLIENT_PROBE", out.string()}});
    expect(eq(itself.exit_code, 0)) << itself.transcript();
    expect_client_(home, out, client.string());
}};
