// `self doctor --isolation` (C21) and the backend lookup order (#640 F10).
// The root repair itself runs on a CI runner of its own
// (tests/e2e/isolation_doctor_fix_test.sh): it installs files as root.
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

E2E IsolationDoctor__ReportsEveryBackendItFoundAndWhatTheProbeSaid{"IsolationDoctor.ReportsEveryBackendItFoundAndWhatTheProbeSaid", tag{"area:subos"}, tag{"medium"}, clause{"DOC-ISOLATION"}, clause{"F10"}, clause{"CARRIER-LOCAL"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("doctor-iso");
    home.seed_sandbox_backend();
    auto r = home.xlings({"self", "doctor", "--isolation", "--json"});
    auto j = nlohmann::json::parse(r.out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << r.transcript();
    expect(eq(j["gates"].size(), 8u));
    expect(static_cast<bool>(j["sysctl"].contains("kernel.apparmor_restrict_unprivileged_userns")));
    // Where a SubOS can run here: Linux has its own kernel (part 3 §5).
    expect(fatal(static_cast<bool>(j["carriers"].is_array()))) << j.dump();
    expect(fatal(!static_cast<bool>(j["carriers"].empty())));
    expect(eq(j["carriers"][0]["name"], "local"));
    expect(static_cast<bool>(j["carriers"][0]["supported"].get<bool>()));
    // Root-owned first, then the system's, then the payload -- each probed.
    std::vector<std::string> order;
    for (auto& b : j["bwrap"]) order.push_back(b["source"].get<std::string>());
    auto rank = [](const std::string& s) { return s == "root-owned" ? 0 : s == "system" ? 1 : 2; };
    expect(static_cast<bool>(std::ranges::is_sorted(order, {}, rank))) << j["bwrap"].dump();
    if (j["ok"].get<bool>()) {
        // openkal where it holds a program here, no program of the system taking part; else the first bwrap
        // that is usable, not "the payload because it is ours".
        std::string first_usable;
        for (auto& b : j["bwrap"]) if (b["usable"].get<bool>()) { first_usable = b["path"]; break; }
        const bool openkal = j["openkal"]["usable"].get<bool>();
        expect(eq(j["backend"]["name"], openkal ? "openkal" : "bwrap"));
        expect(eq(j["backend"].value("path", std::string()), openkal ? std::string() : first_usable));
        expect(eq(r.exit_code, 0));
    } else {
        expect(ne(r.exit_code, 0));
    }
    // The security module that holds this program is named as what it is: a context is SELinux's, a label AppArmor's.
    const bool selinux = fs::exists("/sys/fs/selinux/enforce");
    expect(eq(j.contains("selinux"), selinux)) << j.dump();
    if (selinux) expect(!j["selinux"]["context"].get<std::string>().empty() && j["selinux"]["enforcing"].is_boolean());
    // The network is joined by the package's pasta, whatever this machine has of its own.
    const auto pasta = j["pasta"].get<std::string>();
    expect(pasta.contains("/xim-x-passt/") || pasta.contains("not installed") || pasta.contains("/dev/net/tun")) << pasta;
    // No setuid anywhere in what it chose or offered.
    expect(eq(r.out.find("chmod 4755"), std::string::npos));
}};

E2E IsolationDoctor__ProbesAreCachedPerBootAndTraced{"IsolationDoctor.ProbesAreCachedPerBootAndTraced", tag{"area:subos"}, tag{"medium"}, clause{"ISO-CAPS-CACHE"}, clause{"OBS-TRACE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("caps-cache");
    home.seed_sandbox_backend();
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto first = home.xlings({"subos", "exec", "box", "--sandbox", "--", "true"}, {{"XLINGS_TRACE", "caps"}});
    auto second = home.xlings({"subos", "exec", "box", "--sandbox", "--", "true"}, {{"XLINGS_TRACE", "caps,spec"}});
    expect(ne(first.err.find("[trace:caps]"), std::string::npos)) << first.transcript();
    expect(ne(first.err.find("probed"), std::string::npos)) << first.transcript();
    expect(ne(second.err.find("cached"), std::string::npos)) << second.transcript();
    expect(eq(second.err.find("probed"), std::string::npos)) << second.transcript();
    expect(ne(second.err.find("[trace:spec]"), std::string::npos));
    expect(static_cast<bool>(fs::exists(home.dir() / "state" / "isolation-caps.json")));
}};

E2E IsolationDoctor__APlatformWithoutTheIsolationSaysSoInOneFormat{"IsolationDoctor.APlatformWithoutTheIsolationSaysSoInOneFormat", tag{"area:subos"}, tag{"medium"}, clause{"PLAT-HINT"}, cap::xlings_bin, cap::native_xlings, [] {
    if (tk::probe("linux")) {   // a reason it is not Linux: macOS or Windows
        auto home = tk::Home::isolated("plat-hint");
        expect(fatal(eq(home.xlings({"self", "init"}, {}, std::chrono::minutes(3)).exit_code, 0)));
        expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
        auto r = home.xlings({"subos", "exec", "box", "--sandbox=private", "--", "true"});
        expect(eq(r.exit_code, 125)) << r.transcript();
        expect(ne(r.transcript().find("not implemented on this platform yet"), std::string::npos))
            << r.transcript();
        return;
    }
    // Linux: the same shared format, for a requirement this host cannot meet.
    auto home = tk::Home::isolated("plat-hint");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    tk::write_file(home.dir() / "data" / "xpkgs" / "xim-x-proot" / "0" / "bin" / "proot", "#!/bin/sh\nexit 0\n");
    fs::permissions(home.dir() / "data" / "xpkgs" / "xim-x-proot" / "0" / "bin" / "proot", fs::perms::owner_all);
    auto r = home.xlings({"subos", "exec", "box", "--sandbox", "proot", "--sandbox=locked", "--", "true"});
    expect(eq(r.exit_code, 125)) << r.transcript();
    expect(ne(r.transcript().find("cannot enter"), std::string::npos)) << r.transcript();
}};
