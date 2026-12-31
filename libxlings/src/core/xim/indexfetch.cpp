module xlings.core.xim.indexfetch;

import std;
import mcpplibs.os;
import xlings.core.utils;
import nlohmann.json;
import luban.http;
import luban.sha.sha256;
import xlings.core.log;
import xlings.core.update_notice;
import xlings.core.config;
import xlings.core.mirror;
import luban.platform;
import xlings.core.xim.trust;
import xlings.core.xim.downloader;
import xlings.core.xim.extract;
import xlings.core.xim.route;
import xlings.core.version_order;

namespace xlings::xim {

namespace detail_ {

// Repo + tag are fixed discovery anchors; overridable for testing/mirrors.
std::string index_repo_name_() {
    if (auto* e = xlings::utils::env_cstr("XLINGS_INDEX_REPO"); e && *e) return e;
    return "xim-index";
}

std::string index_tag_() {
    if (auto* e = xlings::utils::env_cstr("XLINGS_INDEX_TAG"); e && *e) return e;
    return "latest";
}

std::string lower_hex_(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower((unsigned char)c));
    return s;
}

// One candidate of an index's file, into `file`.
struct Wanted {
    std::string sha256;               // empty: nothing to compare it with
    int connectSec { 0 }, maxSec { 0 };
    BytesProgress onProgress;
    std::string label;
};
route::Given fetch_one_(const std::string& url, const std::filesystem::path& file, const Wanted& want, route::Transfer& transfer) {
    luban::http::DownloadOptions opts;
    opts.destFile = file;
    opts.urls = { url };        // one URL per call: we own the fallthrough
    opts.retryCount = 1;        // breadth over depth; don't hammer a 404
    // Bound small index resources even if a peer sends a slow trickle.
    opts.totalTimeoutSec = 120;
    opts.isCancelled = [&transfer] { return transfer.over.load(); };
    opts.onUrlAttemptFailed = [](const std::string& failed, const std::string& e) {
        // Demote a host that stalled / served bad bytes / timed out / gave no
        // response so later fetches this session skip it. Do NOT penalize on
        // plain 404/401: the asset is just absent on that mirror (e.g. gitcode
        // 404s .json) — the host is fine for other assets.
        if (e.find("404") == std::string::npos && e.find("401") == std::string::npos)
            mirror::adaptive::penalize_host(failed);
    };
    if (!want.sha256.empty()) {
        opts.onVerify = [&](const std::string& source) -> std::string {
            auto digest = luban::sha256::hex_file(file);
            if (digest && *digest == want.sha256) return {};
            return std::format("sha256 mismatch (source {}): got {}, want {}",
                               source, digest ? *digest : "<unreadable>", want.sha256);
        };
    }
    if (want.onProgress) opts.onProgress = [&](double total, double now) { want.onProgress(want.label, total, now); };
    if (const auto taken = route::take(opts, /*say=*/true, &transfer.came); !taken) return { taken.error() };
    if (want.connectSec > 0) opts.connectTimeoutSec = want.connectSec;
    if (want.maxSec > 0)     opts.maxTimeSec        = want.maxSec;
    // The download bounds the program stated (XLINGS_DOWNLOAD_*), as a package's
    // download takes them: the transfer reads no variable itself (mcpp#1115 W4).
    state_download_bounds(opts);
    take_loopback(opts);
    auto r = luban::http::download_file(opts);
    if (r.success) return {};
    // The next candidate writes to the same disk.
    route::Given given{ mirror::adaptive::gave_no_answer(url).value_or(r.error.empty() ? "failed: " + url : r.error),
                        r.failure == luban::http::FailureKind::Local };
    log::debug("[index] candidate failed ({}): {}", url, given.error);
    return given;
}

// Download the first working candidate URL into destFile, trying each candidate
// explicitly and continuing past ANY failure — including HTTP 404. This differs
// from tinyhttps::download_file's internal candidate loop, which treats 404 as a
// definitive not-found and stops (correct for a single authoritative asset, but
// wrong for index mirrors: one server 404ing must fall through to the next, e.g.
// gitcode 404 -> github). When wantSha256 is set, a candidate is accepted only
// if its bytes match. Where the one asked says nothing, another host is asked
// beside it (route::first_of). `as_declared`: whoever stated the candidates stated
// their order. Returns empty string on success, else the last error.
std::string download_candidates_(std::vector<std::string> urls,
                                 const std::filesystem::path& destFile,
                                 std::string_view wantSha256,
                                 BytesProgress onProgress = nullptr,
                                 bool as_declared = false) {
    if (urls.empty()) return "no candidate URLs";
    // Nothing to verify a server against: no candidate can answer (xlings#780).
    if (std::ranges::any_of(urls, [](const std::string& u) { return u.starts_with("https://"); }))
        if (auto why = trust::missing(); !why.empty()) return why;
    // With a pinned sha256, mirrors may race ahead of the authoritative URL;
    // without one (the manifest pointer), the authoritative server is asked first
    // and nothing is measured: a silent host is found out by asking it.
    if (!wantSha256.empty() && !as_declared) urls = mirror::adaptive::reorder(std::move(urls), true);

    // #599: the index is small and there is always another candidate, so it
    // gets tighter bounds than a package payload. The shipped defaults (30 s
    // connect / 600 s per attempt) meant one host that completed a handshake
    // and then went silent could hold a candidate for ten minutes.
    // XLINGS_INDEX_HTTP_TIMEOUT=<connectSec>:<maxSec>, or `off` for the
    // download defaults.
    Wanted want{ .sha256 = lower_hex_(std::string(wantSha256)), .connectSec = 0, .maxSec = 120,   // 0: a route's own
                 .onProgress = nullptr, .label = destFile.filename().string() };
    // Two transfers may come at once; what they say is told by one at a time.
    std::mutex telling;
    if (onProgress) want.onProgress = [&](std::string_view label, double total, double now) {
        const std::scoped_lock one(telling);
        onProgress(label, total, now);
    };
    if (auto* e = xlings::utils::env_cstr("XLINGS_INDEX_HTTP_TIMEOUT"); e && *e) {
        std::string v = e;
        if (v == "off") want.maxSec = 0;
        else if (auto colon = v.find(':'); colon != std::string::npos) {
            try {
                auto c = std::stoi(v.substr(0, colon));
                auto m = std::stoi(v.substr(colon + 1));
                if (c > 0) want.connectSec = c;
                if (m > 0) want.maxSec = m;
            } catch (...) { /* unparsable: keep the index defaults */ }
        }
    }

    // Each has a file of its own, since two may be under way; the one that is taken becomes destFile.
    const auto file_of = [&](std::size_t i) {
        auto file = destFile;
        file += std::format(".{}", i);
        return file;
    };
    const auto taken = route::first_of(urls, [&](std::size_t i, route::Transfer& transfer) { return fetch_one_(urls[i], file_of(i), want, transfer); });
    std::error_code ec;
    if (taken) std::filesystem::rename(file_of(*taken), destFile, ec);
    const auto unplaced = ec;
    for (std::size_t i = 0; i < urls.size(); ++i) std::filesystem::remove(file_of(i), ec);
    if (!taken) return taken.error().empty() ? "all candidates failed" : taken.error();
    return unplaced ? std::format("cannot write {}: {}", destFile.string(), unplaced.message()) : std::string{};
}

// The pointer file a base serves. Derived from the base's own last path
// segment, which is why it is NOT constant across a region chain: two mirrors
// of one index may be published under different repo names, and asking the
// second for the first's filename finds nothing (caught by
// custom_index_artifact_test.sh scenario F while it was exactly that).
std::string pointer_file_of_(const ArtifactSource& src) {
    return src.repoName + "-pointers.json";
}

BaseOverride::Entry base_entry_(std::string v) {
    while (!v.empty() && v.back() == '/') v.pop_back();
    BaseOverride::Entry e;
    e.base = v;
    if (v.starts_with("file://")) e.local = std::filesystem::path(v.substr(7));
    else if (v.find("://") == std::string::npos) e.local = std::filesystem::path(v);
    return e;
}

BaseOverride resolve_base_() {
    BaseOverride b;
    // The env override is a single base by construction (one variable, one
    // value); the config key is a region chain (#598).
    if (auto* e = xlings::utils::env_cstr("XLINGS_INDEX_BASE_URL"); e && *e) {
        b.entries.push_back(base_entry_(e));
        return b;
    }
    for (auto& ab : Config::index_bases())   // xim.index-base, preferred first
        b.entries.push_back(base_entry_(ab.url));
    return b;
}

// Obtain `filename` into `dest`: local-dir copy, or remote (base override, else
// the given remoteUrls). Verifies sha256 when wantSha is non-empty.
// #377: `forced` replaces the global env/config base override entirely — a
// custom source must never be redirected by XLINGS_INDEX_BASE_URL; a forge
// custom source passes an EMPTY override ("use the URL list as-is").
std::string obtain_file(const std::string& filename, std::vector<std::string> remoteUrls,
                        const std::filesystem::path& dest, std::string_view wantSha,
                        const BaseOverride* forced = nullptr,
                        BytesProgress onProgress = nullptr) {
    namespace fs = std::filesystem;
    auto b = forced ? *forced : resolve_base_();

    auto copy_local_ = [&](const fs::path& dir, const std::string& name) -> std::string {
        std::error_code ec;
        auto src = dir / name;
        if (!fs::exists(src, ec)) return std::format("local file not found: {}", src.string());
        if (auto copied = mcpplibs::os::fs::copy_file(src, dest); !copied)
            return std::format("copy {} failed: {}", src.string(), copied.error().message());
        if (!wantSha.empty()) {
            auto digest = luban::sha256::hex_file(dest);
            auto want = lower_hex_(std::string(wantSha));
            if (!digest || *digest != want)
                return std::format("sha256 mismatch (local {}): got {}, want {}",
                                   src.string(), digest ? *digest : "<unreadable>", want);
        }
        return {};
    };

    // #598: entries are a declared preference order, so they are tried in that
    // order and one failing continues to the next. No adaptive reorder across
    // them: the user said which comes first.
    std::string lastErr;
    const auto name_in = [&](const BaseOverride::Entry& e) { return e.filename.empty() ? filename : e.filename; };
    const auto both_remote = [](const BaseOverride::Entry& one, const BaseOverride::Entry& next) { return !one.local && !next.local; };
    for (const auto group : b.entries | std::views::chunk_by(both_remote)) {
        const auto& first = group.front();
        auto err = first.local ? copy_local_(*first.local, name_in(first))
                               : download_candidates_(group | std::views::transform([&](const auto& e) { return e.base + "/" + name_in(e); })
                                                            | std::ranges::to<std::vector<std::string>>(),
                                                      dest, wantSha, onProgress, /*as_declared=*/true);
        if (err.empty()) return {};
        lastErr = err;
    }
    if (!b.entries.empty() && !b.allowRemoteUrls) return lastErr;
    if (remoteUrls.empty())
        return lastErr.empty() ? std::string("no candidate URLs") : lastErr;
    auto err = download_candidates_(std::move(remoteUrls), dest, wantSha, onProgress);
    if (err.empty()) return {};
    return lastErr.empty() ? err : lastErr + "; " + err;
}

// #377/#598: forced override for a custom source. Only LOCAL bases go in here
// — every remote base (forge or flat) is expressed as a URL by
// index_pointer_urls / index_asset_urls, so the whole chain is tried. An
// override with no entries still matters: it means "use the passed URL list,
// but do NOT apply the global index-base override".
//
// Caveat, stated rather than hidden: when a chain mixes local and remote
// bases, the local ones are tried first regardless of the declared region
// order. A local path is not a region-specific location, so a region object
// containing one is not a configuration this trades anything real for.
BaseOverride base_override_for_(const ArtifactSource& src, bool pointerNames = false) {
    BaseOverride b;
    b.allowRemoteUrls = true;
    auto add = [&](const ArtifactSource& s) {
        auto e = base_entry_(s.base);
        if (!e.local) return;
        if (pointerNames) e.filename = pointer_file_of_(s);
        b.entries.push_back(std::move(e));
    };
    add(src);
    for (const auto& alt : src.altBases)
        if (auto s = artifact_source_from_base(alt, src.key)) add(*s);
    return b;
}

}

