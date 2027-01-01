module xlings.core.xvm.db;

import std;
import xlings.core.xvm.types;
import nlohmann.json;
import luban.platform;
import xlings.core.home_identity;
import xlings.core.semver;
import xlings.core.system;   // program_name_of

namespace xlings::xvm {

std::pair<std::string, std::string> parse_ns_version(const std::string& s) {
    auto pos = s.find(':');
    if (pos == std::string::npos) return {"", s};
    return {s.substr(0, pos), s.substr(pos + 1)};
}

std::string make_ns_version(const std::string& ns, const std::string& ver) {
    if (ns.empty()) return ver;
    return ns + ":" + ver;
}

std::string strip_namespace(const std::string& s) {
    return parse_ns_version(s).second;
}

std::string get_namespace(const std::string& s) {
    return parse_ns_version(s).first;
}

std::string display_coordinate(std::string_view target,
                               std::string_view versionKey) {
    if (versionKey.empty()) return std::string(target);
    const auto [ns, version] = parse_ns_version(std::string(versionKey));
    if (ns.empty()) return std::format("{}@{}", target, version);
    return std::format("{}:{}@{}", ns, target, version);
}

std::string normalized_package(std::string_view package) {
    if (package.starts_with(kDefaultNamespace) && package.size() > kDefaultNamespace.size()
        && package[kDefaultNamespace.size()] == ':')
        package.remove_prefix(kDefaultNamespace.size() + 1);
    return std::string(package);
}

[[nodiscard]] bool InstallCoordinate::empty() const { return package.empty(); }

[[nodiscard]] std::string InstallCoordinate::canonical() const {
    if (ns.empty()) return std::format("{}@{}", package, version);
    return std::format("{}:{}@{}", ns, package, version);
}

[[nodiscard]] std::string InstallCoordinate::install_command() const {
    return std::format("xlings install {}", canonical());
}

[[nodiscard]] std::string InstallCoordinate::store_key() const {
    return ns.empty() ? std::format("{}/{}", package, version) : std::format("{}-x-{}/{}", ns, package, version);
}

[[nodiscard]] bool InstallCoordinate::same_as(const InstallCoordinate& other) const {
    const auto in = [](const std::string& n) { return n.empty() ? kDefaultNamespace : std::string_view(n); };
    return package == other.package && version == other.version && in(ns) == in(other.ns);
}

std::optional<InstallCoordinate> coordinate_from_identity(std::string_view identity) {
    const auto at = identity.rfind('@');
    if (at == std::string_view::npos || at == 0 || at + 1 == identity.size()) return std::nullopt;
    const auto name = identity.substr(0, at);
    const auto colon = name.rfind(':');
    InstallCoordinate out;
    if (colon != std::string_view::npos) out.ns = name.substr(0, colon);
    out.package = colon == std::string_view::npos ? name : name.substr(colon + 1);
    out.version = identity.substr(at + 1);
    return out.package.empty() ? std::nullopt : std::optional(std::move(out));
}

std::optional<InstallCoordinate>
coordinate_from_payload_path(std::string_view payloadPath) {
    // ALLOCATION-FREE until the two components it actually wants.
    //
    // This used to copy the path, split it into a vector<string> -- one heap
    // allocation per component -- and then read three of them. That is fine
    // once and ruinous in a loop: `assemble_inventory` calls it for every
    // version record in the home, and on a real home (1312 packages, 1808
    // records) it was ~15000 allocations that made `xlings info` take 2.4
    // seconds of pure CPU, independent of which package was asked about.
    //
    // The shape being parsed is `.../xpkgs/<store>/<version>[/...]`, and only
    // the two components after the LAST `xpkgs` matter. Scanning right to
    // left over string_views reads exactly those.
    if (payloadPath.empty()) return std::nullopt;

    // Separator-agnostic without rewriting the string.
    const auto is_sep = [](char c) { return c == '/' || c == '\\'; };

    // Component boundaries, right to left, skipping empties (`//`, trailing
    // separator) so the caller's path style does not change the answer.
    const auto prev_component = [&](std::size_t& end) -> std::string_view {
        while (end > 0 && is_sep(payloadPath[end - 1])) --end;
        if (end == 0) return {};
        std::size_t begin = end;
        while (begin > 0 && !is_sep(payloadPath[begin - 1])) --begin;
        auto piece = payloadPath.substr(begin, end - begin);
        end = begin;
        return piece;
    };

    // Walk back collecting components until `xpkgs`. Only the two directly
    // after it are kept; anything deeper is a bindir and is discarded, which
    // is what the old `parts.size() < storeIndex + 3` check expressed.
    std::size_t cursor = payloadPath.size();
    std::string_view store;
    std::string_view version;
    bool found = false;
    for (;;) {
        auto piece = prev_component(cursor);
        if (piece.empty()) break;
        if (piece == "xpkgs") { found = true; break; }
        // Shift: the newest component becomes `store`, the previous `store`
        // becomes `version`. When the loop ends at `xpkgs`, these hold the two
        // that follow it.
        version = store;
        store   = piece;
    }
    if (!found || store.empty() || version.empty()) return std::nullopt;

    InstallCoordinate coord;
    coord.version = std::string(version);
    if (const auto sep = store.find("-x-"); sep != std::string_view::npos) {
        coord.ns      = std::string(store.substr(0, sep));
        coord.package = std::string(store.substr(sep + 3));
    } else {
        coord.package = std::string(store);
    }
    if (coord.package.empty()) return std::nullopt;
    return coord;
}

bool same_store(const std::filesystem::path& a, const std::filesystem::path& b) {
    const auto left = a.parent_path().parent_path(), right = b.parent_path().parent_path();
    if (left.lexically_normal() == right.lexically_normal()) return true;
    std::error_code ec;
    return std::filesystem::equivalent(left, right, ec) && !ec;   // one directory by two names: a home reached through a link
}

void add_version(VersionDB& db, const std::string& target, const std::string& version, const std::string& path, const std::string& type, const std::string& filename, const std::string& alias, const std::string& ns, const std::string& binding) {
    auto& info = db[target];
    if (info.type.empty()) info.type = type;
    if (info.filename.empty() && !filename.empty()) info.filename = filename;

    auto ver_key = make_ns_version(ns, version);
    VData vdata;
    vdata.path = path;
    vdata.kind = type;
    if (type != "group") {
        vdata.sourceName = filename.empty() ? target : filename;
        vdata.destinationName =
            type == "program" ? target : vdata.sourceName;
    }
    if (!alias.empty()) vdata.alias.push_back(alias);
    info.versions[ver_key] = std::move(vdata);

    // Establish bidirectional binding relationship
    if (!binding.empty()) {
        auto at = binding.find('@');
        if (at != std::string::npos) {
            auto peer = binding.substr(0, at);
            auto peer_ver = make_ns_version(ns, binding.substr(at + 1));
            // Bidirectional: peer records target, target records peer
            db[peer].bindings[target][peer_ver] = ver_key;
            db[target].bindings[peer][ver_key] = peer_ver;
        }
    }
}

std::expected<std::string, RemovalError>
resolve_exact_version_key(const VersionDB& db,
                          const std::string& target,
                          const std::string& version) {
    auto it = db.find(target);
    if (it == db.end() || version.empty()) {
        return std::unexpected(RemovalError{
            .kind = RemovalErrorKind::VersionNotFound,
            .target = target,
            .version = version,
            .message = "removal version is missing",
        });
    }

    const auto& versions = it->second.versions;
    if (versions.contains(version)) {
        // An exact hit may still be the owner-less half of a twin pair; the
        // record that carries the registration is the answer either way.
        return representative_version_key(db, target, version);
    }

    // Collect the stored keys this spelling may stand for, collapsed to one
    // per twin set. A namespaced query reaches its own package's record, in
    // either spelling; a bare one is the default index's when it has one.
    const bool namespaced = version.find(':') != std::string::npos;
    std::vector<std::string> matches;
    std::vector<std::string> own;   // of those, the default index's
    for (const auto& [storedVersion, data] : versions) {
        if (!record_answers(version, storedVersion, data)) continue;
        const auto representative =
            representative_version_key(db, target, storedVersion);
        if (std::ranges::find(matches, representative) == matches.end()) {
            matches.push_back(representative);
            if (record_namespace(storedVersion, data) == kDefaultNamespace) own.push_back(representative);
        }
    }
    if (matches.size() == 1) return matches.front();
    if (own.size() == 1) return own.front();
    if (matches.empty()) {
        return std::unexpected(RemovalError{
            .kind = RemovalErrorKind::VersionNotFound,
            .target = target,
            .version = version,
            .message = namespaced
                ? "exact removal version is not registered"
                : "removal version is not registered",
        });
    }
    return std::unexpected(RemovalError{
        .kind = RemovalErrorKind::AmbiguousVersion,
        .target = target,
        .version = version,
        .message = std::format(
            "bare removal version '{}' matches {} stored versions",
            version, matches.size()),
    });
}

std::string record_namespace(std::string_view key, const VData& data) {
    if (const auto colon = key.find(':'); colon != std::string_view::npos) return std::string(key.substr(0, colon));
    if (data.bindingGroup)
        if (auto ns = get_namespace(data.bindingGroup->provider); !ns.empty()) return ns;
    if (const auto place = coordinate_from_payload_path(data.path); place && !place->ns.empty()) return place->ns;
    return std::string(kDefaultNamespace);
}

bool record_answers(std::string_view query, std::string_view key, const VData& data) {
    if (query == key) return true;
    const auto colon = query.find(':');
    const auto bare = colon == std::string_view::npos ? query : query.substr(colon + 1);
    const auto at = key.find(':');
    if (bare != (at == std::string_view::npos ? key : key.substr(at + 1))) return false;
    return colon == std::string_view::npos || query.substr(0, colon) == record_namespace(key, data);
}

bool version_key_matches(std::string_view query, std::string_view stored) {
    if (query == stored) return true;
    const auto [queryNs, queryBare] = parse_ns_version(std::string(query));
    const auto [storedNs, storedBare] = parse_ns_version(std::string(stored));
    if (queryBare != storedBare) return false;
    return queryNs.empty() || storedNs.empty();
}

std::string normalized_payload_path(std::string_view path) {
    std::string out{path};
    std::ranges::replace(out, '\\', '/');
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

bool payload_path_covers(std::string_view root, std::string_view candidate) {
    if (root.empty() || candidate.empty()) return false;
    if (candidate == root) return true;
    return candidate.size() > root.size()
        && candidate.starts_with(root)
        && candidate[root.size()] == '/';
}

std::vector<std::string> twin_version_keys(const VersionDB& db,
                                           const std::string& target,
                                           const std::string& key) {
    std::vector<std::string> twins;
    const auto it = db.find(target);
    if (it == db.end()) return twins;
    const auto keyIt = it->second.versions.find(key);
    if (keyIt == it->second.versions.end()) return twins;
    const auto bare = strip_namespace(key);
    const auto path = normalized_payload_path(keyIt->second.path);
    for (const auto& [stored, data] : it->second.versions) {
        if (stored == key) {
            twins.push_back(stored);
            continue;
        }
        if (strip_namespace(stored) != bare) continue;
        // Same payload is the evidence; an empty path is no evidence at all.
        if (path.empty()
            || normalized_payload_path(data.path) != path) {
            continue;
        }
        twins.push_back(stored);
    }
    return twins;
}

std::string representative_version_key(const VersionDB& db,
                                       const std::string& target,
                                       const std::string& key) {
    const auto twins = twin_version_keys(db, target, key);
    if (twins.size() <= 1) return key;
    const auto& versions = db.at(target).versions;
    for (const auto& twin : twins) {
        if (versions.at(twin).bindingGroup) return twin;
    }
    // No owner on either side: the same answer whichever twin was asked
    // about, or two readers of one pair would disagree. Map order puts the
    // bare spelling first, which is the default index's canonical one.
    return twins.front();
}

std::optional<std::string> registered_namespace_for(
        const VersionDB& db,
        const std::string& provider,
        const std::string& providerVersion,
        const std::string& primaryTarget,
        const std::string& payloadPath) {
    if (provider.empty() || providerVersion.empty()) return std::nullopt;
    for (const auto& [_, info] : db) {
        for (const auto& [key, data] : info.versions) {
            if (!data.bindingGroup) continue;
            if (data.bindingGroup->provider != provider
                || data.bindingGroup->providerVersion != providerVersion) {
                continue;
            }
            return get_namespace(key);
        }
    }
    const auto it = db.find(primaryTarget);
    if (it == db.end()) return std::nullopt;
    const auto root = normalized_payload_path(payloadPath);
    for (const auto& [key, data] : it->second.versions) {
        if (data.bindingGroup) continue;
        if (strip_namespace(key) != providerVersion) continue;
        if (!payload_path_covers(root, normalized_payload_path(data.path))) {
            continue;
        }
        return get_namespace(key);
    }
    return std::nullopt;
}

std::vector<TwinMerge> plan_twin_merges(const VersionDB& db) {
    std::vector<TwinMerge> merges;
    for (const auto& [target, info] : db) {
        std::set<std::string> visited;
        for (const auto& [key, _] : info.versions) {
            if (visited.contains(key)) continue;
            const auto twins = twin_version_keys(db, target, key);
            for (const auto& twin : twins) visited.insert(twin);
            if (twins.size() <= 1) continue;
            const auto winner = representative_version_key(db, target, key);
            for (const auto& twin : twins) {
                if (twin == winner) continue;
                merges.push_back({
                    .target = target,
                    .winner = winner,
                    .loser = twin,
                });
            }
        }
    }
    return merges;
}

std::size_t apply_twin_merge_to_workspace(Workspace& active,
                                          WorkspaceInstalled& installed,
                                          const TwinMerge& merge) {
    std::size_t changed = 0;
    if (auto it = active.find(merge.target);
        it != active.end() && it->second == merge.loser) {
        it->second = merge.winner;
        ++changed;
    }
    if (auto it = installed.find(merge.target); it != installed.end()) {
        auto& versions = it->second;
        if (std::ranges::find(versions, merge.loser) != versions.end()) {
            std::erase(versions, merge.loser);
            if (std::ranges::find(versions, merge.winner) == versions.end()) {
                versions.push_back(merge.winner);
            }
            ++changed;
        }
    }
    return changed;
}

void apply_twin_merge_to_db(VersionDB& db, const TwinMerge& merge) {
    auto it = db.find(merge.target);
    if (it == db.end()) return;
    it->second.versions.erase(merge.loser);
    // Legacy edges are keyed by exact version on both ends; an edge that
    // names the loser on either end would dangle.
    for (auto& [sourceTarget, info] : db) {
        for (auto bindingIt = info.bindings.begin();
             bindingIt != info.bindings.end();) {
            const auto& peerTarget = bindingIt->first;
            std::erase_if(
                bindingIt->second,
                [&](const auto& edge) {
                    const auto& [sourceVersion, peerVersion] = edge;
                    return (sourceTarget == merge.target
                            && sourceVersion == merge.loser)
                        || (peerTarget == merge.target
                            && peerVersion == merge.loser);
                });
            if (bindingIt->second.empty()) {
                bindingIt = info.bindings.erase(bindingIt);
            } else {
                ++bindingIt;
            }
        }
    }
}

std::expected<std::string, RemovalError>
remove_version(VersionDB& db,
               const std::string& target,
               const std::string& version) {
    auto exactVersionResult =
        resolve_exact_version_key(db, target, version);
    if (!exactVersionResult) {
        return std::unexpected(std::move(exactVersionResult.error()));
    }
    const auto& exactVersion = *exactVersionResult;

    auto it = db.find(target);
    auto& vers = it->second.versions;

    std::vector<std::pair<std::string, std::string>> edges;
    for (const auto& [peerTarget, versions] : it->second.bindings) {
        if (auto edgeIt = versions.find(exactVersion);
            edgeIt != versions.end()) {
            edges.emplace_back(peerTarget, edgeIt->second);
        }
    }

    for (const auto& [peerTarget, peerVersion] : edges) {
        auto peerIt = db.find(peerTarget);
        const auto reciprocal =
            peerIt != db.end()
            && peerIt->second.versions.contains(peerVersion)
            && peerIt->second.bindings.contains(target)
            && peerIt->second.bindings.at(target).contains(peerVersion)
            && peerIt->second.bindings.at(target).at(peerVersion)
                == exactVersion;
        if (!reciprocal) {
            return std::unexpected(RemovalError{
                .kind = RemovalErrorKind::AsymmetricEdge,
                .target = target,
                .version = exactVersion,
                .peerTarget = peerTarget,
                .peerVersion = peerVersion,
                .message = "removal binding edge is not reciprocal",
            });
        }
    }

    for (const auto& [peerTarget, peerInfo] : db) {
        auto incomingIt = peerInfo.bindings.find(target);
        if (incomingIt == peerInfo.bindings.end()) continue;
        for (const auto& [peerVersion, targetVersion] : incomingIt->second) {
            if (targetVersion != exactVersion) continue;
            const auto reciprocal =
                peerInfo.versions.contains(peerVersion)
                && it->second.bindings.contains(peerTarget)
                && it->second.bindings.at(peerTarget).contains(exactVersion)
                && it->second.bindings.at(peerTarget).at(exactVersion)
                    == peerVersion;
            if (!reciprocal) {
                return std::unexpected(RemovalError{
                    .kind = RemovalErrorKind::AsymmetricEdge,
                    .target = target,
                    .version = exactVersion,
                    .peerTarget = peerTarget,
                    .peerVersion = peerVersion,
                    .message = "incoming removal binding edge is not reciprocal",
                });
            }
        }
    }

    for (const auto& [peerTarget, peerVersion] : edges) {
        auto bindingIt = it->second.bindings.find(peerTarget);
        bindingIt->second.erase(exactVersion);
        if (bindingIt->second.empty()) {
            it->second.bindings.erase(bindingIt);
        }

        auto peerIt = db.find(peerTarget);
        if (peerIt == db.end()) continue;
        auto reverseIt = peerIt->second.bindings.find(target);
        if (reverseIt == peerIt->second.bindings.end()) continue;
        reverseIt->second.erase(peerVersion);
        if (reverseIt->second.empty()) {
            peerIt->second.bindings.erase(reverseIt);
        }
    }

    vers.erase(exactVersion);
    if (vers.empty() && it->second.bindings.empty()) db.erase(it);
    return exactVersion;
}

bool version_key_greater(const std::string& lhs, const std::string& rhs) {
    const auto split = [](const std::string& s) {
        std::vector<std::string> parts;
        std::istringstream iss(s);
        std::string part;
        while (std::getline(iss, part, '.')) parts.push_back(part);
        return parts;
    };
    const auto pa = split(std::string(platforms::bare(strip_namespace(lhs))));
    const auto pb = split(std::string(platforms::bare(strip_namespace(rhs))));
    for (std::size_t i = 0; i < std::min(pa.size(), pb.size()); ++i) {
        int na = 0, nb = 0;
        std::from_chars(pa[i].data(), pa[i].data() + pa[i].size(), na);
        std::from_chars(pb[i].data(), pb[i].data() + pb[i].size(), nb);
        if (na != nb) return na > nb;
    }
    if (pa.size() != pb.size()) return pa.size() > pb.size();
    return lhs < rhs;
}

namespace {

// The version among `keys`, all of one package's namespace, that `asked` names by prefix or by constraint; empty when
// none does. An exact key is the caller's.
std::string best_of_(const std::vector<std::string>& keys, const std::string& asked) {
    // A constraint (design 2026-12-15 D116: `^16`, `~16.1`, `>=16 <17`, `1.2.*`): the highest version that
    // meets it, by the grammar a recipe's `deps` and `install <package>@<constraint>` use.
    if (asked.find_first_of("^~<>* ") != std::string::npos) {
        std::vector<std::string> bare;
        std::map<std::string, std::string> keyOf;
        for (const auto& key : keys)
            if (const auto version = strip_namespace(key); keyOf.try_emplace(version, key).second) bare.push_back(version);
        const auto best = semver::select_best(bare, asked);
        return best.empty() ? std::string{} : keyOf[best];
    }
    const auto split = [](const std::string& s) {
        std::vector<std::string> parts;
        std::istringstream iss(s);
        std::string part;
        while (std::getline(iss, part, '.')) parts.push_back(part);
        return parts;
    };
    const auto wanted = split(asked);
    std::vector<std::string> candidates;
    for (const auto& key : keys) {
        const auto parts = split(strip_namespace(key));
        if (parts.size() >= wanted.size() && std::ranges::equal(wanted, parts | std::views::take(wanted.size())))
            candidates.push_back(key);
    }
    // One order for every pick (version_key_greater): two keys whose numbers
    // tie are told apart by their spelling, never by where they stood.
    return candidates.empty() ? std::string{} : *std::ranges::min_element(candidates, version_key_greater);
}

// What `prefix` names among the versions of several packages, each key with its package's namespace (none: the
// default index's). A request with a namespace is that package's. One without is the default index's, and another
// package's when that has no match and one alone has (D245); `several` then names those of more.
std::string match_among_(const std::vector<std::string>& keys, const std::string& prefix,
                         std::vector<std::string>* several) {
    std::map<std::string, std::vector<std::string>> byNamespace;
    for (const auto& key : keys) {
        const auto ns = get_namespace(key);
        byNamespace[ns == kDefaultNamespace ? std::string{} : ns].push_back(key);
    }
    const auto [asked_ns, asked] = parse_ns_version(prefix);
    const auto among = [&](const std::string& ns) {
        const auto at = byNamespace.find(ns);
        return at == byNamespace.end() ? std::string{} : best_of_(at->second, asked);
    };
    if (!asked_ns.empty()) return among(asked_ns == kDefaultNamespace ? std::string{} : asked_ns);
    if (auto own = among({}); !own.empty()) return own;
    std::vector<std::string> found;
    for (const auto& [ns, _] : byNamespace)
        if (auto chosen = among(ns); !chosen.empty()) found.push_back(std::move(chosen));
    if (found.size() == 1) return found.front();
    if (several) *several = std::move(found);
    return {};
}

// The keys registered under `flavor` ("" : under none), each by the version it qualifies, with its package's namespace
// (`16.1.0-musl` as `16.1.0`; a bare key another index's package was recorded under, as `<ns>:16.1.0`).
std::map<std::string, std::string> keys_of_flavor_(const std::map<std::string, VData>& versions,
                                                   const std::string& flavor) {
    std::map<std::string, std::string> out;
    const auto suffix = "-" + flavor;
    for (const auto& [key, data] : versions) {
        if (data.flavor != flavor) continue;
        auto qualified = flavor.empty() || !key.ends_with(suffix) ? key : key.substr(0, key.size() - suffix.size());
        if (const auto ns = record_namespace(key, data); ns != kDefaultNamespace)
            qualified = make_ns_version(ns, strip_namespace(qualified));
        out.emplace(std::move(qualified), key);
    }
    return out;
}

// THE FLAVOR RULE (xpkg §7.2, libxpkg 0.0.79). A request that ends in a
// recorded flavor (`16.1-musl`) selects among that flavor's versions; one with
// none selects among the unflavored versions, and among the flavored ones only
// when none of those matches -- the one flavor that matches, or nothing, with
// `several` the keys of every flavor that does. `pick` answers one set of keys,
// and names its own several when it cannot choose.
template <typename Pick>
std::string by_flavor_(const std::map<std::string, VData>& versions, const std::string& request,
                       Pick pick, std::vector<std::string>* several) {
    std::set<std::string> flavors;
    for (const auto& [_, data] : versions)
        if (!data.flavor.empty()) flavors.insert(data.flavor);
    std::vector<std::string> undecided;
    auto answer = [&](const std::string& flavor, const std::string& asked) {
        const auto keys = keys_of_flavor_(versions, flavor);
        std::vector<std::string> spelled, tied;
        for (const auto& [qualified, _] : keys) spelled.push_back(qualified);
        const auto chosen = pick(spelled, asked, &tied);
        for (const auto& qualified : tied) undecided.push_back(keys.at(qualified));
        return chosen.empty() ? std::string{} : keys.at(chosen);
    };
    const auto left_open = [&] {
        if (several) *several = undecided;
        return std::string{};
    };
    // The longest flavor the request ends in: `aarch64-musl` before `musl`.
    std::string named;
    for (const auto& flavor : flavors)
        if (flavor.size() > named.size() && request.size() > flavor.size() + 1
            && request.ends_with("-" + flavor))
            named = flavor;
    if (!named.empty()) {
        auto chosen = answer(named, request.substr(0, request.size() - named.size() - 1));
        return chosen.empty() ? left_open() : chosen;
    }
    if (auto plain = answer({}, request); !plain.empty()) return plain;
    if (!undecided.empty()) return left_open();
    std::vector<std::string> found;
    for (const auto& flavor : flavors)
        if (auto chosen = answer(flavor, request); !chosen.empty()) found.push_back(chosen);
    if (found.size() == 1 && undecided.empty()) return found.front();
    undecided.insert(undecided.end(), found.begin(), found.end());
    return left_open();
}

// THE PLATFORM RULE (xpkg §4.10). A key names the platform of its release (`23.1.3+openkal`); one that names none is of
// the machine's own. A request that names a platform selects among that one's versions. One that names none is answered
// by the first platform of `order` that has an answer, and by any other after them; without an order -- a key that is
// looked up, and no request -- the machine's own come first.
template <typename Pick>
std::string by_platform_(const std::map<std::string, VData>& versions, const std::string& request, std::span<const std::string> order,
                         Pick pick, std::vector<std::string>* several) {
    const auto platform_of = [](const std::string& key) { return platforms::split(strip_namespace(key)).platform; };
    const auto asked = platforms::split(strip_namespace(request));
    const bool others = std::ranges::any_of(versions, [&](const auto& one) { return platforms::foreign(platform_of(one.first)); });
    const auto plain = make_ns_version(get_namespace(request), asked.version);
    if (!others) return platforms::foreign(asked.platform) ? std::string{} : by_flavor_(versions, plain, pick, several);

    struct Platform { std::map<std::string, VData> versions; std::map<std::string, std::string> keys; };
    std::map<std::string, Platform> of;
    for (const auto& [key, data] : versions) {
        auto& one = of[platforms::named(platform_of(key))];
        const auto bare = make_ns_version(get_namespace(key), std::string(platforms::bare(strip_namespace(key))));
        one.versions.emplace(bare, data);
        one.keys.emplace(bare, key);
    }
    std::vector<std::string> wanted;
    if (!asked.platform.empty()) {
        wanted = {platforms::named(asked.platform)};
    } else {
        wanted.assign(order.begin(), order.end());
        wanted.push_back(platforms::own());
        for (const auto& [name, _] : of) wanted.push_back(name);
    }
    for (const auto& name : wanted) {
        const auto at = of.find(name);
        if (at == of.end()) continue;
        std::vector<std::string> undecided;
        const auto chosen = at->second.versions.contains(plain) ? plain : by_flavor_(at->second.versions, plain, pick, &undecided);
        if (!chosen.empty()) return at->second.keys.at(chosen);
        if (undecided.empty()) continue;
        if (several) for (const auto& key : undecided) several->push_back(at->second.keys.at(key));
        return {};
    }
    return {};
}

// The highest version of the default index's package, one side-loaded for it (`local:`) included, before another
// index's: what `latest` names, and what serves in place of a version that was taken away -- which one version always
// does, so this chooses where a request would be asked back.
std::string highest_(const std::vector<std::string>& keys, const std::string&, std::vector<std::string>*) {
    std::vector<std::string> own;
    for (const auto& key : keys)
        if (const auto ns = get_namespace(key); ns.empty() || ns == kDefaultNamespace || ns == "local") own.push_back(key);
    const auto& among = own.empty() ? keys : own;
    return among.empty() ? std::string{} : *std::ranges::min_element(among, version_key_greater);
}

} // namespace

std::string pick_highest_version(const std::map<std::string, VData>& versions, std::span<const std::string> order) {
    return by_platform_(versions, "latest", order, highest_, nullptr);
}

std::string match_version(const VersionDB& db,
                          const std::string& target,
                          const std::string& prefix, std::span<const std::string> order) {
    auto it = db.find(target);
    if (it == db.end()) return {};

    auto& versions = it->second.versions;

    // Exact match first -- resolved to the record that carries the
    // registration, in case the exact key is the owner-less half of a twin
    // pair. `use perl@5.44.0` used to land on that half and quietly leave the
    // release's binding group behind.
    // A request that names no platform is no key where its platforms have an order.
    if (versions.contains(prefix) && (order.empty() || !platforms::split(strip_namespace(prefix)).platform.empty())) {
        return representative_version_key(db, target, prefix);
    }
    // A platform and no version is the newest of that platform.
    const bool any = !prefix.empty() && platforms::bare(strip_namespace(prefix)).empty();
    const auto chosen = any ? by_platform_(versions, platforms::with("latest", platforms::word(prefix)), order, highest_, nullptr) : by_platform_(versions, prefix, order, match_among_, nullptr);
    return chosen.empty() ? std::string{} : representative_version_key(db, target, chosen);
}

std::vector<std::string> versions_matching(const VersionDB& db, const std::string& target,
                                           const std::string& request, std::span<const std::string> order) {
    auto it = db.find(target);
    if (it == db.end() || (order.empty() && it->second.versions.contains(request))) return {};
    std::vector<std::string> several;
    const auto chosen = request == "latest" ? by_platform_(it->second.versions, request, order, highest_, &several)
                                            : by_platform_(it->second.versions, request, order, match_among_, &several);
    return chosen.empty() ? several : std::vector<std::string>{};
}

std::string shown_version(const std::map<std::string, VData>& versions, const std::string& key) {
    const auto at = versions.find(key);
    if (at == versions.end() || at->second.flavor.empty()) return key;
    const auto bare = strip_namespace(key);
    const bool alone = std::ranges::none_of(versions, [&](const auto& other) {
        return other.first != key && strip_namespace(other.first) == bare;
    });
    return alone ? bare : key;
}

bool names_a_version(const std::string& declared) {
    const auto bare = std::string(platforms::bare(strip_namespace(declared)));
    return !bare.empty() && !semver::parse_range(bare);
}

bool declaration_selects(const VersionDB& db, const std::string& target, const std::string& declared, const std::string& version,
                         std::span<const std::string> order) {
    // `version` as a person typed it is the key it stands for.
    const auto key = has_version(db, target, version) ? version : match_version(db, target, version, order);
    const auto of = platforms::split(strip_namespace(key.empty() ? version : key)).platform;
    const auto stated = platforms::split(strip_namespace(declared));
    // A declaration that states the platform admits no other one's release; one that states none admits each.
    if (!stated.platform.empty() && platforms::named(stated.platform) != platforms::named(of)) return false;
    if (declared == version || names_a_version(declared)) return true;
    const auto chosen = match_version(db, target, make_ns_version(get_namespace(declared), platforms::with(stated.version, platforms::named(of))), order);
    return !chosen.empty() && (chosen == version || chosen == key);
}

std::string get_active_version(const Workspace& workspace,
                               const std::string& target) {
    auto it = workspace.find(target);
    return it != workspace.end() ? it->second : std::string{};
}

bool has_target(const VersionDB& db, const std::string& target) {
    return db.contains(target);
}

bool has_version(const VersionDB& db,
                 const std::string& target,
                 const std::string& version) {
    auto it = db.find(target);
    if (it == db.end()) return false;
    return it->second.versions.contains(version);
}

std::vector<std::string> get_all_versions(const VersionDB& db,
                                          const std::string& target) {
    std::vector<std::string> result;
    auto it = db.find(target);
    if (it == db.end()) return result;
    for (auto& [ver, _] : it->second.versions) {
        result.push_back(ver);
    }
    return result;
}

const VData* get_vdata(const VersionDB& db,
                       const std::string& target,
                       const std::string& version) {
    auto it = db.find(target);
    if (it == db.end()) return nullptr;
    auto vit = it->second.versions.find(version);
    if (vit == it->second.versions.end()) return nullptr;
    return &vit->second;
}

const VInfo* get_vinfo(const VersionDB& db, const std::string& target) {
    auto it = db.find(target);
    if (it == db.end()) return nullptr;
    return &it->second;
}

std::string get_binding(const VersionDB& db,
                        const std::string& target,
                        const std::string& binding_name,
                        const std::string& version) {
    auto it = db.find(target);
    if (it == db.end()) return {};
    auto bit = it->second.bindings.find(binding_name);
    if (bit == it->second.bindings.end()) return {};
    auto vit = bit->second.find(version);
    if (vit == bit->second.end()) return {};
    return vit->second;
}

std::string normalize_subos_paths(const std::string& text,
                                  const std::string& xlings_home,
                                  const std::string& active_subos_dir) {
    if (active_subos_dir.empty() || text.empty()) return text;

    static constexpr std::string_view kPosix = "/subos/";
    static constexpr std::string_view kWin   = "\\subos\\";

    auto is_sep = [](char c) { return c == '/' || c == '\\'; };
    // Where a path token can start: whitespace, plus the punctuation that
    // glues a path onto a flag (`--sysroot=`, `PATH=a:b`, quotes).
    auto is_boundary = [](char c) {
        return c == ' ' || c == '\t' || c == '=' || c == ':' || c == ';'
            || c == ',' || c == '"' || c == '\'';
    };
    auto is_alpha = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    };
    auto path_equal = [](std::string_view a, std::string_view b) {
        // Windows compares paths case-insensitively and treats / and \ alike.
        if (luban::platform::on_windows()) {
            if (a.size() != b.size()) return false;
            auto fold = [](char c) -> char {
                if (c == '\\') return '/';
                if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
                return c;
            };
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (fold(a[i]) != fold(b[i])) return false;
            }
            return true;
        } else {
            return a == b;
        }
    };

