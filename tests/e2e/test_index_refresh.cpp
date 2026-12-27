// What a refresh of the indexes says and ends with (design 2026-12-27, D237 and D238; #814). An index that keeps the
// snapshot it has because no source gave the new one is "not refreshed": it was told as up to date, with exit code 0.
// `update` ends with 1 where an index that was asked for -- the main one, one the home configures -- was not
// refreshed; one the main index declares comes along, and is told of.
import luban.testkit;
import luban.platform;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.config;
import xlings.core.xim.extract;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xim = xlings::xim;
using Json = nlohmann::json;

namespace {

constexpr std::string_view kMain = xlings::Config::DEFAULT_INDEX_REPO_NAME;
constexpr int kAlways = std::numeric_limits<int>::max();

// The host the indexes are published on: the files put on it, and a number of requests for one answered 503 first.
class Publisher {
public:
    Publisher() {
        auto listener = luban::platform::LoopbackListener::open();
        if (!listener) throw std::runtime_error(listener.error());
        listener_ = std::move(*listener);
        port_ = listener_.port();
        thread_ = std::jthread([this](std::stop_token stop) {
            while (!stop.stop_requested())
                if (auto client = listener_.accept(20ms); client && *client) answer_(**client);
        });
    }
    std::string url() const { return std::format("http://127.0.0.1:{}", port_); }
    void put(const std::string& name, std::string body) {
        const std::scoped_lock lock(mutex_);
        files_[name] = std::move(body);
    }
    // The next `times` requests for a name that begins so are answered 503.
    void refuse(std::string prefix, int times) {
        const std::scoped_lock lock(mutex_);
        refused_ = std::move(prefix);
        times_ = times;
    }

private:
    void answer_(luban::platform::TcpStream& client) {
        std::string request;
        std::array<char, 2048> buffer{};
        for (const auto until = std::chrono::steady_clock::now() + 5s;
             request.find("\r\n\r\n") == std::string::npos && std::chrono::steady_clock::now() < until;) {
            const auto got = client.poll_receive(buffer, 50ms);
            if (!got || (*got && **got == 0)) return;
            if (*got) request.append(buffer.data(), **got);
        }
        const auto from = request.find(" /") + 2, to = request.find(' ', from);
        if (from < 2 || to == std::string::npos) return;
        const auto [status, body] = file_(request.substr(from, to - from));
        const auto head = std::format("HTTP/1.1 {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", status, body.size());
        (void)client.send_all(head, 5s);
        if (!request.starts_with("HEAD ")) (void)client.send_all(body, 5s);
    }
    std::pair<std::string, std::string> file_(const std::string& name) {
        const std::scoped_lock lock(mutex_);
        if (times_ > 0 && !refused_.empty() && name.starts_with(refused_)) {
            if (times_ != kAlways) --times_;
            return {"503 Service Unavailable", "later"};
        }
        const auto it = files_.find(name);
        return it == files_.end() ? std::pair{std::string("404 Not Found"), std::string("no")} : std::pair{std::string("200 OK"), it->second};
    }

