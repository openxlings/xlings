import std;
import xlings.core.xim.indexfetch;
import xlings.core.config;
import luban.platform;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using xlings::xim::parse_index_manifest;
using xlings::xim::index_asset_urls;
using xlings::xim::reconcile_index_temps;

// ── #377: per-repo artifact sources ──
static xlings::IndexRepo mkrepo(std::string name, std::string base) {
    xlings::IndexRepo r;
    r.name = std::move(name);
    r.url = "https://x/y.git";
    if (!base.empty()) r.artifactBases = {{"", std::move(base)}};
    return r;
}

// #598: a repo declaring several region bases. Preferred first, exactly as
// parse_region_chain hands them over.
static xlings::IndexRepo mkrepo_chain(std::string name,
                                      std::vector<std::pair<std::string, std::string>> bases) {
    xlings::IndexRepo r;
    r.name = std::move(name);
    r.url = "https://x/y.git";
    for (auto& [region, url] : bases) r.artifactBases.push_back({region, url});
    return r;
}

UTest ArtifactSourceFor__GithubForgeBase{"ArtifactSourceFor.GithubForgeBase", [] {
    auto s = xlings::xim::artifact_source_for(
        mkrepo("mcpplibs", "https://github.com/xlings-res/mcpp-index"));
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(static_cast<bool>(s->forge()));
    expect(eq(s->server, "https://github.com/xlings-res"));
    expect(eq(s->repoName, "mcpp-index"));
    expect(eq(s->key, "mcpplibs"));
    expect(!static_cast<bool>(s->localDir.has_value()));
}};

UTest ArtifactSourceFor__GitcodeForgeBaseTrimsTrailingSlash{"ArtifactSourceFor.GitcodeForgeBaseTrimsTrailingSlash", [] {
    auto s = xlings::xim::artifact_source_for(
        mkrepo("m", "https://gitcode.com/xlings-res/mcpp-index/"));
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(static_cast<bool>(s->forge()));
    expect(eq(s->server, "https://gitcode.com/xlings-res"));
    expect(eq(s->repoName, "mcpp-index"));
}};

UTest ArtifactSourceFor__FlatHttpBase{"ArtifactSourceFor.FlatHttpBase", [] {
    auto s = xlings::xim::artifact_source_for(
        mkrepo("m", "https://example.com/idx/myindex"));
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(!static_cast<bool>(s->forge()));
    expect(eq(s->repoName, "myindex"));
    expect(!static_cast<bool>(s->localDir.has_value()));
}};

UTest ArtifactSourceFor__LocalDirAndFileUrl{"ArtifactSourceFor.LocalDirAndFileUrl", [] {
    auto s1 = xlings::xim::artifact_source_for(mkrepo("m", "/tmp/serve/myindex"));
    expect(fatal(static_cast<bool>(s1.has_value())));
    expect(fatal(static_cast<bool>(s1->localDir.has_value())));
    expect(!static_cast<bool>(s1->forge()));
    expect(eq(s1->repoName, "myindex"));
    auto s2 = xlings::xim::artifact_source_for(mkrepo("m", "file:///tmp/serve/myindex"));
    expect(fatal(static_cast<bool>(s2.has_value())));
    expect(fatal(static_cast<bool>(s2->localDir.has_value())));
    expect(eq(s2->localDir->generic_string(), "/tmp/serve/myindex"));
}};

UTest ArtifactSourceFor__EmptyBaseIsNullopt{"ArtifactSourceFor.EmptyBaseIsNullopt", [] {
    expect(!static_cast<bool>(xlings::xim::artifact_source_for(mkrepo("m", "")).has_value()));
}};

UTest SelectManifest__ExactMatchWins{"SelectManifest.ExactMatchWins", [] {
    std::map<std::string, xlings::xim::IndexManifest> p;
    p["a"].index_name = "a";
    p["b"].index_name = "b";
    auto* m = xlings::xim::select_manifest(p, "b", true);
    expect(fatal(ne(m, nullptr)));
    expect(eq(m->index_name, "b"));
}};