    std::string out;
    out.reserve(text.size());
    std::size_t cursor = 0;

    while (cursor < text.size()) {
        auto p1 = text.find(kPosix, cursor);
        auto p2 = text.find(kWin, cursor);
        auto hit = std::min(p1, p2);   // npos is max, so min() picks the real one
        if (hit == std::string::npos) break;

        // Widen left to the start of the path token.
        std::size_t start = hit;
        while (start > cursor && !is_boundary(text[start - 1])) --start;
        // ':' is a boundary (PATH=a:b), which would cut the drive letter off
        // `--sysroot=C:\Users\...`: the prefix becomes `\Users\u\.xlings` and
        // the replacement splices a second drive spec onto the surviving `C:`.
        // Step back over a drive letter that is itself token-initial.
        if (start >= cursor + 2 && text[start - 1] == ':'
            && is_alpha(text[start - 2])
            && (start < cursor + 3 || is_boundary(text[start - 3]))) {
            start -= 2;
        }
        // A flag can sit flush against the path with no boundary between them
        // (`-B/h/.xlings/subos/a`), and the walk above happily swallows it.
        // Skip forward to where the path actually begins -- a separator, or a
        // drive letter -- so the replacement never eats the flag.
        const bool drive =
            start + 1 < hit && is_alpha(text[start]) && text[start + 1] == ':';
        if (!drive) {
            while (start < hit && !is_sep(text[start])) {
                if (start + 1 < hit && is_alpha(text[start])
                    && text[start + 1] == ':') {
                    break;   // `-BC:\...`
                }
                ++start;
            }
        }
        std::string_view prefix(text.data() + start, hit - start);

        // Right: the subos NAME segment only. Everything after it (`/usr/
        // include`, …) is the caller's business and is preserved.
        std::size_t nameStart = hit + kPosix.size();
        std::size_t nameEnd = nameStart;
        while (nameEnd < text.size()
               && !is_sep(text[nameEnd]) && !is_boundary(text[nameEnd])) {
            ++nameEnd;
        }

        const bool ours =
            path_equal(prefix, xlings_home)
            || (prefix.size() >= 7
                && path_equal(prefix.substr(prefix.size() - 7), ".xlings"));

        // THE NEAREST HOME WINS (#624). A path that continues past this
        // `subos/<name>/` into a home nested there is that inner home's path,
        // not a SubOS path of the outer one: an xlings home placed under
        // another home's SubOS had its package script paths joined to its own
        // `subos/default/`. Asked only of a segment that would otherwise be
        // rewritten, one directory per component of what follows it, and the
        // DEEPEST home found owns the path. Positions are indexes into `text`,
        // so the text's own separators are never normalised.
        if (ours && nameEnd > nameStart) {
            std::size_t tokenEnd = nameEnd;
            while (tokenEnd < text.size() && !is_boundary(text[tokenEnd])) ++tokenEnd;
            std::size_t innerEnd = std::string::npos;
            for (std::size_t q = nameEnd; q <= tokenEnd; ++q) {
                if (q < tokenEnd && !is_sep(text[q])) continue;
                if (q == nameEnd) continue;
                if (home_identity::is_home(std::filesystem::path(text.substr(start, q - start))))
                    innerEnd = q;
            }
            if (innerEnd != std::string::npos) {
                // The inner home's own `subos/<name>` directly after it follows
                // the same rule as any other: re-rooted when that home is this
                // one (or a project's `.xlings`), kept otherwise.
                const std::string_view innerPrefix(text.data() + start, innerEnd - start);
                const bool innerOurs = path_equal(innerPrefix, xlings_home)
                    || (innerPrefix.size() >= 7
                        && path_equal(innerPrefix.substr(innerPrefix.size() - 7), ".xlings"));
                const bool subosNext = text.compare(innerEnd, kPosix.size(), kPosix) == 0
                    || text.compare(innerEnd, kWin.size(), kWin) == 0;
                std::size_t innerNameEnd = innerEnd + kPosix.size();
                while (innerNameEnd < tokenEnd && !is_sep(text[innerNameEnd])) ++innerNameEnd;
                if (innerOurs && subosNext && innerNameEnd > innerEnd + kPosix.size()) {
                    out.append(text, cursor, start - cursor);
                    out.append(active_subos_dir);
                    cursor = innerNameEnd;
                } else {
                    out.append(text, cursor, tokenEnd - cursor);
                    cursor = tokenEnd;
                }
                continue;
            }
        }

        if (!ours || nameEnd == nameStart) {
            out.append(text, cursor, nameEnd - cursor);   // passthrough
        } else {
            out.append(text, cursor, start - cursor);
            out.append(active_subos_dir);
        }
        cursor = nameEnd;
    }
    out.append(text, cursor, std::string::npos);
    return out;
}