std::optional<IndexManifest> parse_index_manifest(std::string_view jsonText) {
    try {
        auto j = nlohmann::json::parse(jsonText);
        if (!j.is_object() || !j.contains("artifact") || !j["artifact"].is_object())
            return std::nullopt;
        auto& art = j["artifact"];
        if (!art.contains("name") || !art.contains("sha256")) return std::nullopt;

        IndexManifest m;
        m.format_version  = j.value("format_version", 0);
        m.index_version   = j.value("index_version", std::string{});
        m.index_name      = j.value("index_name", std::string{"xim"});
        m.generated_at    = j.value("generated_at", std::string{});
        m.source_commit   = j.value("source_commit", std::string{});
        m.artifact_name   = art.value("name", std::string{});
        m.artifact_sha256 = detail_::lower_hex_(art.value("sha256", std::string{}));
        m.artifact_size   = art.value("size", std::uint64_t{0});
        if (m.artifact_name.empty() || m.artifact_sha256.empty()) return std::nullopt;

        // #476, all optional: a pointer without them parses exactly as before.
        if (j.contains("requires") && j["requires"].is_object()) {
            m.requirements = j["requires"];
        }
        m.history_truncated = j.value("history_truncated", false);
        if (auto it = j.find("frozen_since"); it != j.end() && it->is_string()) m.frozen_since = *it;
        if (j.contains("history") && j["history"].is_array()) {
            for (const auto& e : j["history"]) {
                if (!e.is_object() || !e.contains("artifact")
                    || !e["artifact"].is_object()) continue;
                const auto& ea = e["artifact"];
                IndexSnapshot s;
                s.index_version   = e.value("index_version", std::string{});
                s.generated_at    = e.value("generated_at", std::string{});
                s.artifact_name   = ea.value("name", std::string{});
                s.artifact_sha256 = detail_::lower_hex_(ea.value("sha256", std::string{}));
                s.artifact_size   = ea.value("size", std::uint64_t{0});
                if (e.contains("requires") && e["requires"].is_object()) {
                    s.requirements = e["requires"];
                }
                // A history entry with no artifact identity is unusable; drop it
                // rather than carrying a row that cannot be selected.
                if (s.index_version.empty() || s.artifact_name.empty()
                    || s.artifact_sha256.empty()) continue;
                m.history.push_back(std::move(s));
            }
        }
        return m;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<IndexRequirement> requirement_for(const nlohmann::json& requirements,
                                                std::string_view consumer) {
    if (!requirements.is_object()) return std::nullopt;
    const auto it = requirements.find(std::string(consumer));
    if (it == requirements.end() || !it->is_object()) return std::nullopt;
    IndexRequirement req;
    req.min = it->value("min", std::string{});
    req.max = it->value("max", std::string{});
    if (req.empty()) return std::nullopt;
    return req;
}

bool satisfies_requirement(std::string_view selfVersion, const IndexRequirement& req) {
    if (!req.min.empty() && version_order::compare(selfVersion, req.min) < 0) return false;
    if (!req.max.empty() && version_order::compare(selfVersion, req.max) >= 0) return false;
    return true;
}

std::vector<IndexSnapshot> snapshots_of(const IndexManifest& manifest) {
    if (!manifest.history.empty()) return manifest.history;
    IndexSnapshot only;
    only.index_version   = manifest.index_version;
    only.generated_at    = manifest.generated_at;
    only.artifact_name   = manifest.artifact_name;
    only.artifact_sha256 = manifest.artifact_sha256;
    only.artifact_size   = manifest.artifact_size;
    only.requirements    = manifest.requirements;
    return {only};
}

namespace detail_ {

std::string describe_requirement_(const IndexSnapshot& s) {
    const auto req = requirement_for(s.requirements, "xlings");
    if (!req) return "no requirement";
    std::string out;
    if (!req->min.empty()) out += ">= " + req->min;
    if (!req->max.empty()) out += (out.empty() ? "" : " ") + std::string("< ") + req->max;
    return out;
}

}

std::expected<SnapshotChoice, std::string> choose_snapshot(
    const IndexManifest& manifest, std::string_view selfVersion, std::string_view pin) {
    const auto snapshots = snapshots_of(manifest);
    if (snapshots.empty()) return std::unexpected("pointer lists no index snapshot");

    const auto available = [&] {
        std::string list;
        for (const auto& s : snapshots) {
            if (!list.empty()) list += ", ";
            list += s.index_version;
        }
        if (manifest.history_truncated) list += ", … (history truncated)";
        return list;
    };

    // "newest": take the head of the list whatever it requires. This is the
    // escape hatch `self update` runs on, and it is what breaks the deadlock a
    // routed-back client would otherwise sit in forever -- an old snapshot's
    // own xlings recipe names an old `latest`, so a client routed there could
    // never see, let alone install, the version that would let it move on.
    if (pin == "newest") {
        SnapshotChoice choice{snapshots.front(), true, {}};
        return choice;
    }

    // Explicit pin: honour it exactly. It bypasses the contract check -- asking
    // for a specific snapshot is a deliberate act, often to reproduce a bug --
    // but never the sha256 check downstream.
    if (!pin.empty() && pin != "latest") {
        for (const auto& s : snapshots) {
            if (s.index_version == pin) {
                SnapshotChoice choice{s, &s == &snapshots.front(), {}};
                if (!choice.isNewest) {
                    choice.reason = std::format("pinned to {}", pin);
                }
                return choice;
            }
        }
        return std::unexpected(std::format(
            "E_INDEX_VERSION_NOT_FOUND: pinned to '{}', which the pointer does "
            "not offer; available: {}", pin, available()));
    }

    // Automatic routing: newest snapshot whose contract this client meets.
    for (std::size_t i = 0; i < snapshots.size(); ++i) {
        const auto& s = snapshots[i];
        const auto req = requirement_for(s.requirements, "xlings");
        if (req && !satisfies_requirement(selfVersion, *req)) continue;
        SnapshotChoice choice{s, i == 0, {}};
        if (i != 0) {
            choice.reason = std::format(
                "{} requires xlings {}, this is {}",
                snapshots.front().index_version,
                detail_::describe_requirement_(snapshots.front()), selfVersion);
        }
        return choice;
    }

    return std::unexpected(std::format(
        "E_INDEX_NO_COMPATIBLE_SNAPSHOT: this xlings is {} and no published "
        "snapshot accepts it (newest {} requires xlings {}); available: {}",
        selfVersion, snapshots.front().index_version,
        detail_::describe_requirement_(snapshots.front()), available()));
}

std::optional<ArtifactSource> artifact_source_from_base(const std::string& rawBase,
                                                       const std::string& key) {
    std::string base = rawBase;
    if (base.empty()) return std::nullopt;
    while (base.size() > 1 && base.ends_with('/')) base.pop_back();

    ArtifactSource src;
    src.base = base;
    src.key  = key;

    std::string pathPart = base;
    if (base.starts_with("file://")) {
        src.localDir = std::filesystem::path(base.substr(7)).lexically_normal();
        pathPart = src.localDir->generic_string();
    } else if (base.find("://") == std::string::npos) {
        src.localDir = std::filesystem::path(base).lexically_normal();
        pathPart = src.localDir->generic_string();
    }

    auto slash = pathPart.find_last_of("/\\");
    src.repoName = slash == std::string::npos ? pathPart : pathPart.substr(slash + 1);
    if (src.repoName.empty()) return std::nullopt;

    if (!src.localDir) {
        auto rest = base.substr(base.find("://") + 3);
        auto firstSlash = rest.find('/');
        auto host = firstSlash == std::string::npos ? rest : rest.substr(0, firstSlash);
        if (host.find("github.com") != std::string::npos ||
            host.find("gitcode.com") != std::string::npos) {
            src.server = base.substr(0, base.find_last_of('/'));  // scheme://host/org
        }
    }
    return src;
}

std::optional<ArtifactSource> artifact_source_for(const IndexRepo& repo) {
    // The first base that DERIVES becomes the source; the rest follow it. A
    // base with no last path segment ("https://example.com/") derives to
    // nothing, and letting that one entry cancel the whole declaration would
    // reintroduce, at a different level, exactly the bug this change removes.
    std::optional<ArtifactSource> src;
    for (const auto& ab : repo.artifactBases) {
        if (!src) { src = artifact_source_from_base(ab.url, repo.name); continue; }
        if (artifact_source_from_base(ab.url, repo.name)) src->altBases.push_back(ab.url);
    }
    return src;
}

std::vector<ProbeEndpoint> probe_endpoints(const IndexRepo* repo) {
    std::vector<ProbeEndpoint> endpoints;
    auto append = [&](std::string region, const std::string& base, const std::string& key) {
        auto source = artifact_source_from_base(base, key);
        if (!source || source->localDir) return;
        for (auto& url : index_pointer_urls(detail_::pointer_file_of_(*source), region, &*source)) {
            if (std::ranges::none_of(endpoints, [&](const ProbeEndpoint& e) { return e.url == url; }))
                endpoints.push_back({region, std::move(url)});
        }
    };
    if (repo) {
        for (auto& base : repo->artifactBases) append(base.region, base.url, repo->name);
    } else {
        const auto override = detail_::resolve_base_();
        if (!override.entries.empty()) {
            for (const auto& entry : override.entries)
                if (!entry.local)
                    endpoints.push_back({"configured", entry.base + "/" + detail_::index_repo_name_() + "-pointers.json"});
            return endpoints;
        }
        // These accessors read configuration only. resource_server(), singular,
        // performs an adaptive probe and is intentionally not called here.
        for (const auto* region : {"GLOBAL", "CN"})
            for (auto& server : Config::resource_servers(region))
                append(region, server + "/" + detail_::index_repo_name_(), "xim");
    }
    return endpoints;
}

const IndexManifest* select_manifest(const std::map<std::string, IndexManifest>& pointers,
                                     std::string_view key, bool soleEntryFallback) {
    if (auto it = pointers.find(std::string(key)); it != pointers.end()) return &it->second;
    if (soleEntryFallback && pointers.size() == 1) return &pointers.begin()->second;
    return nullptr;
}

std::vector<std::string> index_asset_urls(std::string_view filename,
                                          std::string_view mirror,
                                          std::string_view version,
                                          const ArtifactSource* custom) {
    // #377: a per-repo source replaces the official server set entirely.
    // #598: every declared base of that source, in preference order.
    if (custom) {
        std::vector<std::string> tags;
        if (!version.empty()) tags.push_back("v" + std::string(version));
        tags.push_back("latest");   // GitHub rolling fallback; a 404 falls through
        std::vector<std::string> urls;
        auto addBase = [&](const ArtifactSource& s) {
            if (s.forge()) {
                for (auto& tag : tags) {
                    auto u = std::format("{}/{}/releases/download/{}/{}",
                                         s.server, s.repoName, tag, filename);
                    if (std::ranges::find(urls, u) == urls.end()) urls.push_back(u);
                }
                return;
            }
            if (s.localDir) return;  // local: obtain_file consumes a forced BaseOverride
            auto u = s.base + "/" + std::string(filename);
            if (std::ranges::find(urls, u) == urls.end()) urls.push_back(u);
        };
        addBase(*custom);
        for (const auto& alt : custom->altBases)
            if (auto s = artifact_source_from_base(alt, custom->key)) addBase(*s);
        return urls;
    }

    std::vector<std::string> urls;
    auto add = [&](const std::string& u) {
        if (!u.empty() && std::ranges::find(urls, u) == urls.end()) urls.push_back(u);
    };

    auto repo = detail_::index_repo_name_();

    // Release tag(s) to try, in order. GitCode only serves release assets via
    // the VERSIONED tag (`v<version>`); its rolling `latest` tag 404s on the
    // `releases/download/latest/<asset>` path (GitHub serves both). So when we
    // know the version, try `v<version>` first and keep `latest` as a fallback.
    std::vector<std::string> tags;
    if (!version.empty()) tags.push_back("v" + std::string(version));
    if (auto def = detail_::index_tag_(); std::ranges::find(tags, def) == tags.end())
        tags.push_back(def);

    // Selected (latency-probed) server first, then all other candidates.
    auto selected = Config::resource_server(mirror);
    auto buildFor = [&](const std::string& server, const std::string& tag) {
        return std::format("{}/{}/releases/download/{}/{}", server, repo, tag, filename);
    };
    auto addServer = [&](const std::string& server) {
        if (server.empty()) return;
        for (auto& tag : tags) add(buildFor(server, tag));
    };
    addServer(selected);
    // The region's servers, then those of the others: one file by its digest, wherever it comes from, and an
    // index stays reachable where the region's own do not answer or lack it (CN: gitcode -> github; GLOBAL:
    // github -> gitcode).
    for (auto& server : Config::resource_servers_with_cross_region(mirror)) addServer(server);

    // NB: deliberately NO github-proxy expansion (ghfast/ghproxy/kkgithub) for
    // the index. Those proxies are often TCP-reachable but don't actually serve
    // the asset, so a fast-latency-but-dead proxy ranked ahead of github causes
    // a ~30s timeout per dead host (the CN "fetching package index" hang). The
    // index is small; gitcode + github-direct (region-ordered) is enough, and a
    // gitcode 404/miss falls through to github fast.
    return urls;
}

std::vector<std::string> index_pointer_urls(std::string_view filename,
                                            std::string_view mirror,
                                            const ArtifactSource* custom) {
    auto rawFor = [](const std::string& server, const std::string& repo,
                     const std::string& file) -> std::string {
        auto pos = server.find("://");
        std::string rest = pos == std::string::npos ? server : server.substr(pos + 3);
        auto slash = rest.find('/');
        if (slash == std::string::npos) return {};
        std::string host = rest.substr(0, slash);
        std::string org  = rest.substr(slash + 1);
        while (!org.empty() && org.back() == '/') org.pop_back();
        if (host.find("github.com") != std::string::npos)
            return std::format("https://raw.githubusercontent.com/{}/{}/main/{}", org, repo, file);
        if (host.find("gitcode.com") != std::string::npos)
            // Correct raw form is .../<o>/<r>/raw/main/<f> — it serves the RAW
            // bytes (incl .json). The .../main/<f> form (no /raw/) returns the
            // HTML web page. (403s seen while probing were request rate-limiting.)
            return std::format("https://raw.gitcode.com/{}/{}/raw/main/{}", org, repo, file);
        return {};
    };

    // #377: a per-repo source replaces the official mirrors entirely.
    // #598: but it is not one location — it is every base the repo declared,
    // in preference order. Both the org/repo path AND the pointer filename are
    // derived per base: two mirrors need not be published under the same repo
    // name, and asking the second for the first's filename finds nothing.
    if (custom) {
        std::vector<std::string> urls;
        auto addBase = [&](const ArtifactSource& s, const std::string& name) {
            std::string u;
            if (s.forge()) u = rawFor(s.server, s.repoName, name);
            else if (!s.localDir) u = s.base + "/" + name;
            if (!u.empty() && std::ranges::find(urls, u) == urls.end()) urls.push_back(u);
        };
        // The caller's filename names the PREFERRED base's pointer; each
        // alternate answers to its own (see detail_::pointer_file_of_).
        addBase(*custom, std::string(filename));
        for (const auto& alt : custom->altBases)
            if (auto s = artifact_source_from_base(alt, custom->key))
                addBase(*s, detail_::pointer_file_of_(*s));
        return urls;
    }

    auto repo = detail_::index_repo_name_();
    std::vector<std::string> urls;
    auto add = [&](const std::string& u){
        if (!u.empty() && std::ranges::find(urls, u) == urls.end()) urls.push_back(u);
    };
    auto selected = Config::resource_server(mirror);
    const std::string file{filename};
    if (!selected.empty()) add(rawFor(selected, repo, file));
    for (auto& s : Config::resource_servers_with_cross_region(mirror)) add(rawFor(s, repo, file));
    return urls;
}

  // namespace detail_

// Newest published version of `consumer` as the pointer advertises it, or ""
// when the pointer does not say. Requires load_index_pointers() to have run
// for the same source (fetch_index_artifact always does).
std::string client_latest_for(std::string_view consumer, const ArtifactSource* custom) {
    const std::string cacheKey = custom ? custom->base : std::string{};
    const auto& all = detail_::client_latest_cache_();
    const auto base = all.find(cacheKey);
    if (base == all.end()) return {};
    const auto hit = base->second.find(std::string(consumer));
    return hit == base->second.end() ? std::string{} : hit->second;
}

const std::map<std::string, IndexManifest>& load_index_pointers(std::string_view mirror,
                                                                const ArtifactSource* custom) {
    // #377: keyed per base (official = ""), same fetch-once-per-process
    // semantics the old once_flag gave the official pointer.
    static std::mutex mu;
    static std::map<std::string, std::map<std::string, IndexManifest>> cacheByBase;
    static std::set<std::string> fetched;
    std::string cacheKey = custom ? custom->base : std::string{};
    std::scoped_lock lk(mu);
    auto& cache = cacheByBase[cacheKey];
    if (fetched.contains(cacheKey)) return cache;
    fetched.insert(cacheKey);

    std::string filename = custom ? detail_::pointer_file_of_(*custom)
                                  : std::string("xim-index-pointers.json");
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() /
               std::format("xim-index-pointers.{}.{}.json", luban::platform::get_pid(), fetched.size());
    std::error_code ec; fs::remove(tmp, ec);
    detail_::BaseOverride forcedStorage;
    const detail_::BaseOverride* forced = nullptr;
    if (custom) {
        forcedStorage = detail_::base_override_for_(*custom, /*pointerNames=*/true);
        forced = &forcedStorage;
    }
    auto urls = index_pointer_urls(filename, mirror, custom);
    // Count what was actually reachable-as-an-attempt, so the warning below
    // distinguishes "the one place it could look was down" from "every
    // declared base was down" (#598).
    const std::size_t attempts = urls.size() + (forced ? forced->entries.size() : 0);
    auto err = detail_::obtain_file(filename, std::move(urls), tmp, {}, forced);
    if (!err.empty()) {
        // No network at all, not a missing file: remembered for this process
        // and the xlings it starts, so nothing else tries the network again
        // and the failure is said once, by whoever needed the index (design
        // 2026-10-19 §27.4, F25).
        const bool down = err.find("Connection failed") != std::string::npos || err.find("resolve") != std::string::npos
                          || err.find("timed out") != std::string::npos
                          || err.find("did not answer") != std::string::npos || err.find("could not be reached") != std::string::npos
                          || err.find("Network is unreachable") != std::string::npos;
        const auto silent = mirror::adaptive::silent_hosts();
        if (down) xlings::utils::set_env("XLINGS_NET_UNREACHABLE", (silent.empty() ? err : silent).substr(0, 200));
        if (down) log::debug("[index] pointer fetch failed ({} source{} tried): {}", attempts, attempts == 1 ? "" : "s", err);
        else log::warn("[index] pointer fetch failed ({} source{} tried): {}", attempts, attempts == 1 ? "" : "s", err);
        return cache;
    }
    std::string text;
    { std::ifstream in(tmp, std::ios::binary); std::stringstream ss; ss << in.rdbuf(); text = ss.str(); }
    fs::remove(tmp, ec);
    try {
        auto j = nlohmann::json::parse(text);
        if (j.contains("indexes") && j["indexes"].is_object())
            for (auto it = j["indexes"].begin(); it != j["indexes"].end(); ++it)
                if (auto m = parse_index_manifest(it.value().dump())) cache[it.key()] = *m;
        // #476: newest CLIENT version, carried at pointer top level so it is
        // readable no matter which index snapshot this client routes to. That
        // is the half of the deadlock fix a routed-back client depends on: an
        // old snapshot's own xlings recipe names an old `latest`, so without
        // this the client could never learn a newer one exists.
        if (j.contains("client_latest") && j["client_latest"].is_object()) {
            auto& slot = detail_::client_latest_cache_()[cacheKey];
            for (auto it = j["client_latest"].begin(); it != j["client_latest"].end(); ++it)
                if (it.value().is_string()) slot[it.key()] = it.value().get<std::string>();
        }
        // The defects the publisher names for a range of clients (design 2026-12-17 D152): those of
        // this client are said at the end of the command.
        if (j.contains("client_advisories") && j["client_advisories"].is_array()) {
            std::vector<update_notice::Advisory> mine;
            for (const auto& a : j["client_advisories"]) {
                if (!a.is_object() || a.value("client", std::string("xlings")) != "xlings") continue;
                const auto range = a.value("versions", std::string{});
                if (range.empty() || !update_notice::in_range(Info::VERSION, range)) continue;
                mine.push_back({a.value("id", range), a.value("level", std::string("warn")),
                                a.value("summary", std::string{}), a.value("fixed_in", std::string{})});
            }
            if (!mine.empty()) update_notice::advise(std::move(mine));
        }
    } catch (...) { log::warn("[index] pointer parse failed"); }
    return cache;
}

bool fetch_index_artifact(const std::filesystem::path& destIndexDir,
                          std::string& err,
                          std::string_view subName,
                          const ArtifactSource* custom,
                          std::string_view pin,
                          BytesProgress onProgress,
                          IndexFetchFacts* facts) {
    namespace fs = std::filesystem;
    auto mirrorKey = Config::mirror();
    std::string key = custom ? custom->key
                             : (subName.empty() ? std::string("xim") : std::string(subName));

    // Every repo is fetched under its own name now, so there is no "the index"
    // versus "a sub-index" to distinguish -- there is only which one. Saying
    // "sub-index 'xim'" would be worse than saying nothing.
    log::debug("[index] fetching index '{}' (mirror={})...",
               key, mirrorKey.empty() ? "GLOBAL" : mirrorKey);

    auto& pointers = load_index_pointers(mirrorKey, custom);
    const IndexManifest* pm = select_manifest(pointers, key, custom != nullptr);
    if (!pm) {
        err = std::format("no pointer entry for '{}' ({} entries)", key, pointers.size());
        return false;
    }
    const IndexManifest& manifest = *pm;
    if (manifest.format_version != 1) {
        err = std::format("unsupported index manifest format_version {}", manifest.format_version);
        return false;
    }

    // #476: route to the newest snapshot this client's version accepts, or to
    // an explicit pin. On failure the local index tree is left alone -- keeping
    // the last snapshot that worked beats replacing it with a wrong one.
    // XLINGS_INDEX_PIN overrides the per-repo pin: an escape hatch for
    // debugging, and the mechanism `self update` uses to reach a newer client
    // through an index this version would not otherwise route to.
    std::string effectivePin{pin};
    if (const auto* env = xlings::utils::env_cstr("XLINGS_INDEX_PIN"); env && *env) {
        effectivePin = env;
    }
    const auto choice = choose_snapshot(manifest, Info::VERSION, effectivePin);
    if (!choice) { err = choice.error(); return false; }
    const IndexSnapshot& snapshot = choice->snapshot;

    // The snapshot this client would take is the one already here, and the tree is whole: nothing is
    // downloaded, unpacked or swapped (design 2026-12-14 D101). The marker is compared with the
    // snapshot CHOSEN for this client and pin, never with the pointer's head: routing (#476) makes
    // them differ, and a client kept on an older snapshot would otherwise fetch it on every run.
    std::string localVersion;
    {
        std::error_code mec;
        if (auto text = luban::platform::read_file(destIndexDir / ".xlings-index-version"); text) {
            localVersion = *text;
            while (!localVersion.empty() && (localVersion.back() == '\n' || localVersion.back() == '\r'
                                             || localVersion.back() == ' '))
                localVersion.pop_back();
        }
        const char* refetch = xlings::utils::env_cstr("XLINGS_INDEX_REFETCH");
        if (!localVersion.empty() && localVersion == snapshot.index_version
            && fs::is_directory(destIndexDir / "pkgs", mec)
            && fs::is_regular_file(destIndexDir / ".xlings-index-snapshot.json", mec)
            && !(refetch && *refetch)) {
            // What the pointer says of this snapshot now (the mirror it came through, whether the
            // regional pointer is held back) is kept current; the tree itself is not touched.
            nlohmann::json current = {
                {"index_version", snapshot.index_version},
                {"generated_at", snapshot.generated_at},
                {"mirror", mirrorKey.empty() ? std::string("GLOBAL") : std::string(mirrorKey)},
                {"newest", manifest.index_version},
            };
            if (!manifest.frozen_since.empty()) current["frozen_since"] = manifest.frozen_since;
            try {
                luban::platform::write_file_atomic((destIndexDir / ".xlings-index-snapshot.json").string(),
                                                   current.dump(2) + "\n");
            } catch (const std::exception&) {
                // Kept as it was: the facts file is a courtesy, and the tree is current.
            }
            log::debug("[index] '{}' is current ({})", key, snapshot.index_version);
            if (facts) { facts->unchanged = true; facts->from = facts->to = snapshot.index_version; }
            return true;
        }
    }

    // Say it when we step back. A client that silently sits on an older index
    // looks to its user exactly like one on the newest, right up until a
    // package it expects is missing.
    if (!choice->isNewest) {
        log::warn("[index] {}: using {} instead of {}", key,
                  snapshot.index_version, manifest.index_version);
        log::warn("[index]   {}", choice->reason);
        if (auto newer = client_latest_for("xlings", custom);
            !newer.empty() && version_order::compare(newer, Info::VERSION) > 0) {
            log::warn("[index]   upgrade to {}: xlings self update", newer);
            update_notice::offer(newer);
        }
    } else if (auto newer = client_latest_for("xlings", custom);
               !newer.empty() && version_order::compare(newer, Info::VERSION) > 0) {
        // A newer client exists and this one still reads the newest index:
        // said once at the end of the command (#425).
        update_notice::offer(newer);
    }

    std::error_code ec;
    auto tmpRoot = fs::path(destIndexDir.string() + ".artifact." +
                            std::to_string(luban::platform::get_pid()));
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot, ec);
    if (ec) { err = std::format("create temp dir failed: {}", ec.message()); return false; }
    struct Cleanup { fs::path p; ~Cleanup(){ std::error_code e; fs::remove_all(p,e);} } cleanup{tmpRoot};

    // Artifact (sha256-pinned by the manifest); release asset, versioned name.
    auto artifactFile = tmpRoot / snapshot.artifact_name;
    detail_::BaseOverride forcedStorage;
    const detail_::BaseOverride* forced = nullptr;
    if (custom) { forcedStorage = detail_::base_override_for_(*custom); forced = &forcedStorage; }
    // Relabels every progress callback with the index's own name (`key`)
    // rather than the artifact's filename -- that is what a client already
    // reports the sync step under, and a download rendered as a second,
    // differently-labelled entry for the SAME index would look like an
    // unrelated one.
    BytesProgress relabelled = onProgress
        ? BytesProgress([onProgress, key](std::string_view, double total, double now) {
              onProgress(key, total, now);
          })
        : BytesProgress{};
    const auto urls = index_asset_urls(snapshot.artifact_name, mirrorKey, snapshot.index_version, custom);
    if (auto e = detail_::obtain_file(snapshot.artifact_name, urls, artifactFile, snapshot.artifact_sha256, forced,
                    relabelled); !e.empty()) {
        err = std::format("the archive could not be fetched: {}", e);
        // Hosts that gave no answer are not asked a second time.
        const auto silent = [](const std::string& url) { return mirror::adaptive::gave_no_answer(url).has_value(); };
        if (facts) facts->notReceived = urls.empty() || !std::ranges::all_of(urls, silent);
        return false;
    }
    if (facts) {
        std::error_code sizeEc;
        facts->from = localVersion;
        facts->to = snapshot.index_version;
        facts->bytes = static_cast<double>(std::filesystem::file_size(artifactFile, sizeEc));
    }
    // The fetch is complete, and the progress stream says so once. Every
    // chunk's report is conditional on the transfer knowing its size, and a
    // local base copies without reporting at all; a renderer that waits for a
    // finished item would otherwise wait for an event that may never come.
    if (relabelled) {
        std::error_code sizeEc;
        const auto bytes = static_cast<double>(
            std::filesystem::file_size(artifactFile, sizeEc));
        if (!sizeEc) relabelled(key, bytes, bytes);
    }

    // 3. Extract to a staging dir, sanity-check, atomically swap into place.
    auto stage = tmpRoot / "stage";
    auto extracted = extract_archive(artifactFile, stage);
    if (!extracted) { err = std::format("extract index artifact failed: {}", extracted.error()); return false; }
    if (!fs::exists(stage / "pkgs", ec)) {
        err = "extracted index missing pkgs/";
        return false;
    }

    // Record the installed version for diagnostics / future ETag-style checks.
    // This is the version of the snapshot that actually lands, NOT the head of
    // the pointer -- routing (#476) makes those differ, and both readers care:
    // a human debugging "where did my package go" reads this file, and
    // get_repo_head_hash() keys the parsed-index cache on it. Writing the head
    // here would name a tree that is not on disk, and would change on every
    // publish for a client that keeps landing on the same old snapshot --
    // rebuilding that client's cache forever.
    {
        std::ofstream v(stage / ".xlings-index-version", std::ios::binary);
        v << snapshot.index_version;
    }
    // What a "not found" says about this snapshot's age (#751): when it was
    // PUBLISHED, through which mirror, and whether the pointer was held back.
    // The sync time says only when it was fetched; a frozen regional pointer
    // fetched a second ago is still days old.
    {
        nlohmann::json facts = {
            {"index_version", snapshot.index_version},
            {"generated_at", snapshot.generated_at},
            {"mirror", mirrorKey.empty() ? std::string("GLOBAL") : std::string(mirrorKey)},
            {"newest", manifest.index_version},
        };
        if (!manifest.frozen_since.empty()) facts["frozen_since"] = manifest.frozen_since;
        std::ofstream f(stage / ".xlings-index-snapshot.json", std::ios::binary);
        f << facts.dump(2) << "\n";
    }

    auto backup = fs::path(destIndexDir.string() + ".old." +
                           std::to_string(luban::platform::get_pid()));
    fs::remove_all(backup, ec);
    if (fs::exists(destIndexDir, ec)) {
        // Preferred path: a single atomic exchange of the live dir and the staged
        // dir. There is no instant where destIndexDir is missing, so a crash /
        // SIGKILL mid-swap cannot strand the index (which previously degraded the
        // official index to a destructive git clone on the next run — see
        // .agents/docs/2026-06-30-index-artifact-git-regression-analysis.md).
        if (luban::platform::atomic_swap_paths(destIndexDir, stage)) {
            // After the exchange, `stage` now holds the OLD tree — drop it.
            fs::remove_all(stage, ec);
            log::debug("[index] updated from artifact {} ({}){}",
                       snapshot.artifact_name,
                       snapshot.index_version.empty() ? "?" : snapshot.index_version,
                       manifest.frozen_since.empty() ? std::string{}
                           : std::format("; this mirror has held it since {}", manifest.frozen_since));
            return true;
        }
        // Fallback (non-Linux / kernel without renameat2): manual move-aside.
        // Narrow the kill-window by keeping the backup recoverable — a leftover
        // `.old.<pid>` that still holds pkgs/ is restored on the next run by
        // reconcile_index_temps() before any git fallback can fire.
        fs::rename(destIndexDir, backup, ec);
        if (ec) { err = std::format("swap (move old) failed: {}", ec.message()); return false; }
    }
    fs::rename(stage, destIndexDir, ec);
    if (ec) {
        // Roll back to the old tree if the swap-in failed.
        std::error_code e2;
        if (fs::exists(backup, e2)) fs::rename(backup, destIndexDir, e2);
        err = std::format("swap (move new) failed: {}", ec.message());
        return false;
    }
    fs::remove_all(backup, ec);

    // The SNAPSHOT that landed, not the manifest's head. Reporting the head
    // here would print `updated from xim-index-new0003` immediately after
    // "using old0001 instead of new0003" -- and this line is what the release
    // verification runbook greps to decide which artifact a run actually used
    // (reference_index_publish_lag).
    log::debug("[index] updated from artifact {} ({}){}",
               snapshot.artifact_name,
               snapshot.index_version.empty() ? "?" : snapshot.index_version,
               manifest.frozen_since.empty() ? std::string{}
                   : std::format("; this mirror has held it since {}", manifest.frozen_since));
    return true;
}

void reconcile_index_temps(const std::filesystem::path& dataDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(dataDir, ec)) return;

    struct Temp { fs::path path; fs::path base; std::string kind; int pid; };
    std::vector<Temp> temps;
    // Compare against std::default_sentinel (not a second directory_iterator):
    // clang/libc++ only provides operator==(default_sentinel_t), so a two-iterator
    // range-for fails to compile there. Increment with the error_code overload so
    // a bad entry never throws out of this best-effort reconciler.
    for (auto it = fs::directory_iterator(dataDir, ec);
         it != std::default_sentinel; it.increment(ec)) {
        if (ec) break;
        const auto& entry = *it;
        std::error_code dec;
        if (!entry.is_directory(dec)) continue;
        auto name = entry.path().filename().string();
        for (std::string_view kind : {".artifact.", ".old.", ".tmp."}) {
            auto pos = name.rfind(kind);
            if (pos == std::string::npos) continue;
            auto pidStr = name.substr(pos + kind.size());
            int pid = 0;
            auto* begin = pidStr.data();
            auto* end = begin + pidStr.size();
            auto [ptr, errc] = std::from_chars(begin, end, pid);
            if (errc != std::errc{} || ptr != end) break;  // suffix isn't a bare pid
            temps.push_back({entry.path(), dataDir / name.substr(0, pos),
                             std::string(kind), pid});
            break;
        }
    }

    for (auto& t : temps) {
        // Never touch staging owned by an in-flight xlings process.
        if (t.pid > 0 && luban::platform::is_process_alive(t.pid)) continue;

        bool baseUsable   = fs::exists(t.base / "pkgs", ec);
        bool orphanUsable = fs::exists(t.path / "pkgs", ec);

        if (t.kind == ".old." && orphanUsable && !baseUsable) {
            // Interrupted swap: this orphan is the only surviving index copy.
            fs::remove_all(t.base, ec);          // clear an empty / partial base
            fs::rename(t.path, t.base, ec);
            if (!ec)
                log::warn("[index] recovered interrupted index swap: restored {} from {}",
                          t.base.filename().string(), t.path.filename().string());
            continue;
        }
        // Spent staging / leaked temp from a dead process — reclaim the space.
        fs::remove_all(t.path, ec);
    }
}

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::xim {

bool IndexRequirement::empty() const { return min.empty() && max.empty(); }

bool ArtifactSource::forge() const { return !server.empty(); }

} // namespace xlings::xim