UTest SelectManifest__SoleEntryFallbackOnlyWhenEnabled{"SelectManifest.SoleEntryFallbackOnlyWhenEnabled", [] {
    std::map<std::string, xlings::xim::IndexManifest> p;
    p["mcpp"].index_name = "mcpp";
    expect(ne(xlings::xim::select_manifest(p, "mcpplibs", true), nullptr));
    expect(eq(xlings::xim::select_manifest(p, "mcpplibs", false), nullptr));  // official: exact only
}};

UTest SelectManifest__MultiEntryMissIsNull{"SelectManifest.MultiEntryMissIsNull", [] {
    std::map<std::string, xlings::xim::IndexManifest> p;
    p["a"].index_name = "a";
    p["b"].index_name = "b";
    expect(eq(xlings::xim::select_manifest(p, "c", true), nullptr));
}};

UTest IndexAssetUrls__CustomForgeVersionedTagFirstSingleServer{"IndexAssetUrls.CustomForgeVersionedTagFirstSingleServer", [] {
    auto s = xlings::xim::artifact_source_for(
        mkrepo("m", "https://github.com/xlings-res/mcpp-index"));
    auto urls = index_asset_urls("mcpp-index-2e23e20.tar.gz", "GLOBAL", "2e23e20", &*s);
    expect(fatal(eq(urls.size(), 2u)));
    expect(eq(urls[0], "https://github.com/xlings-res/mcpp-index/releases/download/v2e23e20/mcpp-index-2e23e20.tar.gz"));
    expect(eq(urls[1], "https://github.com/xlings-res/mcpp-index/releases/download/latest/mcpp-index-2e23e20.tar.gz"));
}};

UTest IndexAssetUrls__CustomFlatBase{"IndexAssetUrls.CustomFlatBase", [] {
    auto s = xlings::xim::artifact_source_for(
        mkrepo("m", "https://example.com/idx/myindex"));
    auto urls = index_asset_urls("a.tar.gz", "GLOBAL", "1", &*s);
    expect(fatal(eq(urls.size(), 1u)));
    expect(eq(urls[0], "https://example.com/idx/myindex/a.tar.gz"));
}};

UTest IndexPointerUrls__CustomForgeRawUrl{"IndexPointerUrls.CustomForgeRawUrl", [] {
    auto s = xlings::xim::artifact_source_for(
        mkrepo("m", "https://github.com/xlings-res/mcpp-index"));
    auto urls = xlings::xim::index_pointer_urls("mcpp-index-pointers.json", "GLOBAL", &*s);
    expect(fatal(eq(urls.size(), 1u)));
    expect(eq(urls[0], "https://raw.githubusercontent.com/xlings-res/mcpp-index/main/mcpp-index-pointers.json"));
}};

// ── #598: a region chain is tried in order, not collapsed ────────
UTest ArtifactSourceFor__ChainKeepsPreferredIdentityAndAlternates{"ArtifactSourceFor.ChainKeepsPreferredIdentityAndAlternates", [] {
    auto s = xlings::xim::artifact_source_for(mkrepo_chain("mcpplibs", {
        {"CN",     "https://gitcode.com/xlings-res/mcpp-index"},
        {"GLOBAL", "https://github.com/xlings-res/mcpp-index"}}));
    expect(fatal(static_cast<bool>(s.has_value())));
    // Identity is the PREFERRED base's: the pointer filename and the per-base
    // pointer cache key must not flip when a fallback is added.
    expect(eq(s->base, "https://gitcode.com/xlings-res/mcpp-index"));
    expect(eq(s->repoName, "mcpp-index"));
    expect(eq(s->key, "mcpplibs"));
    expect(fatal(eq(s->altBases.size(), 1u)));
    expect(eq(s->altBases[0], "https://github.com/xlings-res/mcpp-index"));
}};