std::string pin_subos_paths(const std::string& text,
                            const std::string& xlings_home) {
    return normalize_subos_paths(text, xlings_home,
                                 std::string(kSubosPlaceholder));
}

std::optional<std::string> vanishing_xlings_reference(std::string_view text) {
    constexpr std::string_view kPrefix = "${XLINGS_";
    std::size_t pos = 0;
    while ((pos = text.find(kPrefix, pos)) != std::string_view::npos) {
        auto close = text.find('}', pos + kPrefix.size());
        if (close == std::string_view::npos) break;  // unterminated; not ours to judge
        auto name = std::string(
            text.substr(pos + 2, close - (pos + 2)));   // strip "${" and "}"
        const char* value = std::getenv(name.c_str());
        if (value == nullptr || *value == '\0') return name;
        pos = close + 1;
    }
    return std::nullopt;
}

std::string expand_subos_placeholder(const std::string& text,
                                     const std::string& subos_dir) {
    if (subos_dir.empty() || text.empty()) return text;
    std::string result = text;
    std::size_t pos = 0;
    while ((pos = result.find(kSubosPlaceholder, pos)) != std::string::npos) {
        result.replace(pos, kSubosPlaceholder.size(), subos_dir);
        pos += subos_dir.size();
    }
    return result;
}

