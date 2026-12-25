// In a container a command has a small process number, and the image's C library names its first context by that
// number. openkal-musl before 0.31.5 numbered threads from 2, so a command that ran as process 2 or a little above
// could end with an access violation; rarely, as a race decides. These runs hold that commands run there end as
// they do anywhere (design 2026-12-25 V40).
import luban.testkit;
import xlings.test.support.home_contract;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace hc = home_contract;
using namespace std::chrono_literals;

E2E ContainerExit__ACommandRunAsASmallProcessNumberEndsNormally{"ContainerExit.ACommandRunAsASmallProcessNumberEndsNormally", tag{"area:cli"}, tag{"medium"}, clause{"CONTAINER-COMMAND-ENDS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (std::system("unshare -rpf --mount-proc true >/dev/null 2>&1") != 0) skip("no unprivileged process namespace here");
    auto home = hc::seeded("container-exit", {{"probe", R"LUA(
package = { spec = "1", name = "probe", type = "package", archs = {"x86_64", "aarch64"},
            xpm = { linux = { ["1.0.0"] = {} } } }
import("xim.libxpkg.pkginfo")
function install() os.mkdir(pkginfo.install_dir()) return true end
)LUA"}});

    // The shell is the namespace's first process; each `/bin/true` takes the next number, then the command does.
    for (int earlier = 0; earlier < 4; ++earlier) {
        std::string script;
        for (int i = 0; i < earlier; ++i) script += "/bin/true; ";
        script += R"("$0" "$@"; exit $?)";
        for (const char* verb : {"install", "remove"}) {
            tk::RunOptions o;
            o.argv = {"unshare", "-rpf", "--mount-proc", "/bin/sh", "-c", script,
                      tk::xlings_binary().string(), verb, "probe", "-y"};
            o.env = home.env();
            o.cwd = home.root();
            o.timeout = 60s;
            const auto r = tk::run(o);
            expect(eq(r.exit_code, 0)) << "as process " << earlier + 2 << "\n" << r.transcript();
        }
    }
}};