// A base with no last path segment derives to nothing. Config-level parsing
// makes one hard to reach (empty values are dropped, trailing slashes trimmed),
// so this is a guard rather than a reported bug -- but "the first entry decides
// for the whole declaration" is the exact shape #598 was, and it should not
// come back one level down.
UTest ArtifactSourceFor__FirstUnderivableBaseDoesNotCancelTheChain{"ArtifactSourceFor.FirstUnderivableBaseDoesNotCancelTheChain", [] {
    auto s = xlings::xim::artifact_source_for(mkrepo_chain("m", {
        {"CN",     "/"},
        {"GLOBAL", "https://github.com/o/myindex"}}));
    expect(fatal(static_cast<bool>(s.has_value())));
    expect(eq(s->base, "https://github.com/o/myindex"));
    expect(static_cast<bool>(s->altBases.empty()));
}};

UTest IndexPointerUrls__CustomChainTriesEveryRegionInOrder{"IndexPointerUrls.CustomChainTriesEveryRegionInOrder", [] {
    auto s = xlings::xim::artifact_source_for(mkrepo_chain("mcpplibs", {
        {"CN",     "https://gitcode.com/xlings-res/mcpp-index"},
        {"GLOBAL", "https://github.com/xlings-res/mcpp-index"}}));
    auto urls = xlings::xim::index_pointer_urls("mcpp-index-pointers.json", "CN", &*s);
    // The whole point of #598: a 403 from the first must be able to fall
    // through to the second instead of ending in a git clone.
    expect(fatal(eq(urls.size(), 2u)));
    expect(eq(urls[0], "https://raw.gitcode.com/xlings-res/mcpp-index/raw/main/mcpp-index-pointers.json"));
    expect(eq(urls[1], "https://raw.githubusercontent.com/xlings-res/mcpp-index/main/mcpp-index-pointers.json"));
}};

UTest IndexAssetUrls__CustomChainIsGroupedPerBaseVersionedTagFirst{"IndexAssetUrls.CustomChainIsGroupedPerBaseVersionedTagFirst", [] {
    auto s = xlings::xim::artifact_source_for(mkrepo_chain("m", {
        {"CN",     "https://gitcode.com/xlings-res/mcpp-index"},
        {"GLOBAL", "https://github.com/xlings-res/mcpp-index"}}));
    auto urls = index_asset_urls("mcpp-index-2e23e20.tar.gz", "CN", "2e23e20", &*s);
    expect(fatal(eq(urls.size(), 4u)));
    expect(eq(urls[0], "https://gitcode.com/xlings-res/mcpp-index/releases/download/v2e23e20/mcpp-index-2e23e20.tar.gz"));
    expect(eq(urls[1], "https://gitcode.com/xlings-res/mcpp-index/releases/download/latest/mcpp-index-2e23e20.tar.gz"));
    expect(eq(urls[2], "https://github.com/xlings-res/mcpp-index/releases/download/v2e23e20/mcpp-index-2e23e20.tar.gz"));
    expect(eq(urls[3], "https://github.com/xlings-res/mcpp-index/releases/download/latest/mcpp-index-2e23e20.tar.gz"));
}};

UTest IndexPointerUrls__CustomChainMixesForgeAndFlatBases{"IndexPointerUrls.CustomChainMixesForgeAndFlatBases", [] {
    auto s = xlings::xim::artifact_source_for(mkrepo_chain("m", {
        {"CN",     "https://mirror.example.cn/idx/myindex"},
        {"GLOBAL", "https://github.com/o/myindex"}}));
    auto urls = xlings::xim::index_pointer_urls("myindex-pointers.json", "CN", &*s);
    expect(fatal(eq(urls.size(), 2u)));
    expect(eq(urls[0], "https://mirror.example.cn/idx/myindex/myindex-pointers.json"));
    expect(eq(urls[1], "https://raw.githubusercontent.com/o/myindex/main/myindex-pointers.json"));
}};

UTest IndexPointerUrls__CustomChainSkipsLocalBasesInUrls{"IndexPointerUrls.CustomChainSkipsLocalBasesInUrls", [] {
    // A local base is served by obtain_file's forced override, not by a URL.
    // It must not silently drop the remote base that follows it.
    auto s = xlings::xim::artifact_source_for(mkrepo_chain("m", {
        {"CN",     "/srv/mirror/myindex"},
        {"GLOBAL", "https://github.com/o/myindex"}}));
    auto urls = xlings::xim::index_pointer_urls("myindex-pointers.json", "CN", &*s);
    expect(fatal(eq(urls.size(), 1u)));
    expect(eq(urls[0], "https://raw.githubusercontent.com/o/myindex/main/myindex-pointers.json"));
}};