std::string expand_path(const std::string& path, const std::string& xlings_home) {
    std::string result = path;
    const std::string placeholder = "${XLINGS_HOME}";
    std::size_t pos = 0;
    while ((pos = result.find(placeholder, pos)) != std::string::npos) {
        result.replace(pos, placeholder.size(), xlings_home);
        pos += xlings_home.size();
    }
    return result;
}

nlohmann::json vdata_to_json(const VData& vdata) {
    nlohmann::json j;
    j["path"] = vdata.path;
    if (!vdata.sourceHome.empty()) {
        j["layer"] = vdata.layerMetadata.empty() ? nlohmann::json::object()
                                                : nlohmann::json::parse(vdata.layerMetadata);
        j["layer"]["home"] = vdata.sourceHome;
        j["layer"]["scope"] = vdata.sourceScope;
        j["layer"].erase("record");
        j["layer"].erase("configured");
        if (!vdata.sourceRecord.empty()) j["layer"]["record"] = vdata.sourceRecord;
        if (vdata.sourceConfigured) j["layer"]["configured"] = true;
    }
    if (!vdata.kind.empty()) j["kind"] = vdata.kind;
    if (!vdata.sourceName.empty()) j["sourceName"] = vdata.sourceName;
    if (!vdata.destinationName.empty())
        j["destinationName"] = vdata.destinationName;
    if (!vdata.fileSrc.empty()) j["fileSrc"] = vdata.fileSrc;
    if (!vdata.fileDst.empty()) j["fileDst"] = vdata.fileDst;
    if (!vdata.includedir.empty()) j["includedir"] = vdata.includedir;
    if (!vdata.libdir.empty()) j["libdir"] = vdata.libdir;
    if (!vdata.alias.empty()) {
        j["alias"] = vdata.alias;
    }
    if (!vdata.file.empty()) j["file"] = vdata.file;
    if (!vdata.format.empty()) j["format"] = vdata.format;
    if (!vdata.runner.empty()) j["runner"] = vdata.runner;
    if (!vdata.flavor.empty()) j["flavor"] = vdata.flavor;
    if (!vdata.runs.empty()) {
        auto runs = nlohmann::json::object();
        for (const auto& [format, command] : vdata.runs)
            runs[format] = {{"program", command.program}, {"command", command.command}};
        j["runs"] = std::move(runs);
    }
    if (!vdata.envs.empty()) {
        nlohmann::json envs_j = nlohmann::json::object();
        for (auto it = vdata.envs.begin(); it != vdata.envs.end(); ++it) {
            envs_j[it->first] = it->second;
        }
        j["envs"] = envs_j;
    }
    if (vdata.bindingGroup) {
        j["bindingGroup"] = {
            {"provider", vdata.bindingGroup->provider},
            {"version", vdata.bindingGroup->providerVersion},
            {"group", vdata.bindingGroup->group},
            {"rootTarget", vdata.bindingGroup->rootTarget},
            {"rootVersion", vdata.bindingGroup->rootVersion},
        };
    }
    if (vdata.bindingMembersDeclared || !vdata.bindingMembers.empty()) {
        nlohmann::json members = nlohmann::json::object();
        for (const auto& [target, version] : vdata.bindingMembers) {
            members[target] = version;
        }
        j["bindingMembers"] = std::move(members);
    }
    if (vdata.bindingHeadersDeclared || !vdata.bindingHeaders.empty()) {
        nlohmann::json headers = nlohmann::json::array();
        for (const auto& header : vdata.bindingHeaders) {
            headers.push_back({
                {"sourceDir", header.sourceDir},
                {"destinationPrefix", header.destinationPrefix},
            });
        }
        j["bindingHeaders"] = std::move(headers);
    }
    if (!vdata.bindingIntegrityIssues.empty()) {
        nlohmann::json issues = nlohmann::json::array();
        for (const auto& issue : vdata.bindingIntegrityIssues) {
            issues.push_back({
                {"code", issue.code},
                {"path", issue.path},
            });
        }
        j["bindingIntegrityIssues"] = std::move(issues);
    }
    // Preserved originals win over the reconstructed view.
    //
    // For a field we could not read, the parsed model holds at best a subset
    // -- the members that happened to be well-formed, a group with the
    // unreadable keys blanked. Writing that back is the silent rewrite this
    // whole mechanism exists to stop, so the original text is restored last
    // and overwrites whatever the blocks above produced for that key.
    for (const auto& [field, text] : vdata.bindingUnreadable) {
        try {
            j[field] = nlohmann::json::parse(text);
        } catch (const std::exception&) {
            // Unreachable in practice: the text came from dump(). If it ever
            // is, keeping the reconstructed value beats dropping the field.
        }
    }
    return j;
}

