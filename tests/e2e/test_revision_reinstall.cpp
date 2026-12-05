// An index revision that stops registering something (#754): a machine that
// has the package reinstalls it, and what the new config() does not register
// leaves with the reinstall. It used to stop with xvm-owned-group-incomplete
// and ask for a remove and an install by hand -- on every machine that had
// the package (mcpp's completion, dropped from revision 1 to revision 0, in
// the index CI of 2026.12.5.2).
#include <gtest/gtest.h>
import xlings.testkit;
#include "xlings/xtest.hpp"

import std;
import xlings.libs.json;
import xlings.core.config;

namespace tk = xlings::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

#include "home_contract_support.hpp"

namespace hc = home_contract;

namespace {

// probe@1.0.0 at a revision, its config() declaring its bash completion or not.
std::string recipe(int revision, bool completion) {
    return std::format(R"LUA(package = {{
    spec = "1", name = "probe", description = "a program whose completion a revision drops",
    type = "package", archs = {{"x86_64", "aarch64"}}, status = "stable", programs = {{"probe"}},
    xpm = {{
        linux = {{ ["1.0.0"] = {{ revision = {0} }} }},
        macosx = {{ ["1.0.0"] = {{ revision = {0} }} }},
        windows = {{ ["1.0.0"] = {{ revision = {0} }} }},
    }},
}}
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")
function install()
    local dir = pkginfo.install_dir()
    os.tryrm(dir)
    os.mkdir(path.join(dir, "bin"))
    os.mkdir(path.join(dir, "share", "completion"))
    io.writefile(path.join(dir, "bin", "probe"), "#!/bin/sh\necho probe\n")
    if os.host() ~= "windows" then os.exec("chmod +x " .. path.join(dir, "bin", "probe")) end
    io.writefile(path.join(dir, "share", "completion", "probe.bash"), "complete -W one probe\n")
    return true
end
function config()
    local opts = {{ bindir = path.join(pkginfo.install_dir(), "bin") }}
    {1}
    xvm.add("probe", opts)
    return true
end
function uninstall()
    xvm.remove("probe")
    return true
end
)LUA", revision, completion ? R"(opts.completion = { bash = "share/completion/probe.bash" })" : "");
}

void publish(const tk::Home& home, const std::string& text) {
    tk::write_file(hc::recipe_file(hc::index_of(home), "probe"), text);
    std::error_code ec;
    fs::remove(hc::index_of(home) / ".xlings-index-cache.json", ec);
}

}  // namespace

XTEST(RevisionReinstall, ARevisionThatDropsAMemberReinstallsAndTakesItAway, .area = "xim",
      .covers = {"REINSTALL-WITHDRAWS-DROPPED"}, .requires_ = {"xlings-bin"}) {
    auto home = hc::seeded("revision-drops-member", {{"probe", recipe(1, true)}});
    const auto completion = home.dir() / "subos" / "default" / "usr" / "share" / "bash-completion"
                            / "completions" / "probe";
    const auto first = home.xlings({"install", "probe", "-y"});
    ASSERT_EQ(first.exit_code, 0) << first.transcript();
    ASSERT_TRUE(fs::exists(completion)) << first.transcript();

    // The index publishes revision 2, whose config() registers no completion:
    // the reinstall the revision asks for succeeds, and says (with -v) what
    // it withdrew.
    publish(home, recipe(2, false));
    const auto dropped = home.xlings({"install", "probe", "-y", "-v"});
    ASSERT_EQ(dropped.exit_code, 0) << dropped.transcript();
    EXPECT_FALSE(hc::has(dropped.transcript(), "owned-group-incomplete")) << dropped.transcript();
    EXPECT_TRUE(hc::has(dropped.transcript(), "no longer registers")) << dropped.transcript();
    std::error_code ec;
    EXPECT_FALSE(fs::exists(fs::symlink_status(completion, ec))) << dropped.transcript();
    EXPECT_TRUE(hc::registered(home, "probe", "1.0.0")) << dropped.transcript();
    const auto runs = home.xlings({"list"});
    EXPECT_TRUE(hc::has(runs.transcript(), "probe")) << runs.transcript();

    // A later revision that registers it again brings it back.
    publish(home, recipe(3, true));
    const auto restored = home.xlings({"install", "probe", "-y"});
    ASSERT_EQ(restored.exit_code, 0) << restored.transcript();
    EXPECT_TRUE(fs::exists(completion)) << restored.transcript();
}
