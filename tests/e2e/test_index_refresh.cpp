// What a refresh of the indexes says and ends with (design 2026-12-27, D237 and D238; #814). An index that keeps the
// snapshot it has because no source gave the new one is "not refreshed": it was told as up to date, with exit code 0.
// `update` ends with 1 where an index that was asked for -- the main one, one the home configures -- was not
// refreshed; one the main index declares comes along, and is told of.
import luban.testkit;
import std;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.config;
import xlings.core.xim.extract;
import xlings.test.support.home_contract;
import xlings.test.support.publisher;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace hc = home_contract;
namespace xim = xlings::xim;
using Json = nlohmann::json;
using xlings::test::support::Publisher;
using xlings::test::support::kAlways;
using xlings::test::support::Silent;

namespace {

constexpr std::string_view kMain = xlings::Config::DEFAULT_INDEX_REPO_NAME;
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
    void configure(bool extra, Json base = nullptr) {
        if (base.is_null()) base = host.url();
        const std::string url = "https://index.invalid/xim-pkgindex.git";
        auto repos = Json::array({{{"name", std::string(kMain)}, {"url", url}}});
        if (extra) repos.push_back({{"name", "extra"}, {"url", "https://index.invalid/xim-pkgindex-extra.git"}});
        const Json config = {{"mirror", "GLOBAL"}, {"index_repos", repos}, {"xim", {{"index-repo", url}, {"index-base", base}}}};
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

// A host that takes the connection and says nothing: it is waited for once in a command, however many indexes it
// has, and the wait is said while it lasts.
E2E IndexRefresh__AHostThatDoesNotAnswerIsWaitedForOnce{"IndexRefresh.AHostThatDoesNotAnswerIsWaitedForOnce", tag{"area:xim"}, clause{"ROUTE-BOUND"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-silent", true);
    const Silent silent;
    p->configure(true, silent.url());
    const auto begun = std::chrono::steady_clock::now();
    const auto update = p->home.xlings({"update"}, {{"XLINGS_INDEX_HTTP_TIMEOUT", "3:5"}});
    const auto took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - begun).count();
    expect(eq(update.exit_code, 1)) << update.transcript();
    expect(says_(update, silent.host() + " did not answer in 3 s")) << update.transcript();
    expect(says_(update, "waiting for " + silent.host())) << update.transcript();
    expect(says_(update, "xim, extra not refreshed (")) << "one line for one reason\n" << update.transcript();
    expect(eq(silent.connections(), 1)) << update.transcript();
    expect(lt(took, 15)) << update.transcript();
    expect(eq(p->snapshot(), "one"));
}};

// A name the index here does not have is looked for in a newer one, for twenty seconds at most, and then answered
// from what is here; a name it has is not looked for elsewhere.
E2E IndexRefresh__AnUnknownNameIsAnsweredWithoutTheNetwork{"IndexRefresh.AnUnknownNameIsAnsweredWithoutTheNetwork", tag{"area:xim"}, clause{"ANSWER-FIRST"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-unknown");
    const Silent silent;
    p->configure(false, silent.url());
    const auto begun = std::chrono::steady_clock::now();
    const auto unknown = p->home.xlings({"install", "no-such-name-here", "-y"});
    const auto took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - begun).count();
    expect(eq(unknown.exit_code, 1)) << unknown.transcript();
    expect(le(took, 21)) << unknown.transcript();
    expect(says_(unknown, "no-such-name-here")) << unknown.transcript();
    expect(says_(unknown, silent.host() + " did not answer")) << unknown.transcript();
    // Nor is anything asked once a package of it is there: the lock records the index that was used.
    const auto asked = silent.connections();
    const auto known = p->home.xlings({"install", "tool", "-y"});
    expect(eq(known.exit_code, 0)) << known.transcript();
    expect(eq(silent.connections(), asked)) << known.transcript();
    expect(tk::read_file(p->home.dir() / "subos/default/xlings.lock").contains(std::string(kMain) + "@one"));
}};

// Two hosts of an index, the first of which says nothing: the second is asked beside it, and its answer is taken.
E2E IndexRefresh__AnotherHostIsAskedBesideASilentOne{"IndexRefresh.AnotherHostIsAskedBesideASilentOne", tag{"area:xim"}, clause{"ROUTE-BOUND"}, cap::xlings_bin, [] {
    const auto p = published_("refresh-beside");
    const Silent silent;
    p->configure(false, Json{{"GLOBAL", silent.url()}, {"CN", p->host.url()}});
    const auto begun = std::chrono::steady_clock::now();
    const auto update = p->home.xlings({"update"});
    const auto took = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - begun).count();
    expect(eq(update.exit_code, 0)) << update.transcript();
    expect(eq(p->snapshot(), "two")) << update.transcript();
    expect(eq(silent.connections(), 1)) << update.transcript();
    expect(lt(took, 9)) << "the first host's ten seconds are not waited out\n" << update.transcript();
}};

// An index is the same one by the address of whichever region: an entry written where one address was in use configures
// it where the mirror is another, and is no second repository under its name.
E2E IndexRefresh__AnIndexIsKnownByTheAddressOfAnyRegion{"IndexRefresh.AnIndexIsKnownByTheAddressOfAnyRegion", tag{"area:xim"}, clause{"SUBINDEX-ANY-REGION"}, cap::xlings_bin, [] {
    auto home = hc::seeded("index-regions", {});   // an index of its own: the shared one is a link in every home
    tk::write_file(hc::index_of(home) / "xim-indexrepos.lua", R"LUA(xim_indexrepos = {
    ["more"] = {
        ["GLOBAL"] = "https://global.invalid/x/more.git",
        ["CN"] = "https://region.invalid/x/more.git",
    },
}
)LUA");
    for (const std::string mirror : {"GLOBAL", "CN"}) {
        expect(fatal(eq(home.xlings({"config", "--mirror", mirror}).exit_code, 0)));
        for (const std::string at : {"https://global.invalid/x/more.git", "https://region.invalid/x/more"}) {
            const auto r = home.xlings({"config", "--index-repo", "more:" + at});
            expect(eq(r.exit_code, 0)) << mirror << r.transcript();
            expect(r.transcript().contains("stays a sub-index")) << mirror << r.transcript();
        }
        const auto other = home.xlings({"config", "--index-repo", "more:https://other.invalid/x/more.git"});
        expect(eq(other.exit_code, 1)) << mirror << other.transcript();
    }
}};