VData vdata_from_json(const nlohmann::json& j) {
    VData vdata;
    const auto recordIssue =
        [&vdata](std::string code, std::string path) {
            const auto duplicate = std::ranges::any_of(
                vdata.bindingIntegrityIssues,
                [&](const BindingIntegrityIssue& issue) {
                    return issue.code == code && issue.path == path;
                });
            if (duplicate) return;
            vdata.bindingIntegrityIssues.push_back({
                .code = std::move(code),
                .path = std::move(path),
            });
        };
    const auto pointerToken = [](std::string_view token) {
        std::string escaped;
        escaped.reserve(token.size());
        for (char ch : token) {
            if (ch == '~') {
                escaped += "~0";
            } else if (ch == '/') {
                escaped += "~1";
            } else {
                escaped += ch;
            }
        }
        return escaped;
    };

    if (auto layer = j.find("layer"); layer != j.end()) {
        if (layer->is_object() && layer->contains("home") && (*layer)["home"].is_string() &&
            layer->contains("scope") && (*layer)["scope"].is_string() &&
            !(*layer)["home"].get<std::string>().empty() && !(*layer)["scope"].get<std::string>().empty()) {
            vdata.sourceHome = (*layer)["home"].get<std::string>();
            vdata.sourceScope = (*layer)["scope"].get<std::string>();
            if (const auto mark = layer->find("record"); mark != layer->end() && mark->is_string())
                vdata.sourceRecord = mark->get<std::string>();
            if (const auto own = layer->find("configured"); own != layer->end() && own->is_boolean())
                vdata.sourceConfigured = own->get<bool>();
            vdata.layerMetadata = layer->dump();
        } else {
            recordIssue("invalid-layer-provenance", "/layer");
            vdata.bindingUnreadable["layer"] = layer->dump();
        }
    }
    if (j.contains("path") && j["path"].is_string())
        vdata.path = j["path"].get<std::string>();
    if (j.contains("kind") && j["kind"].is_string())
        vdata.kind = j["kind"].get<std::string>();
    if (j.contains("sourceName") && j["sourceName"].is_string())
        vdata.sourceName = j["sourceName"].get<std::string>();
    if (j.contains("destinationName") && j["destinationName"].is_string())
        vdata.destinationName = j["destinationName"].get<std::string>();
    if (j.contains("fileSrc") && j["fileSrc"].is_string())
        vdata.fileSrc = j["fileSrc"].get<std::string>();
    if (j.contains("fileDst") && j["fileDst"].is_string())
        vdata.fileDst = j["fileDst"].get<std::string>();
    if (j.contains("includedir") && j["includedir"].is_string())
        vdata.includedir = j["includedir"].get<std::string>();
    if (j.contains("libdir") && j["libdir"].is_string())
        vdata.libdir = j["libdir"].get<std::string>();
    if (j.contains("alias") && j["alias"].is_array()) {
        for (auto& a : j["alias"]) {
            if (a.is_string()) vdata.alias.push_back(a.get<std::string>());
        }
    }
    for (const auto& [field, destination] : {std::pair<const char*, std::string*>{"file", &vdata.file},
                                              {"format", &vdata.format}, {"runner", &vdata.runner},
                                              {"flavor", &vdata.flavor}})
        if (j.contains(field) && j[field].is_string()) *destination = j[field].get<std::string>();
    if (j.contains("runs") && j["runs"].is_object()) {
        for (auto it = j["runs"].begin(); it != j["runs"].end(); ++it) {
            const auto& value = it.value();
            if (!value.is_object() || !value.contains("program") || !value["program"].is_string()
                || !value.contains("command") || !value["command"].is_array())
                continue;
            RunsCommand command{.program = value["program"].get<std::string>()};
            for (const auto& word : value["command"])
                if (word.is_string()) command.command.push_back(word.get<std::string>());
            vdata.runs.emplace(it.key(), std::move(command));
        }
    }
    if (j.contains("envs") && j["envs"].is_object()) {
        auto& envs = j["envs"];
        for (auto it = envs.begin(); it != envs.end(); ++it) {
            if (it.value().is_string())
                vdata.envs[it.key()] = it.value().get<std::string>();
        }
    }
    if (j.contains("bindingIntegrityIssues")) {
        if (!j["bindingIntegrityIssues"].is_array()) {
            recordIssue(
                "binding-integrity-issues-not-array",
                "/bindingIntegrityIssues");
        } else {
            std::size_t index = 0;
            for (const auto& issueJson : j["bindingIntegrityIssues"]) {
                const auto issuePath =
                    "/bindingIntegrityIssues/" + std::to_string(index++);
                if (!issueJson.is_object()) {
                    recordIssue(
                        "binding-integrity-issue-not-object",
                        issuePath);
                    continue;
                }

                const auto validCode =
                    issueJson.contains("code")
                    && issueJson["code"].is_string()
                    && !issueJson["code"].get_ref<
                        const std::string&>().empty();
                const auto validPath =
                    issueJson.contains("path")
                    && issueJson["path"].is_string()
                    && !issueJson["path"].get_ref<
                        const std::string&>().empty();
                if (!validCode) {
                    recordIssue(
                        "binding-integrity-issue-field-invalid",
                        issuePath + "/code");
                }
                if (!validPath) {
                    recordIssue(
                        "binding-integrity-issue-field-invalid",
                        issuePath + "/path");
                }
                if (validCode && validPath) {
                    recordIssue(
                        issueJson["code"].get<std::string>(),
                        issueJson["path"].get<std::string>());
                }
            }
        }
    }
    if (j.contains("bindingGroup")) {
        if (!j["bindingGroup"].is_object()) {
            recordIssue(
                "binding-group-not-object", "/bindingGroup");
        } else {
            const auto& group = j["bindingGroup"];
            BindingGroupRef ref;
            const auto parseGroupField =
                [&](std::string_view name, std::string& destination) {
                    const auto key = std::string(name);
                    if (group.contains(key)
                        && group[key].is_string()
                        && !group[key].get_ref<
                            const std::string&>().empty()) {
                        destination = group[key].get<std::string>();
                    } else {
                        recordIssue(
                            "binding-group-field-invalid",
                            "/bindingGroup/" + key);
                    }
                };
            parseGroupField("provider", ref.provider);
            parseGroupField("version", ref.providerVersion);
            parseGroupField("group", ref.group);
            parseGroupField("rootTarget", ref.rootTarget);
            parseGroupField("rootVersion", ref.rootVersion);
            vdata.bindingGroup = std::move(ref);
        }
    }
    if (j.contains("bindingMembers")) {
        vdata.bindingMembersDeclared = true;
        if (!j["bindingMembers"].is_object()) {
            recordIssue(
                "binding-members-not-object", "/bindingMembers");
        } else {
            const auto& members = j["bindingMembers"];
            for (auto it = members.begin(); it != members.end(); ++it) {
                const auto validTarget = !it.key().empty();
                if (!validTarget) {
                    recordIssue(
                        "binding-member-target-empty",
                        "/bindingMembers/");
                }
                if (!it.value().is_string()) {
                    recordIssue(
                        "binding-member-version-not-string",
                        "/bindingMembers/" + pointerToken(it.key()));
                } else if (it.value().get_ref<
                               const std::string&>().empty()) {
                    recordIssue(
                        "binding-member-version-empty",
                        "/bindingMembers/" + pointerToken(it.key()));
                } else if (validTarget) {
                    vdata.bindingMembers[it.key()] =
                        it.value().get<std::string>();
                }
            }
        }
    }
    if (j.contains("bindingHeaders")) {
        vdata.bindingHeadersDeclared = true;
        if (!j["bindingHeaders"].is_array()) {
            recordIssue(
                "binding-headers-not-array", "/bindingHeaders");
        } else {
            std::size_t index = 0;
            for (const auto& headerJson : j["bindingHeaders"]) {
                const auto headerPath =
                    "/bindingHeaders/" + std::to_string(index++);
                if (!headerJson.is_object()) {
                    recordIssue("binding-header-not-object", headerPath);
                    continue;
                }
                if (!headerJson.contains("sourceDir")
                    || !headerJson["sourceDir"].is_string()) {
                    recordIssue(
                        "binding-header-source-dir-not-string",
                        headerPath + "/sourceDir");
                    continue;
                }
                if (headerJson["sourceDir"].get_ref<
                        const std::string&>().empty()) {
                    recordIssue(
                        "binding-header-source-dir-empty",
                        headerPath + "/sourceDir");
                    continue;
                }
                if (headerJson.contains("destinationPrefix")
                    && !headerJson["destinationPrefix"].is_string()) {
                    recordIssue(
                        "binding-header-destination-prefix-not-string",
                        headerPath + "/destinationPrefix");
                    continue;
                }

                HeaderAsset header{
                    .sourceDir =
                        headerJson["sourceDir"].get<std::string>(),
                };
                if (headerJson.contains("destinationPrefix")) {
                    header.destinationPrefix =
                        headerJson["destinationPrefix"].get<std::string>();
                }
                vdata.bindingHeaders.push_back(std::move(header));
            }
        }
    }
    if ((j.contains("bindingMembers") || j.contains("bindingHeaders"))
        && !vdata.bindingGroup) {
        recordIssue("binding-group-missing", "/bindingGroup");
    }

    // Keep the original text of every binding field we could not fully read.
    //
    // Without this the next save rewrites the entry from the parsed model and
    // whatever did not fit is gone -- the marker survives, the data does not.
    // That is why `--reset-metadata` could not be offered before: there was
    // nothing left to reset from, and the destruction had already happened
    // silently on the first save after the corruption.
    //
    // Whole-field granularity: a field with one bad member is re-emitted
    // entire, because a partial re-emission is exactly the lossy rewrite this
    // is here to prevent.
    for (const auto& issue : vdata.bindingIntegrityIssues) {
        static constexpr std::string_view fields[] = {
            "bindingGroup", "bindingMembers",
            "bindingHeaders", "bindingIntegrityIssues",
        };
        for (const auto field : fields) {
            const auto prefix = "/" + std::string(field);
            if (!issue.path.starts_with(prefix)) continue;
            // `binding-group-missing` names a field that is not there; there
            // is nothing to preserve and nothing was lost.
            const auto key = std::string(field);
            if (!j.contains(key)) break;
            vdata.bindingUnreadable.emplace(key, j[key].dump());
            break;
        }
    }
    return vdata;
}