UTest IndexManifest__ParsesValid{"IndexManifest.ParsesValid", [] {
    auto m = parse_index_manifest(R"({
        "format_version": 1,
        "index_version": "0.4.52",
        "index_name": "xim",
        "generated_at": "2026-06-22T00:00:00Z",
        "source_commit": "abc123",
        "artifact": { "name": "xim-index-0.4.52.tar.gz", "sha256": "DEADbeef", "size": 95000 },
        "signature": null
    })");
    expect(fatal(static_cast<bool>(m.has_value())));
    expect(eq(m->format_version, 1));
    expect(eq(m->index_version, "0.4.52"));
    expect(eq(m->artifact_name, "xim-index-0.4.52.tar.gz"));
    expect(eq(m->artifact_sha256, "deadbeef"));   // lowercased
    expect(eq(m->artifact_size, 95000u));
}};

UTest IndexManifest__RejectsMissingArtifact{"IndexManifest.RejectsMissingArtifact", [] {
    expect(!static_cast<bool>(parse_index_manifest(R"({"format_version":1})").has_value()));
}};

UTest IndexManifest__RejectsMissingSha256{"IndexManifest.RejectsMissingSha256", [] {
    expect(!static_cast<bool>(parse_index_manifest(
        R"({"format_version":1,"artifact":{"name":"x.tar.gz"}})").has_value()));
}};

UTest IndexManifest__RejectsGarbage{"IndexManifest.RejectsGarbage", [] {
    expect(!static_cast<bool>(parse_index_manifest("not json").has_value()));
}};

UTest IndexAssetUrls__BuildsReleaseDownloadUrlForGlobal{"IndexAssetUrls.BuildsReleaseDownloadUrlForGlobal", [] {
    auto urls = index_asset_urls("xim-index-latest.json", "GLOBAL");
    expect(fatal(!static_cast<bool>(urls.empty())));
    // Must hit the xim-index repo's release-download path on a resource server.
    bool found = false;
    for (auto& u : urls) {
        if (u.find("/xim-index/releases/download/") != std::string::npos
            && u.find("xim-index-latest.json") != std::string::npos) {
            found = true;
            break;
        }
    }
    expect(static_cast<bool>(found)) << "no release-download URL for the pointer asset";
}};

UTest IndexAssetUrls__PrefersVersionedTagWhenVersionGiven{"IndexAssetUrls.PrefersVersionedTagWhenVersionGiven", [] {
    // GitCode only serves assets via the versioned tag (`v<version>`), not the
    // rolling `latest` (404 on releases/download/latest/...). When the version
    // is known, the versioned-tag URL must be present and ordered before the
    // `latest` URL on the same server.
    auto urls = index_asset_urls("xim-index-scode-0.4.58.tar.gz", "GLOBAL", "0.4.58");
    expect(fatal(!static_cast<bool>(urls.empty())));
    auto firstVersioned = std::string::npos, firstLatest = std::string::npos;
    for (std::size_t i = 0; i < urls.size(); ++i) {
        if (urls[i].find("/releases/download/v0.4.58/") != std::string::npos
            && firstVersioned == std::string::npos) firstVersioned = i;
        if (urls[i].find("/releases/download/latest/") != std::string::npos
            && firstLatest == std::string::npos) firstLatest = i;
    }
    expect(ne(firstVersioned, std::string::npos)) << "no v0.4.58 versioned-tag URL";
    if (firstLatest != std::string::npos)
        expect(lt(firstVersioned, firstLatest)) << "versioned tag must precede latest";
}};