    std::mutex mutex_;
    std::map<std::string, std::string> files_;
    std::string refused_;
    int times_ { 0 };
    luban::platform::LoopbackListener listener_;
    std::uint16_t port_ { 0 };
    std::jthread thread_;
};

std::string recipe_(std::string_view name) {
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', type = 'package', archs = {{ 'x86_64', 'aarch64' }},
    xpm = {{ linux = {{ ['1.0.0'] = {{}} }}, macosx = {{ ['1.0.0'] = {{}} }}, windows = {{ ['1.0.0'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
    os.mkdir(path.join(pkginfo.install_dir(), 'bin'))
    io.writefile(path.join(pkginfo.install_dir(), 'bin', '{0}'), '#!/bin/sh\necho {0}\n')
    return true
end
function config()
    xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
    return true
end
)LUA", name);
}

struct Published {
    tk::Home  home;
    Publisher host;
    std::map<std::string, Json> pointers;

    // Snapshot `version` of index `name`: these packages, and for the main index the sub-index it declares.
    void publish(const std::string& name, const std::string& version, const std::vector<std::string>& packages) {
        std::vector<xim::TarEntry> entries{
            {.path = "pkgs", .mode = 0755, .directory = true}, {.path = "pkgs/a", .mode = 0755, .directory = true},
            {.path = "xim-indexrepos.lua", .content = name != kMain ? std::string("xim_indexrepos = {}\n")
                : std::string("xim_indexrepos = {\n    [\"extra\"] = {\n        [\"GLOBAL\"] = \"https://index.invalid/xim-pkgindex-extra.git\",\n    },\n}\n"),
             .mode = 0644}};
        for (const auto& p : packages) entries.push_back({.path = std::format("pkgs/a/{}.lua", p), .content = recipe_(p), .mode = 0644});
        const auto archive = std::format("{}-index-{}.tar.gz", name, version);
        const auto file = home.root() / "published" / archive;
        fs::create_directories(file.parent_path());
        if (auto written = xim::write_tar_gz_entries(file, entries); !written) throw std::runtime_error(written.error());
        const auto body = tk::read_file(file);
        host.put(archive, body);
        pointers[name] = {{"format_version", 1}, {"index_version", version}, {"index_name", name}, {"generated_at", "2026-12-27T00:00:00Z"},
                          {"artifact", {{"name", archive}, {"sha256", luban::sha256::hex(body)}, {"size", body.size()}}}};
        host.put("xim-index-pointers.json", Json{{"indexes", pointers}}.dump());
    }
    // `extra` configured by the home itself, beside the main index that declares it.
    void configure(bool extra) {
        const std::string url = "https://index.invalid/xim-pkgindex.git";
        auto repos = Json::array({{{"name", std::string(kMain)}, {"url", url}}});
        if (extra) repos.push_back({{"name", "extra"}, {"url", "https://index.invalid/xim-pkgindex-extra.git"}});
        const Json config = {{"mirror", "GLOBAL"}, {"index_repos", repos}, {"xim", {{"index-repo", url}, {"index-base", host.url()}}}};
        tk::write_file(home.dir() / ".xlings.json", config.dump());
    }
    fs::path data() const { return home.dir() / "data"; }
    std::string snapshot() const { return tk::read_file(data() / "xim-pkgindex" / ".xlings-index-version"); }
};

// A home that has the first snapshot of both, where the second is published.
std::unique_ptr<Published> published_(std::string_view name, bool extraConfigured = false) {
    auto p = std::make_unique<Published>(tk::Home::isolated(name));
    p->publish(std::string(kMain), "one", {"tool"});
    p->publish("extra", "one", {"more"});
    p->configure(extraConfigured);
    fs::create_directories(p->home.dir() / "bin");
    tk::place_entry(p->home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(fatal(eq(p->home.xlings({"self", "init"}).exit_code, 0)));
    const auto first = p->home.xlings({"update"});
    expect(fatal(eq(first.exit_code, 0))) << first.transcript();
    expect(fatal(eq(p->snapshot(), "one"))) << first.transcript();
    fs::remove(p->data() / "index-checked.json");
    p->publish(std::string(kMain), "two", {"tool", "fresh"});
    p->publish("extra", "two", {"more", "another"});
    return p;
}

bool says_(const tk::RunResult& run, std::string_view text) { return run.transcript().find(text) != std::string::npos; }

}  // namespace

E2E IndexRefresh__AnIndexThatCouldNotBeFetchedIsNotUpToDate{"IndexRefresh.AnIndexThatCouldNotBeFetchedIsNotUpToDate", tag{"area:xim"}, clause{"INDEX-NOT-REFRESHED"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-main");
    expect(fatal(eq(p->home.xlings({"install", "tool", "-y"}).exit_code, 0)));
    fs::remove(p->data() / "index-checked.json");
    p->host.refuse("xim-index-t", kAlways);   // the main index's archive; the pointer that names it is there

    const auto update = p->home.xlings({"update"});
    expect(eq(update.exit_code, 1)) << update.transcript();
    expect(says_(update, "xim not refreshed (")) << update.transcript();
    expect(says_(update, "503")) << "why is said\n" << update.transcript();
    expect(!says_(update, "xim one,") && !says_(update, "to date: xim")) << update.transcript();
    // The snapshot there was serves, and the next command asks again.
    expect(eq(p->snapshot(), "one"));
    expect(!static_cast<bool>(fs::exists(p->data() / "index-checked.json")));
    // A package's update goes on with that index.
    const auto package = p->home.xlings({"update", "tool", "-y"});
    expect(eq(package.exit_code, 0)) << package.transcript();
    expect(says_(package, "xim not refreshed (")) << package.transcript();
    // The machine's record of the same.
    const auto record = p->home.xlings({"interface", "update_packages", "--args", "{}"});
    expect(ne(record.out.find("\"state\":\"failed\""), std::string::npos)) << record.transcript();

    p->host.refuse("", 0);
    const auto then = p->home.xlings({"update"});
    expect(eq(then.exit_code, 0)) << then.transcript();
    expect(eq(p->snapshot(), "two")) << then.transcript();
    expect(static_cast<bool>(fs::exists(p->data() / "index-checked.json")));
}};

// Each source is asked twice at once; none answers, and after a moment each is asked again.
E2E IndexRefresh__SourcesThatFailForAMomentAreAskedAgain{"IndexRefresh.SourcesThatFailForAMomentAreAskedAgain", tag{"area:xim"}, clause{"INDEX-ASKED-AGAIN"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-again");
    p->host.refuse("xim-index-t", 2);
    const auto update = p->home.xlings({"update"});
    expect(eq(update.exit_code, 0)) << update.transcript();
    expect(eq(p->snapshot(), "two")) << update.transcript();
    expect(!says_(update, "not refreshed")) << update.transcript();
}};

E2E IndexRefresh__AnIndexThatComesAlongDoesNotDecide{"IndexRefresh.AnIndexThatComesAlongDoesNotDecide", tag{"area:xim"}, clause{"INDEX-NOT-REFRESHED"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-along");
    p->host.refuse("extra-index-", kAlways);
    const auto update = p->home.xlings({"update"});
    expect(eq(update.exit_code, 0)) << update.transcript();
    expect(says_(update, "extra not refreshed (")) << update.transcript();
    expect(eq(p->snapshot(), "two")) << update.transcript();
    // The publisher was asked: a command after it does not ask again.
    expect(static_cast<bool>(fs::exists(p->data() / "index-checked.json"))) << update.transcript();
    // It goes on serving what it has.
    expect(eq(p->home.xlings({"info", "extra:more"}).exit_code, 0));
}};

E2E IndexRefresh__AnIndexTheHomeConfiguresDecides{"IndexRefresh.AnIndexTheHomeConfiguresDecides", tag{"area:xim"}, clause{"INDEX-NOT-REFRESHED"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-configured", /*extraConfigured=*/true);
    p->host.refuse("extra-index-", kAlways);
    const auto update = p->home.xlings({"update"});
    expect(eq(update.exit_code, 1)) << update.transcript();
    expect(says_(update, "extra not refreshed (")) << update.transcript();
    expect(eq(p->snapshot(), "two")) << update.transcript();
}};

// `self update` needs the main index, which names the newest xlings: another decides nothing for it.
E2E IndexRefresh__SelfUpdateAsksForTheMainIndex{"IndexRefresh.SelfUpdateAsksForTheMainIndex", tag{"area:xim"}, clause{"INDEX-NOT-REFRESHED"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-self-update", /*extraConfigured=*/true);
    p->host.refuse("extra-index-", kAlways);
    const auto beside = p->home.xlings({"self", "update", "--check"});
    expect(eq(beside.exit_code, 0)) << beside.transcript();
    expect(says_(beside, "extra not refreshed (")) << beside.transcript();
    p->publish(std::string(kMain), "three", {"tool"});
    p->host.refuse("xim-index-three", kAlways);
    const auto main = p->home.xlings({"self", "update", "--check"});
    expect(eq(main.exit_code, 1)) << main.transcript();
    expect(says_(main, "xim not refreshed (")) << main.transcript();
}};