nlohmann::json vinfo_to_json(const VInfo& info) {
    nlohmann::json j;
    if (!info.type.empty()) j["type"] = info.type;
    if (!info.filename.empty()) j["filename"] = info.filename;

    nlohmann::json vers = nlohmann::json::object();
    for (auto it = info.versions.begin(); it != info.versions.end(); ++it) {
        vers[it->first] = vdata_to_json(it->second);
    }
    j["versions"] = vers;

    if (!info.bindings.empty()) {
        nlohmann::json binds = nlohmann::json::object();
        for (auto it = info.bindings.begin(); it != info.bindings.end(); ++it) {
            nlohmann::json vermap_j = nlohmann::json::object();
            for (auto vit = it->second.begin(); vit != it->second.end(); ++vit) {
                vermap_j[vit->first] = vit->second;
            }
            binds[it->first] = vermap_j;
        }
        j["bindings"] = binds;
    }

    return j;
}

VInfo vinfo_from_json(const nlohmann::json& j) {
    VInfo info;
    if (j.contains("type") && j["type"].is_string())
        info.type = j["type"].get<std::string>();
    if (j.contains("filename") && j["filename"].is_string())
        info.filename = j["filename"].get<std::string>();
    if (j.contains("versions") && j["versions"].is_object()) {
        auto& vers = j["versions"];
        for (auto it = vers.begin(); it != vers.end(); ++it) {
            info.versions[it.key()] = vdata_from_json(it.value());
        }
    }
    if (j.contains("bindings") && j["bindings"].is_object()) {
        auto& binds = j["bindings"];
        for (auto it = binds.begin(); it != binds.end(); ++it) {
            if (it.value().is_object()) {
                std::map<std::string, std::string> vermap;
                for (auto vit = it.value().begin(); vit != it.value().end(); ++vit) {
                    if (vit.value().is_string())
                        vermap[vit.key()] = vit.value().get<std::string>();
                }
                info.bindings[it.key()] = std::move(vermap);
            }
        }
    }
    return info;
}