// An index's files are the same in every region: its own servers are asked first, and the others' after them.
UTest IndexAssetUrls__EveryRegionFallsBackToTheOthers{"IndexAssetUrls.EveryRegionFallsBackToTheOthers", [] {
    const auto at = [](const std::vector<std::string>& urls, std::string_view host) {
        return std::ranges::find_if(urls, [&](const std::string& u) { return u.contains(host); }) - urls.begin();
    };
    for (const auto& [region, first, then] : {std::tuple{"GLOBAL", "github", "gitcode"}, std::tuple{"CN", "gitcode", "github"}}) {
        for (const auto& urls : {index_asset_urls("a.tar.gz", region, "1"), xlings::xim::index_pointer_urls("xim-index-pointers.json", region)}) {
            const auto size = static_cast<std::ptrdiff_t>(urls.size());
            expect(lt(at(urls, first), at(urls, then))) << region;
            expect(lt(at(urls, then), size)) << region;
        }
    }
}};

// ── reconcile_index_temps: recover interrupted swaps, sweep dead-pid leaks ──
UTest ReconcileIndexTemps__RecoversOrphanSweepsDeadKeepsLive{"ReconcileIndexTemps.RecoversOrphanSweepsDeadKeepsLive", [] {
    namespace fs = std::filesystem;
    auto data = fs::temp_directory_path() / "xlings_reconcile_temps_test";
    fs::remove_all(data);
    fs::create_directories(data);

    // A pid far above any live process — is_process_alive() must report dead.
    const std::string deadPid = "2147480000";

    // Case 1: interrupted swap — the live base is MISSING, but an `.old.<dead>`
    // still holds the only good index copy. Must be restored into place.
    auto base   = data / "xim-pkgindex";
    auto orphan = data / ("xim-pkgindex.old." + deadPid);
    fs::create_directories(orphan / "pkgs");
    { std::ofstream(orphan / ".xlings-index-version") << "0.4.50"; }

    // Case 2: leaked staging from a dead pid — must be swept.
    auto leaked = data / ("xim-pkgindex.artifact." + deadPid);
    fs::create_directories(leaked);
    { std::ofstream(leaked / "scratch") << "x"; }

    // Case 3: staging owned by THIS (live) process — must be preserved.
    auto live = data / ("xim-pkgindex.tmp." + std::to_string(luban::platform::get_pid()));
    fs::create_directories(live);

    reconcile_index_temps(data);

    expect(static_cast<bool>(fs::exists(base / "pkgs")))                 << "orphan not restored";
    expect(static_cast<bool>(fs::exists(base / ".xlings-index-version")));
    expect(!static_cast<bool>(fs::exists(orphan)))                       << "orphan dir should be consumed";
    expect(!static_cast<bool>(fs::exists(leaked)))                       << "dead-pid staging not swept";
    expect(static_cast<bool>(fs::exists(live)))                          << "live-pid staging must survive";

    fs::remove_all(data);
}};

// A healthy base must not be clobbered by a stale `.old.<dead>` sibling.
UTest ReconcileIndexTemps__KeepsHealthyBaseDropsStaleBackup{"ReconcileIndexTemps.KeepsHealthyBaseDropsStaleBackup", [] {
    namespace fs = std::filesystem;
    auto data = fs::temp_directory_path() / "xlings_reconcile_keepbase_test";
    fs::remove_all(data);
    fs::create_directories(data);

    auto base = data / "xim-pkgindex";
    fs::create_directories(base / "pkgs");
    { std::ofstream(base / ".xlings-index-version") << "0.4.61"; }

    auto stale = data / "xim-pkgindex.old.2147480001";
    fs::create_directories(stale / "pkgs");
    { std::ofstream(stale / ".xlings-index-version") << "0.4.50"; }  // older copy

    reconcile_index_temps(data);

    expect(static_cast<bool>(fs::exists(base / ".xlings-index-version")));
    // The healthy current index must remain untouched (still 0.4.61). Scope the
    // stream so the handle is closed before remove_all (Windows can't delete a
    // file that's still open).
    std::string v;
    { std::ifstream in(base / ".xlings-index-version"); std::getline(in, v); }
    expect(eq(v, "0.4.61"));
    expect(!static_cast<bool>(fs::exists(stale))) << "spent backup should be reclaimed";

    fs::remove_all(data);
}};
