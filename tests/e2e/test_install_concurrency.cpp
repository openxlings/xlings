// Several installs in one home (#801): the state lock is held for what writes the home, not for what a
// source answers. The source here is a loopback server that answers when the case says so.
import luban.testkit;
import luban.platform;
import xlings.test.support.home_contract;
import xlings.test.support.presenter;
import luban.sha.sha256;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace hc = home_contract;
using namespace std::chrono_literals;

namespace {

// One answer for every path: the archive (or 404), to the requests received while open; the others wait.
class Source {
public:
    explicit Source(std::string body, int status = 200) : body_(std::move(body)), status_(status) {
        auto listener = luban::platform::LoopbackListener::open();
        expect(fatal(static_cast<bool>(listener))) << listener.error();
        listener_ = std::move(*listener);
        port_ = listener_.port();
        thread_ = std::jthread([this](std::stop_token stop) { serve_(stop); });
    }
    std::string url(std::string_view name) const { return std::format("http://127.0.0.1:{}/{}", port_, name); }
    void open() { open_ = true; }
    int requests() const { return requests_; }
    bool asked(std::chrono::seconds within) const {
        const auto until = std::chrono::steady_clock::now() + within;
        while (requests_ == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(20ms);
        return requests_ > 0;
    }

private:
    struct Client {
        luban::platform::TcpStream stream;
        std::string request;
        bool counted { false };
    };

    void serve_(std::stop_token stop) {
        std::vector<Client> clients;
        while (!stop.stop_requested()) {
            if (auto accepted = listener_.accept(10ms); accepted && *accepted)
                clients.push_back({.stream = std::move(**accepted)});
            for (auto it = clients.begin(); it != clients.end();)
                it = done_(*it) ? clients.erase(it) : std::next(it);
        }
    }

    bool done_(Client& c) {
        std::array<char, 2048> buffer{};
        if (c.request.find("\r\n\r\n") == std::string::npos) {
            const auto got = c.stream.poll_receive(buffer, 1ms);
            if (!got || (*got && **got == 0)) return true;
            if (*got) c.request.append(buffer.data(), **got);
            return false;
        }
        if (!std::exchange(c.counted, true) && c.request.starts_with("GET ")) ++requests_;
        if (!open_) return false;
        const auto body = status_ == 200 ? std::string_view(body_) : std::string_view("no");
        const auto head = std::format("HTTP/1.1 {} {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                                      status_, status_ == 200 ? "OK" : "Not Found", body.size());
        (void)c.stream.send_all(head, 5s);
        if (!c.request.starts_with("HEAD ")) (void)c.stream.send_all(body, 5s);
        return true;
    }

    std::string body_;
    int status_;
    luban::platform::LoopbackListener listener_;
    std::uint16_t port_ { 0 };
    std::atomic<bool> open_ { false };
    std::atomic<int> requests_ { 0 };
    std::jthread thread_;
};

const std::string& archive_() {
    static const std::string bytes(8192, 'x');
    return bytes;
}

// A package whose payload is the file it downloads from `url`.
std::string recipe_(std::string_view name, std::string_view url) {
    return std::format(R"LUA(
package = {{
    spec = "1", name = "{0}", type = "package", archs = {{"x86_64", "aarch64"}},
    xpm = {{
        linux   = {{ ["1.0.0"] = {{ url = "{1}", sha256 = "{2}" }} }},
        macosx  = {{ ["1.0.0"] = {{ url = "{1}", sha256 = "{2}" }} }},
        windows = {{ ["1.0.0"] = {{ url = "{1}", sha256 = "{2}" }} }},
    }},
}}
import("xim.libxpkg.pkginfo")
function install()
    os.mkdir(pkginfo.install_dir())
    os.cp(pkginfo.install_file(), path.join(pkginfo.install_dir(), "payload.bin"))
    return true
end
function config() return true end
)LUA", name, url, luban::sha256::hex(archive_()));
}

// The source is asked for as long as the case holds it: no other source is tried meanwhile.
std::map<std::string, std::string> patient_() {
    return {{"XLINGS_DOWNLOAD_IDLE_TIMEOUT", "120"}, {"XLINGS_DOWNLOAD_LOW_SPEED", "off"}};
}

bool installed_(const tk::Home& home, std::string_view name) {
    return fs::exists(home.dir() / "data" / "xpkgs" / std::format("xim-x-{}", name) / "1.0.0" / "payload.bin");
}

// An install beside the case, ended before the case's home and source are.
struct Running {
    tk::RunResult result;
    std::atomic<bool> ended { false };
    std::jthread thread;
    Running(const tk::Home& home, std::vector<std::string> args)
        : thread([this, &home, args = std::move(args)] {
              result = home.xlings(args, patient_(), 90s);
              ended = true;
          }) {}
    const tk::RunResult& join() {
        if (thread.joinable()) thread.join();
        return result;
    }
};

}  // namespace

E2E InstallConcurrency__AnInstallEndsWhileAnotherWaitsForItsSource{"InstallConcurrency.AnInstallEndsWhileAnotherWaitsForItsSource", tag{"area:xim"}, clause{"INSTALL-FETCH-UNLOCKED"}, cap::xlings_bin, [] {
    Source slow(archive_()), quick(archive_());
    quick.open();
    auto home = hc::seeded("install-unrelated", {{"slow", recipe_("slow", slow.url("slow-1.0.0.bin"))},
                                                 {"quick", recipe_("quick", quick.url("quick-1.0.0.bin"))}});
    Running first(home, {"install", "slow", "-y"});
    expect(fatal(slow.asked(30s))) << "the first install never asked its source";

    const auto second = home.xlings({"install", "quick", "-y"}, {{"XLINGS_LOCK_TIMEOUT", "20"}}, 60s);
    expect(eq(second.exit_code, 0)) << second.transcript();
    expect(installed_(home, "quick")) << second.transcript();
    expect(!first.ended.load()) << "the first install ended before its source answered";

    slow.open();
    const auto& one = first.join();
    expect(eq(one.exit_code, 0)) << one.transcript();
    expect(installed_(home, "slow")) << one.transcript();
}};

// A change of a system is several steps, and what each of them fetches is fetched before the home is taken for all.
E2E InstallConcurrency__AnInstallEndsWhileAGenerationIsFetched{"InstallConcurrency.AnInstallEndsWhileAGenerationIsFetched", tag{"area:xim"}, clause{"INSTALL-FETCH-UNLOCKED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Source slow(archive_()), other(archive_()), quick(archive_());
    quick.open();
    other.open();
    auto home = hc::seeded("install-prepared", {{"slow", recipe_("slow", slow.url("slow-1.0.0.bin"))}, {"other", recipe_("other", other.url("other-1.0.0.bin"))},
                                                {"quick", recipe_("quick", quick.url("quick-1.0.0.bin"))}});
    const auto made = xlings::test::new_root(home, "box");
    expect(fatal(eq(made.exit_code, 0))) << made.transcript();
    Running first(home, {"interface", "prepare_generation", "--args", R"({"subos":"box","change":{"install":["xim:other@1.0.0","xim:slow@1.0.0"]}})"});
    expect(fatal(slow.asked(30s))) << "the change never asked its source";

    const auto second = home.xlings({"install", "quick", "-y"}, {{"XLINGS_LOCK_TIMEOUT", "20"}}, 60s);
    expect(eq(second.exit_code, 0)) << second.transcript();
    expect(installed_(home, "quick")) << second.transcript();
    expect(!first.ended.load()) << "the change ended before its source answered";

    slow.open();
    const auto& one = first.join();
    expect(eq(one.exit_code, 0)) << one.transcript();
    expect(one.out.contains("prepared")) << one.transcript();
    expect(installed_(home, "slow") && installed_(home, "other")) << one.transcript();
    expect(eq(slow.requests(), 1)) << "what was fetched was fetched again";
}};

E2E InstallConcurrency__TwoInstallsOfOnePackageFetchItsArchiveOnce{"InstallConcurrency.TwoInstallsOfOnePackageFetchItsArchiveOnce", tag{"area:xim"}, clause{"INSTALL-FETCH-UNLOCKED"}, cap::xlings_bin, [] {
    Source source(archive_());
    auto home = hc::seeded("install-same", {{"slow", recipe_("slow", source.url("slow-1.0.0.bin"))}});
    Running first(home, {"install", "slow", "-y"});
    expect(fatal(source.asked(30s))) << "the first install never asked the source";
    Running second(home, {"install", "slow", "-y"});
    std::this_thread::sleep_for(3s);   // the second is waiting by now, for the archive or for the home
    source.open();
    const auto& one = first.join();
    const auto& two = second.join();
    expect(eq(one.exit_code, 0)) << one.transcript();
    expect(eq(two.exit_code, 0)) << two.transcript();
    expect(installed_(home, "slow"));
    expect(eq(source.requests(), 1)) << "the archive was fetched more than once";
}};

// The archives are asked for before the home is taken, and the locked part does not ask again for one that
// was refused: the case holds the home while the source answers.
E2E InstallConcurrency__AFailedFetchIsReportedAndNotRepeated{"InstallConcurrency.AFailedFetchIsReportedAndNotRepeated", tag{"area:xim"}, clause{"INSTALL-FETCH-UNLOCKED"}, cap::xlings_bin, [] {
    Source gone(archive_(), 404);
    gone.open();
    auto home = hc::seeded("install-gone", {{"slow", recipe_("slow", gone.url("slow-1.0.0.bin"))}});
    luban::platform::FileLock held;
    std::string why;
    expect(fatal(held.acquire(home.dir() / ".xlings.lock", 5s, {}, why))) << why;
    Running install(home, {"install", "slow", "-y"});
    expect(fatal(gone.asked(30s))) << "the source was not asked while the home was held";
    int asked = 0;   // the fetch's own attempts are over when no further one comes
    while (asked != gone.requests()) {
        asked = gone.requests();
        std::this_thread::sleep_for(5s);
    }
    held.release();
    const auto& r = install.join();
    expect(eq(r.exit_code, 1)) << r.transcript();
    expect(!installed_(home, "slow"));
    expect(hc::has(r.transcript(), "download failed")) << r.transcript();
    expect(eq(gone.requests(), asked)) << "asked again while the home was held\n" << r.transcript();
}};

// The question is asked before anything is fetched.
E2E InstallConcurrency__ADeclinedInstallFetchesNothing{"InstallConcurrency.ADeclinedInstallFetchesNothing", tag{"area:xim"}, clause{"INSTALL-FETCH-UNLOCKED"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    Source source(archive_());
    source.open();
    auto home = hc::seeded("install-declined", {{"slow", recipe_("slow", source.url("slow-1.0.0.bin"))}});
    auto env = home.env();
    env["XLINGS_THEME"] = "dark";   // a stated background: the terminal is not asked for its colour, which reads input
    const auto r = home.xlings(tk::RunOptions{.argv = {"install", "slow"}, .env = env, .timeout = 60s,
                                              .stdin_data = "n\n", .pty = true});
    expect(eq(r.exit_code, 0)) << r.transcript();
    expect(hc::has(r.transcript(), "cancelled")) << r.transcript();
    expect(!installed_(home, "slow"));
    expect(eq(source.requests(), 0)) << r.transcript();
}};