nlohmann::json versions_to_json(const VersionDB& db) {
    nlohmann::json j = nlohmann::json::object();
    for (auto it = db.begin(); it != db.end(); ++it) {
        j[it->first] = vinfo_to_json(it->second);
    }
    return j;
}

VersionDB empty_version_db() {
    VersionDB result;
    return result;
}

VersionDB versions_from_json(const nlohmann::json& j) {
    VersionDB db;
    if (!j.is_object()) return db;
    for (auto it = j.begin(); it != j.end(); ++it) {
        db[it.key()] = vinfo_from_json(it.value());
    }
    return db;
}

namespace {

constexpr std::string_view kHomeMarker = "${XLINGS_HOME}";

// `<store>/<version>` and the rest of a path beneath a store, read from its shape: the two
// components after the last `data/xpkgs`.
struct StorePlace {
    std::string store;    // xim-x-gcc, or a primary index's bare name
    std::string version;
    std::string rest;     // beneath the payload root, generic; empty for the root
};

std::optional<StorePlace> store_place_(std::string_view text) {
    const auto generic = std::filesystem::path(std::string(text)).lexically_normal().generic_string();
    const auto at = generic.rfind("/data/xpkgs/");
    if (at == std::string::npos) return std::nullopt;
    std::string_view tail(generic);
    tail.remove_prefix(at + std::string_view("/data/xpkgs/").size());
    const auto first = tail.find('/');
    if (first == std::string_view::npos || first == 0) return std::nullopt;
    StorePlace place;
    place.store = std::string(tail.substr(0, first));
    tail.remove_prefix(first + 1);
    const auto second = tail.find('/');
    place.version = std::string(tail.substr(0, second));
    if (second != std::string_view::npos) place.rest = std::string(tail.substr(second + 1));
    while (!place.rest.empty() && place.rest.back() == '/') place.rest.pop_back();
    if (place.version.empty() || place.version == "." || place.version == "..") return std::nullopt;
    return place;
}

std::string home_prefix_(const std::string& home) {
    return std::filesystem::path(home).lexically_normal().generic_string() + "/data/xpkgs/";
}

// A path of this home's store, by its place there.
std::optional<StorePlace> home_place_(const std::string& path, const std::string& home) {
    if (path.empty() || home.empty()) return std::nullopt;
    const auto generic = std::filesystem::path(path).lexically_normal().generic_string();
    if (!generic.starts_with(home_prefix_(home))) return std::nullopt;
    return store_place_(generic);
}

std::string package_of_store_(std::string_view store) {
    if (const auto sep = store.find("-x-"); sep != std::string_view::npos)
        return std::string(store.substr(0, sep)) + ":" + std::string(store.substr(sep + 3));
    return std::string(store);
}

nlohmann::json identity_(const StorePlace& place) {
    return {{"package", package_of_store_(place.store)}, {"version", place.version}, {"store", "home"}};
}

std::string store_of_package_(std::string_view package) {
    if (const auto colon = package.find(':'); colon != std::string_view::npos)
        return std::string(package.substr(0, colon)) + "-x-" + std::string(package.substr(colon + 1));
    return std::string(package);
}

std::string join_(std::string_view base, const StorePlace& place) {
    std::string out(base);
    out += place.store;
    out += '/';
    out += place.version;
    if (!place.rest.empty()) { out += '/'; out += place.rest; }
    return out;
}

// A directory field as this home reads it: the marker expanded, another home's store re-rooted here.
std::string read_place_(const std::string& path, const std::string& home, bool borrowed) {
    if (path.empty() || home.empty()) return path;
    if (path.starts_with(kHomeMarker)) return expand_path(path, home);
    if (borrowed || home_place_(path, home)) return path;
    // A store this machine has (a project's own, beside the home's) is read where it is; another
    // home's, gone from here, is the same identity in this home's store.
    if (std::error_code ec; std::filesystem::exists(path, ec)) return path;
    if (auto place = store_place_(path)) return join_(home_prefix_(home), *place);
    return path;
}

}  // namespace

nlohmann::json versions_to_record(const VersionDB& db, const std::string& home) {
    auto j = versions_to_json(db);
    for (const auto& [target, info] : db) {
        auto& versions = j[target]["versions"];
        for (const auto& [version, data] : info.versions) {
            if (!data.sourceHome.empty()) continue;
            auto& entry = versions[version];
            if (auto place = home_place_(data.path, home)) {
                entry["payload"] = identity_(*place);
                if (!place->rest.empty()) entry["dir"] = place->rest;
                else entry.erase("dir");
                // Derived from the identity at every write, for the clients before this one.
                entry["path"] = join_(home_prefix_(home), *place);
            }
            // Said by reading it, never kept: a record put right by hand is read as right.
            if (auto issues = entry.find("bindingIntegrityIssues"); issues != entry.end() && issues->is_array()) {
                auto kept = nlohmann::json::array();
                for (const auto& issue : *issues)
                    if (!issue.is_object() || !issue.contains("code") || issue["code"] != "payload-identity-unreadable")
                        kept.push_back(issue);
                if (kept.empty()) entry.erase("bindingIntegrityIssues");
                else entry["bindingIntegrityIssues"] = std::move(kept);
            }
        }
    }
    return j;
}

VersionDB versions_from_record(const nlohmann::json& j, const std::string& home) {
    VersionDB db;
    if (!j.is_object()) return db;
    for (auto it = j.begin(); it != j.end(); ++it) {
        auto info = vinfo_from_json(it.value());
        const auto* versions = it.value().is_object() && it.value().contains("versions")
                                   ? &it.value()["versions"] : nullptr;
        for (auto& [version, data] : info.versions) {
            const nlohmann::json* entry = versions && versions->contains(version) ? &(*versions)[version] : nullptr;
            const bool borrowed = !data.sourceHome.empty();
            if (entry && entry->is_object() && entry->contains("payload") && !borrowed) {
                const auto& payload = (*entry)["payload"];
                const bool readable = payload.is_object() && payload.contains("store") && payload["store"] == "home"
                    && payload.contains("package") && payload["package"].is_string()
                    && !payload["package"].get_ref<const std::string&>().empty()
                    && payload.contains("version") && payload["version"].is_string()
                    && !payload["version"].get_ref<const std::string&>().empty()
                    && (!entry->contains("dir") || (*entry)["dir"].is_string());
                if (readable) {
                    StorePlace place{store_of_package_(payload["package"].get<std::string>()),
                                     payload["version"].get<std::string>(),
                                     entry->value("dir", std::string())};
                    data.path = home.empty() ? join_(std::string(kHomeMarker) + "/data/xpkgs/", place)
                                             : join_(home_prefix_(home), place);
                } else {
                    // Its text is kept and written back; doctor names it with its fix.
                    data.path.clear();
                    data.bindingUnreadable["payload"] = payload.dump();
                    if (entry->contains("dir")) data.bindingUnreadable["dir"] = (*entry)["dir"].dump();
                    data.bindingIntegrityIssues.push_back({.code = "payload-identity-unreadable", .path = "/payload"});
                }
            } else {
                data.path = read_place_(data.path, home, borrowed);
            }
            data.includedir = read_place_(data.includedir, home, borrowed);
            data.libdir = read_place_(data.libdir, home, borrowed);
        }
        db[it.key()] = std::move(info);
    }
    return db;
}

namespace {

// Each registration that names a payload of this home's store by its path alone, with the place of it.
template <class Json, class Seen>
void each_named_by_path_(Json& versions, const std::string& home, const Seen& seen) {
    if (!versions.is_object()) return;
    for (auto it = versions.begin(); it != versions.end(); ++it) {
        auto& info = it.value();
        if (!info.is_object() || !info.contains("versions") || !info["versions"].is_object()) continue;
        auto& entries = info["versions"];
        for (auto e = entries.begin(); e != entries.end(); ++e) {
            auto& entry = e.value();
            if (!entry.is_object() || entry.contains("payload") || entry.contains("layer")) continue;
            const auto path = entry.find("path");
            if (path == entry.end() || !path->is_string()) continue;
            if (const auto place = home_place_(expand_path(path->template get<std::string>(), home), home); place && !seen(entry, *place)) return;
        }
    }
}

}  // namespace

bool record_names_paths(const nlohmann::json& versions, const std::string& home) {
    bool found = false;
    each_named_by_path_(versions, home, [&](const auto&, const auto&) { return !(found = true); });
    return found;
}

nlohmann::json name_payloads(nlohmann::json versions, const std::string& home) {
    each_named_by_path_(versions, home, [&](nlohmann::json& entry, const StorePlace& place) {
        entry["payload"] = identity_(place);
        if (!place.rest.empty()) entry["dir"] = place.rest;
        entry["path"] = join_(home_prefix_(home), place);
        return true;
    });
    return versions;
}

nlohmann::json program_index_to_json(const VersionDB& db) {
    nlohmann::json j = nlohmann::json::object();
    for (auto it = db.begin(); it != db.end(); ++it) {
        // Same rule as home_knows_program's slow path: an entry with no
        // versions does not make the home "know" the program.
        if (it->second.versions.empty()) continue;
        // The program's name, because the shim file's name is what PATH
        // dispatches on and the DB key may differ from it (VInfo::filename);
        // home lookup falls back to that same comparison.
        std::string program;
        if (!it->second.filename.empty()) program = program_name_of(it->second.filename);
        j[it->first] = program;
    }
    return j;
}

nlohmann::json program_index_of(const nlohmann::json& versions) {
    auto index = nlohmann::json::object();
    for (auto it = versions.begin(); it != versions.end(); ++it) {
        const auto name = it->value("filename", std::string{});
        index[it.key()] = name.empty() ? std::string{} : program_name_of(name);
    }
    return index;
}

Workspace workspace_from_json(const nlohmann::json& j, std::span<const std::string> order) {
    Workspace ws;
    if (!j.is_object()) return ws;
    std::map<std::string, std::string> declarer;   // command -> the package that declares it
    for (auto it = j.begin(); it != j.end(); ++it) {
        auto resolved = resolve_platform_workspace_value_(it.value(), order);
        if (!resolved) continue;
        // A package of another index is declared as "index:name"; the workspace names the program, and its
        // version names the index (`fixture:1.0.0`, as the registration is kept) -- design 2026-12-15 D115.
        const auto package = normalized_package(it.key());
        const auto colon = it.key().find(':');
        const auto command = colon == std::string::npos ? it.key() : it.key().substr(colon + 1);
        const auto value = colon == std::string::npos || resolved->empty() ? *resolved
                                                                           : it.key().substr(0, colon + 1) + *resolved;
        // Two packages with a command of one name are both declared, and neither is what the name selects: the
        // selection chooses between them, as where no version is declared (design 2026-12-27 §9.2, §9.3).
        const auto [at, first] = declarer.try_emplace(command, package);
        ws[command] = first || at->second == package ? value : std::string{};
    }
    return ws;
}

std::map<std::string, std::string> declared_packages(const nlohmann::json& j, std::span<const std::string> order) {
    std::map<std::string, std::string> out;
    if (!j.is_object()) return out;
    for (auto it = j.begin(); it != j.end(); ++it)
        if (auto resolved = resolve_platform_workspace_value_(it.value(), order)) out[normalized_package(it.key())] = std::move(*resolved);
    return out;
}

nlohmann::json workspace_to_json(const Workspace& ws) {
    nlohmann::json j = nlohmann::json::object();
    for (auto it = ws.begin(); it != ws.end(); ++it) {
        j[it->first] = it->second;
    }
    return j;
}

std::map<std::string, std::map<std::string, std::string>>
subos_host_facts_from_json(const nlohmann::json& doc) {
    std::map<std::string, std::map<std::string, std::string>> out;
    auto it = doc.find("host_facts");
    if (it == doc.end() || !it->is_object()) return out;
    for (auto e = it->begin(); e != it->end(); ++e) {
        if (e.key().empty() || !e->is_object()) continue;
        std::map<std::string, std::string> facts;
        bool readable = true;
        for (auto f = e->begin(); f != e->end() && readable; ++f) {
            readable = f->is_string();
            if (readable) facts.emplace(f.key(), f->get<std::string>());
        }
        if (readable && !facts.empty()) out.emplace(e.key(), std::move(facts));
    }
    return out;
}

std::map<std::string, std::string> subos_aliases_from_json(const nlohmann::json& doc) {
    std::map<std::string, std::string> out;
    auto it = doc.find("aliases");
    if (it == doc.end() || !it->is_object()) return out;
    for (auto entry = it->begin(); entry != it->end(); ++entry)
        if (entry->is_string() && !entry->get<std::string>().empty()) out[entry.key()] = entry->get<std::string>();
    return out;
}

std::map<std::string, int> configured_from_json(const nlohmann::json& doc) {
    std::map<std::string, int> out;
    auto it = doc.find("configured");
    if (it == doc.end() || !it->is_object()) return out;
    for (auto e = it->begin(); e != it->end(); ++e) {
        if (e.key().empty() || !e->is_number_integer()) continue;
        const auto revision = e->get<long long>();
        if (revision < 0 || revision > std::numeric_limits<int>::max()) continue;
        out.emplace(e.key(), static_cast<int>(revision));
    }
    return out;
}

SubosWorkspace subos_workspace_from_json(const nlohmann::json& j) {
    SubosWorkspace sws;
    if (!j.is_object()) return sws;

    // An active version is an installed version -- on read as well as on
    // write.
    //
    // subos_workspace_to_json has always normalised `installed[]` to contain
    // `active` ("write-time invariant: an active version is implicitly
    // installed"), but the parser did not apply the same rule, so a record
    // saying "this subos is on 1.0.0" parsed as "this subos has installed
    // nothing". That was invisible while `use` opted a subos in silently;
    // once `use` requires the version to be installed here (2026.7.31.3), it
    // would refuse the very version the file says is active -- on every home
    // written by a pre-0.4.19 client, and on every hand-written
    // platform-conditional entry. Applying the invariant on both sides makes
    // the round trip a fixed point.
    //
    // A lambda rather than a namespace-scope helper on purpose: GCC 16 ICEs
    // when the first instantiation of a std container over a module-attached
    // type is required from namespace scope, and the crash leaves a truncated
    // BMI that reports itself as "Bad file data" in unrelated translation
    // units.
    auto set_active = [&sws](const std::string& key, std::string active) {
        if (active.empty()) return;
        auto& installed = sws.installed[key];
        if (std::find(installed.begin(), installed.end(), active)
                == installed.end()) {
            installed.push_back(active);
        }
        sws.active[key] = std::move(active);
    };

    for (auto it = j.begin(); it != j.end(); ++it) {
        const auto& key = it.key();
        const auto& value = it.value();

        if (value.is_string()) {
            // Legacy form: bare version string.
            set_active(key, value.get<std::string>());
            continue;
        }

        if (!value.is_object()) continue;

        // Form (2): C2 object form
        bool hasActive = value.contains("active");
        bool hasInstalled = value.contains("installed");
        if (hasActive || hasInstalled) {
            if (hasInstalled && value.at("installed").is_array()) {
                std::vector<std::string> installed;
                for (auto& v : value.at("installed")) {
                    if (v.is_string()) installed.push_back(v.get<std::string>());
                }
                if (!installed.empty()) sws.installed[key] = std::move(installed);
            }
            if (hasActive && value.at("active").is_string()) {
                set_active(key, value.at("active").get<std::string>());
            }
            continue;
        }

        // Form (3): platform-conditional fallback. Reuses the project-style
        // resolver — subos files don't normally carry this shape, but
        // honoring it here means a hand-edited subos file with platform
        // branches behaves the same way the project manifest would.
        if (auto resolved = resolve_platform_workspace_value_(value)) {
            set_active(key, *resolved);
        }
    }

    return sws;
}

nlohmann::json subos_workspace_to_json(const SubosWorkspace& sws) {
    nlohmann::json j = nlohmann::json::object();

    // Union of all target keys present in either map
    std::set<std::string> keys;
    for (auto& [k, _] : sws.active) keys.insert(k);
    for (auto& [k, _] : sws.installed) keys.insert(k);

    for (const auto& key : keys) {
        std::string active;
        if (auto it = sws.active.find(key); it != sws.active.end()) {
            active = it->second;
        }

        std::vector<std::string> installed;
        if (auto it = sws.installed.find(key); it != sws.installed.end()) {
            installed = it->second;
        }
        if (!active.empty() &&
            std::find(installed.begin(), installed.end(), active) == installed.end()) {
            installed.push_back(active);
        }
        std::sort(installed.begin(), installed.end());

        nlohmann::json entry = nlohmann::json::object();
        if (!active.empty()) entry["active"] = active;
        if (!installed.empty()) {
            entry["installed"] = nlohmann::json::array();
            for (auto& v : installed) entry["installed"].push_back(v);
        }
        j[key] = std::move(entry);
    }

    return j;
}

}
