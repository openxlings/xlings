module xlings.core.xim.catalog;

import std;
import mcpplibs.xpkg;
import xlings.core.config;
import xlings.core.log;
import xlings.core.notice;
import xlings.core.xim.payload;
import xlings.core.xim.index;
import xlings.core.xim.repo;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.compatibility;
import xlings.core.semver;
import xlings.core.platforms;
import mcpplibs.xpkg.platform;
import luban.platform.target;
import luban.platform;
import nlohmann.json;

namespace xlings::xim {

std::string canonical_package_name(std::string_view namespaceName, std::string_view name) {
    if (namespaceName.empty()) return std::string(name);
    return std::string(namespaceName) + ":" + std::string(name);
}

std::string package_store_name(std::string_view namespaceName, std::string_view name) {
    if (namespaceName.empty()) return std::string(name);
    return std::string(namespaceName) + "-x-" + std::string(name);
}

std::string package_scope_label(PackageScope scope) {
    return scope == PackageScope::Project ? "project" : "global";
}

std::string format_ambiguous_candidates(std::string_view target,
                                        std::span<const PackageMatch> matches,
                                        std::span<const std::string> removable) {
    std::string msg = std::format("package '{}' is ambiguous, candidates:\n", target);
    for (std::size_t i = 0; i < matches.size(); ++i) {
        auto& match = matches[i];
        msg += std::format(
            "{}. {}@{}   from {} repo '{}'\n",
            i + 1,
            match.canonicalName,
            match.version,
            package_scope_label(match.scope),
            match.repoName);
    }
    // Each line a command that picks THAT candidate: the overlay's copy of a
    // name an index also has is `local:<name>` (#747 -- two identical lines
    // offered no choice at all). One package that two indexes publish has one
    // coordinate: no spelling picks between them, the set of indexes does
    // (design 2026-12-27 §9.4).
    std::vector<std::string> coordinates;
    for (const auto& match : matches)
        coordinates.push_back(std::format("{}@{}",
            match.repoName == "local" ? "local:" + match.name : match.canonicalName, match.version));
    const auto single = [&](const std::string& c) { return std::ranges::count(coordinates, c) == 1; };
    std::string choices;
    for (const auto& c : coordinates)
        if (single(c)) choices += std::format("  xlings install {}\n", c);
    if (!choices.empty()) msg += "\nuse one of:\n" + choices;
    if (std::ranges::all_of(coordinates, single)) return msg;
    msg += "\nmore than one of these indexes publishes the same package, and its name cannot tell them "
           "apart: keep one\n";
    for (const auto& repo : removable) msg += std::format("  xlings config --rm-index-repo {}\n", repo);
    return msg;
}

std::string format_ambiguous_dependency(std::string_view spec,
                                        std::string_view declarer,
                                        std::span<const PackageMatch> matches,
                                        std::span<const std::string> removable) {
    std::string msg = std::format(
        "dependency '{}' is ambiguous: '{}', the index that declares it, has no "
        "package of that name, and more than one other index does:\n",
        spec, declarer);
    for (std::size_t i = 0; i < matches.size(); ++i) {
        const auto& match = matches[i];
        msg += std::format("{}. {}@{}   from {} repo '{}'\n", i + 1,
                           match.canonicalName, match.version,
                           package_scope_label(match.scope), match.repoName);
    }
    msg += std::format(
        "\nthe recipe has to name one (for example '{}') -- installing a "
        "candidate first does not change what the bare name resolves to\n",
        matches.empty() ? std::string(spec) : matches.front().canonicalName);
    if (!removable.empty()) {
        msg += "or, if one of these indexes should not be configured here:\n";
        for (const auto& repo : removable) {
            msg += std::format("  xlings config --rm-index-repo {}\n", repo);
        }
    }
    return msg;
}

namespace detail_ {

ParsedTarget_ parse_target_(std::string target) {
    auto nsPos = target.find("::");
    if (nsPos != std::string::npos) target.replace(nsPos, 2, ":");

    ParsedTarget_ parsed;
    parsed.raw = target;

    auto at = target.find('@');
    std::string head = at == std::string::npos ? target : target.substr(0, at);
    auto stated = platforms::split(at == std::string::npos ? std::string{} : target.substr(at + 1));
    parsed.version = std::move(stated.version);
    parsed.platform = std::move(stated.platform);

    auto colon = head.find(':');
    if (colon != std::string::npos) {
        parsed.explicitNamespace = true;
        parsed.namespaceName = head.substr(0, colon);
        parsed.name = head.substr(colon + 1);
    } else {
        parsed.name = head;
    }
    return parsed;
}

}

ParsedPackageTarget parse_package_target(std::string target) {
    const auto parsed = detail_::parse_target_(std::move(target));
    return {
        .raw = parsed.raw,
        .name = parsed.name,
        .version = parsed.version,
        .platform = parsed.platform,
        .namespaceName = parsed.namespaceName,
        .explicitNamespace = parsed.explicitNamespace,
    };
}

namespace detail_ {

// Every version key of one platform table with aliases followed to what they
// name, "latest" excluded, duplicates collapsed. The result is the set of
// versions that can exist as a store directory.
std::vector<std::string> concrete_versions_(
    const std::unordered_map<std::string, xpkg::PlatformResource>& versions) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const auto& [ver, entry] : versions) {
        if (ver == "latest") continue;
        std::string concrete = entry.ref.empty() ? ver : entry.ref;
        // Follow a CHAIN of aliases to its end, not just its first link.
        // "8" -> ref "8.0" -> ref "8.0.1" used to stop after one hop, so
        // ">=8" answered with "8.0" -- itself just another name, never a
        // directory the store created. Bounded (8 hops) and cycle-safe: a
        // hand-edited or malformed index that points two aliases at each
        // other must fail closed (stop and use the last string reached),
        // not loop forever.
        std::unordered_set<std::string> visited{ver};
        for (int hop = 0; hop < 8; ++hop) {
            if (!visited.insert(concrete).second) break;  // cycle
            auto it = versions.find(concrete);
            if (it == versions.end() || it->second.ref.empty()) break;
            concrete = it->second.ref;
        }
        if (seen.insert(concrete).second) out.push_back(concrete);
    }
    return out;
}

// Whether `version` serves `arch`: its entry, aliases followed, names the
// architectures it has and this is one of them, or names none (the evidence
// rules of check_target_compatibility). An empty `arch` is every architecture.
bool serves_arch_(const xpkg::Package& pkg, const std::string& platform,
                  const std::string& version, std::string_view arch) {
    if (arch.empty()) return true;
    return check_target_compatibility(pkg, find_entry(pkg, platform, version), platform, arch).supported;
}

std::string select_version_(const xpkg::Package& pkg,
                            const std::string& platform,
                            const std::string& versionHint,
                            std::string_view arch,
                            std::string_view client,
                            std::string* passedOver) {
    auto platformIt = pkg.xpm.entries.find(platform);
    if (platformIt == pkg.xpm.entries.end()) return {};

    auto& versions = platformIt->second;
    auto note = [&](const std::string& line) {
        if (passedOver) *passedOver += (passedOver->empty() ? "" : "; ") + line;
    };
    // THE VERSIONS THIS ARCHITECTURE HAS. One platform's table holds every
    // architecture's versions, and a version may be built for some of them
    // (an x86_64-only payload, a Windows on ARM64 toolchain of another
    // publisher's numbering): a selection takes among the versions that serve
    // this one. Eleven recipes deleted their other versions on load to get
    // this answer. With none serving it, every version stays a candidate, and
    // the install refuses the one taken, naming where it is built.
    auto all = concrete_versions_(versions);
    auto here = all;
    std::erase_if(here, [&](const std::string& v) { return !serves_arch_(pkg, platform, v, arch); });
    if (here.empty()) here = all;
    semver::sort_desc(here);
    // `latest` names the newest version; one this architecture does not have
    // is not its newest, and the newest that it has is taken in its place.
    auto newest_here = [&](const std::string& named) {
        if (serves_arch_(pkg, platform, named, arch) || here.empty()
            || !serves_arch_(pkg, platform, here.front(), arch))
            return named;
        note(std::format("{}@latest is {}, which has no build for {}-{}; using {}@{}, the newest that has one",
                         pkg.name, named, platform, xpkg::normalize_arch(arch), pkg.name, here.front()));
        return here.front();
    };

    if (!versionHint.empty()) {
        // Direct exact match (handles "latest" ref resolution too). An alias
        // is followed to its end, as concrete_versions_ follows it: `lts` ->
        // `22` -> `22.11.0` answers with a key the store can hold.
        auto directIt = versions.find(versionHint);
        if (directIt != versions.end()) {
            std::string concrete = directIt->second.ref.empty() ? versionHint : directIt->second.ref;
            std::unordered_set<std::string> visited{versionHint};
            for (int hop = 0; hop < 8; ++hop) {
                if (!visited.insert(concrete).second) break;  // cycle
                auto it = versions.find(concrete);
                if (it == versions.end() || it->second.ref.empty()) break;
                concrete = it->second.ref;
            }
            // A version named outright is that version; only `latest` is a
            // question about this architecture's versions.
            return versionHint == "latest" ? newest_here(concrete) : concrete;
        }
        // Semver range/prefix matching against CONCRETE versions only.
        //
        // An alias entry (`["25.0.4"] = { ref = "25.0.4+7" }`) is a name for
        // another key, not a version that exists on disk. The exact-match
        // branch above has always dereferenced it; this branch used to hand
        // every key to the range matcher, so `>=11` could pick the alias
        // string itself and `dep_install_dir` then named a directory that was
        // never installed (#590). Dereference here too, so both branches
        // answer with a key the store can hold. A range this architecture has
        // no version of is answered from every version, for the refusal.
        if (auto best = semver::select_best(here, versionHint); !best.empty()) return best;
        return semver::select_best(all, versionHint);
    }

    // No hint: resolve "latest" ref or pick highest -- one this client can
    // use. A version that needs a newer client (its min_client) is passed
    // over for the newest one up to it that this client can use; with none,
    // it stays, and the install says which client it needs.
    if (client.empty()) client = Info::VERSION;
    auto usable = [&](const std::string& version) {
        auto it = versions.find(version);
        return it == versions.end() || it->second.min_client.empty()
            || semver::compare(client, it->second.min_client) >= 0;
    };
    const auto& available = here;
    auto chosen = [&](const std::string& newest) {
        if (usable(newest)) return newest;
        for (const auto& version : available)
            if (semver::compare(version, newest) < 0 && usable(version)) {
                note(std::format("{}@{} needs xlings >= {}, this is {}; using {}@{} "
                                 "(`xlings self update` reaches the newest)",
                                 pkg.name, newest, versions.at(newest).min_client, client,
                                 pkg.name, version));
                return version;
            }
        return newest;
    };
    auto latestIt = versions.find("latest");
    if (latestIt != versions.end() && !latestIt->second.ref.empty()) {
        return chosen(newest_here(latestIt->second.ref));
    }

    if (!available.empty()) {
        return chosen(available[0]);
    }
    // If no numbered version found but "latest" exists (no ref), use it directly
    if (latestIt != versions.end()) {
        return "latest";
    }
    return {};
}

std::string make_canonical_name_(const std::string& namespaceName,
                                 const std::string& name) {
    return canonical_package_name(namespaceName, name);
}

bool same_match_identity_(const PackageMatch& lhs, const PackageMatch& rhs) {
    return lhs.namespaceName == rhs.namespaceName
        && lhs.name == rhs.name
        && lhs.version == rhs.version
        && lhs.scope == rhs.scope
        && lhs.repoName == rhs.repoName;
}

std::vector<PackageMatch> dedupe_matches_(
    std::vector<PackageMatch> matches) {
    std::ranges::sort(matches, {}, [](const PackageMatch& match) {
        return std::tuple {
            match.canonicalName,
            match.version,
            match.scope == PackageScope::Project ? 0 : 1,
            match.repoName,
            match.rawName,
        };
    });
    std::vector<PackageMatch> unique;
    for (auto& match : matches) {
        const auto seen = std::ranges::any_of(
            unique, [&](const PackageMatch& existing) {
                return same_match_identity_(existing, match);
            });
        if (!seen) unique.push_back(std::move(match));
    }
    return unique;
}

bool answers_bare_name_(std::string_view namespaceName, std::string_view own) {
    return namespaceName == own || namespaceName == "local";
}

int namespace_rank_(std::string_view namespaceName) {
    return namespaceName == "local" ? 1 : 0;   // lower wins
}

NamespaceRankResult_ prefer_namespace_rank_(
    const std::vector<PackageMatch>& matches) {
    NamespaceRankResult_ out;
    if (matches.empty()) return out;
    int best = std::ranges::min(
        matches | std::views::transform([](const PackageMatch& match) {
            return namespace_rank_(match.namespaceName);
        }));
    for (const auto& match : matches) {
        if (namespace_rank_(match.namespaceName) == best) {
            out.kept.push_back(match);
        } else {
            // Same rule as demotion_notice: no version, no `@`. `coordinate`
            // is printed as a command the user can copy, and `xlings install
            // local:binutils@` is not one.
            out.demoted.push_back({
                .coordinate = match.version.empty()
                    ? match.canonicalName
                    : std::format("{}@{}", match.canonicalName, match.version),
                .version = match.version,
            });
        }
    }
    return out;
}

std::vector<PackageMatch> prefer_project_scope_(
    std::vector<PackageMatch> matches) {
    std::unordered_set<std::string> projectKeys;
    for (const auto& match : matches) {
        if (match.scope == PackageScope::Project) {
            projectKeys.insert(
                match.canonicalName + "@" + match.version);
        }
    }
    if (projectKeys.empty()) return matches;
    std::vector<PackageMatch> filtered;
    for (auto& match : matches) {
        const auto key = match.canonicalName + "@" + match.version;
        if (match.scope == PackageScope::Global
            && projectKeys.contains(key)) {
            continue;
        }
        filtered.push_back(std::move(match));
    }
    return filtered;
}

}

namespace catalog_detail {

std::expected<PackageMatch, std::string>
resolve_local_identity_from_repos(
    std::span<const LocalIdentityRepoView> repos,
    const std::string& target) {
    const auto parsed = detail_::parse_target_(target);
    if (parsed.name.empty() || !parsed.version.empty()) {
        return std::unexpected(std::format(
            "package identity '{}' is invalid", target));
    }

    std::vector<PackageMatch> primaryMatches;
    std::vector<PackageMatch> subMatches;
    std::optional<std::string_view> namespaceName;
    if (parsed.explicitNamespace) namespaceName = parsed.namespaceName;
    // A bare name is the default index's package when it has one (D245).
    const bool owned = !parsed.explicitNamespace
        && std::ranges::any_of(repos, [&](const LocalIdentityRepoView& repo) {
               return repo.index && !repo.subIndex
                   && !repo.index->find_candidates(parsed.name, Config::DEFAULT_INDEX_REPO_NAME).empty();
           });
    for (const auto& repo : repos) {
        if (repo.index == nullptr) continue;
        auto& destination = repo.subIndex
            ? subMatches : primaryMatches;
        for (const auto& candidate :
             repo.index->find_candidates(parsed.name, namespaceName)) {
            auto resolved = repo.index->resolve(candidate);
            if (resolved.empty()) resolved = candidate;
            auto matched = repo.index->find_entry(resolved) != nullptr
                ? std::optional<std::string>{resolved}
                : repo.index->match_version(resolved);
            if (!matched) continue;
            const auto* entry = repo.index->find_entry(*matched);
            if (entry == nullptr) continue;
            if (owned && !detail_::answers_bare_name_(entry->identity.namespaceName, Config::DEFAULT_INDEX_REPO_NAME))
                continue;
            destination.push_back({
                .query = parsed.raw,
                .rawName = *matched,
                .name = entry->identity.name,
                .version = entry->version,
                .namespaceName = entry->identity.namespaceName,
                .canonicalName = entry->canonicalName,
                .repoName = repo.repoName,
                .pkgFile = entry->path,
                .storeRoot = repo.storeRoot,
                .scope = repo.scope,
            });
        }
    }

    if (parsed.explicitNamespace || primaryMatches.empty()) {
        for (auto& match : subMatches) {
            primaryMatches.push_back(std::move(match));
        }
    }
    auto matches = std::move(primaryMatches);
    matches = detail_::dedupe_matches_(std::move(matches));
    if (matches.empty()) {
        return std::unexpected(std::format("package '{}' not found", target));
    }
    if (matches.size() != 1) {
        // Same namespace priority the full resolver applies, for the same
        // reason: this path answers `info`/inventory, and an identity that
        // resolves for `install` but not for `info` is two answers to one
        // question -- the defect 2026.8.11.1 was spent removing.
        if (!parsed.explicitNamespace) {
            auto ranked = detail_::prefer_namespace_rank_(matches);
            if (ranked.kept.size() == 1) {
                auto chosen = std::move(ranked.kept.front());
                chosen.demoted = std::move(ranked.demoted);
                return chosen;
            }
        }
        return std::unexpected(format_ambiguous_candidates(
            target, matches));
    }
    return matches.front();
}

}

std::optional<PackageMatch>
resolve_local_coordinate(const PackageCatalog& catalog,
                         std::string_view coordinate) {
    if (!catalog.is_loaded() || coordinate.empty()) return std::nullopt;
    auto resolved = catalog.resolve_target(
        std::string(coordinate), {});
    if (!resolved) return std::nullopt;
    return std::move(*resolved);
}

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::xim {

bool PackageCatalog::index_trees_present() {
    const auto specs = repo_specs_();
    if (specs.empty()) return false;
    std::error_code ec;
    return std::ranges::all_of(specs, [&](const RepoIndexSpec& s) { return std::filesystem::is_directory(s.dir / "pkgs", ec); });
}

std::vector<RepoIndexSpec> PackageCatalog::repo_specs_() {
    std::vector<RepoIndexSpec> specs;
    for (auto& repo : Config::project_index_repos()) {
        specs.push_back({
            .name = repo.name,
            .url = repo.url,
            .dir = Config::repo_dir_for(repo, true),
            .scope = PackageScope::Project,
            .defaultNamespace = repo.name,
            .store = repo.store.empty() ? std::filesystem::path{} : Config::store_for(repo, true),
        });
    }
    auto globalRepos = Config::global_index_repos();
    for (std::size_t i = 0; i < globalRepos.size(); ++i) {
        // An entry configuring a sub-index the default index declares is that
        // sub-index, at sub-index rank -- listing it (the only way to pin it)
        // must not promote it to a peer of the default index. It is loaded
        // once, from the sub-index tree, below. Until that tree has been
        // synced (a home that has not run `update` since upgrading), its old
        // copy stays readable, at the same rank.
        const bool declaredSub = classify_index_entry(globalRepos[i])
            == IndexEntryKind::DeclaredSubIndex;
        if (declaredSub
            && std::filesystem::exists(sub_repo_dir_for(globalRepos[i], false) / "pkgs")) {
            continue;
        }
        auto repoDir = Config::repo_dir_for(globalRepos[i], false);
        specs.push_back({
            .name = globalRepos[i].name,
            .url = globalRepos[i].url,
            .dir = repoDir,
            .scope = PackageScope::Global,
            .defaultNamespace = globalRepos[i].name,
            .subIndex = declaredSub,
            .store = globalRepos[i].store.empty() ? std::filesystem::path{} : Config::store_for(globalRepos[i], false),
        });
    }

    // Include discovered sub-index repos (from xim-indexrepos.lua / xim-indexrepos.json)
    for (auto& repo : discovered_global_sub_repos()) {
        auto subDir = sub_repo_dir_for(repo, false);
        if (std::filesystem::exists(subDir / "pkgs")) {
            specs.push_back({
                .name = repo.name,
                .url = repo.url,
                .dir = subDir,
                .scope = PackageScope::Global,
                .defaultNamespace = repo.name,
                .subIndex = true,
            });
        }
    }

    // Include discovered project-local sub-index repos
    for (auto& repo : discovered_project_sub_repos()) {
        auto subDir = sub_repo_dir_for(repo, true);
        if (std::filesystem::exists(subDir / "pkgs")) {
            specs.push_back({
                .name = repo.name,
                .url = repo.url,
                .dir = subDir,
                .scope = PackageScope::Project,
                .defaultNamespace = repo.name,
                .subIndex = true,
            });
        }
    }

    // Local xpkg repo (from add-xpkg command); a bundle's snapshots are the
    // whole index (install --from), so the home's local recipes are not read.
    auto localRepoDir = Config::index_data_dir() / "xim-pkgindex-local";
    if (!Config::index_snapshots_in_use() && std::filesystem::exists(localRepoDir / "pkgs")) {
        specs.push_back({
            .name = "local",
            .url = "",
            .dir = localRepoDir,
            .scope = PackageScope::Global,
            .defaultNamespace = "local",
        });
    }

    return specs;
}

PackageCatalog::RepoState PackageCatalog::make_state_(const RepoIndexSpec& spec) {
    RepoState state;
    state.spec = spec;
    state.index.set_repo_dir(spec.dir);
    state.index.set_default_namespace(spec.defaultNamespace);
    return state;
}

bool PackageCatalog::stands(const std::string& package, std::string_view version, std::span<const std::string> order, std::string_view arch) {
    const auto of = platforms::split(version).platform;
    if (of.empty()) return true;   // a constraint, which any of them may meet
    for (const auto& one : order) {
        if (one == of) return true;
        if (resolve_target(package, one, arch)) return false;
    }
    return true;
}

bool PackageCatalog::publishes_(const RepoState& state, std::string_view namespaceName, const std::string& name) {
    return !state.index.find_candidates(name, namespaceName).empty();
}

std::string PackageCatalog::bare_name_owner_(const detail_::ParsedTarget_& parsed) const {
    if (parsed.explicitNamespace) return {};
    constexpr std::string_view own = Config::DEFAULT_INDEX_REPO_NAME;
    const auto has = [&](const RepoState& r) { return !r.spec.subIndex && publishes_(r, own, parsed.name); };
    return std::ranges::any_of(projectRepos_, has) || std::ranges::any_of(globalRepos_, has) ? std::string(own)
                                                                                             : std::string{};
}

namespace {

// The platforms asked, the first one first: the one a target names, the one a caller states, else the scope's.
std::vector<std::string> order_(const detail_::ParsedTarget_& parsed, const std::string& platform) {
    if (!parsed.platform.empty()) return {parsed.platform};
    if (!platform.empty()) return {platform};
    return Config::platforms();
}

std::string shown_(std::span<const std::string> order) {
    std::string out;
    for (const auto& one : order) out += (out.empty() ? "" : " or ") + one;
    return out.empty() ? "this platform" : out;
}

struct Taken_ { std::string platform, version, passedOver; };

// The platform a package is taken from and its version there (xpkg §4.10). A platform whose versions are all for another
// architecture is passed over while a later one has one that is for this; where none has, the first says what it lacks.
std::optional<Taken_> take_(const xpkg::Package& pkg, std::span<const std::string> order, const std::string& hint, std::string_view arch) {
    for (const bool served : {true, false}) {
        std::map<std::string, std::string, std::less<>> passedOver;
        const auto answer = [&](std::string_view platform) -> std::optional<std::string> {
            const std::string table(platform);
            auto version = detail_::select_version_(pkg, table, hint, arch, {}, &passedOver[table]);
            if (version.empty() || (served && !detail_::serves_arch_(pkg, table, version, arch))) return std::nullopt;
            return version;
        };
        if (auto choice = xpkg::platform::select(pkg.xpm, order, {}, answer))
            return Taken_{choice->platform, choice->version, passedOver[choice->platform]};
    }
    return std::nullopt;
}

}  // namespace

std::vector<PackageMatch> PackageCatalog::build_matches_(const RepoState& state, const detail_::ParsedTarget_& parsed, std::span<const std::string> order, std::string_view arch, bool forSearch,
                                                         std::vector<Unreadable>* unreadable, std::string_view own) {
    std::optional<std::string_view> namespaceName;
    if (parsed.explicitNamespace) namespaceName = parsed.namespaceName;

    std::vector<PackageMatch> matches;
    for (auto& candidate :
            state.index.find_candidates(parsed.name, namespaceName)) {
        auto resolved = state.index.resolve(candidate);
        if (resolved.empty()) resolved = candidate;

        std::optional<std::string> matched;
        if (state.index.find_entry(resolved)) {
            matched = resolved;
        } else {
            matched = state.index.match_version(resolved);
        }
        if (!matched) continue;

        auto* entry = state.index.find_entry(*matched);
        if (!entry) continue;
        if (!own.empty() && !detail_::answers_bare_name_(entry->identity.namespaceName, own)) continue;
        auto pkg = state.index.load_package(*matched);
        if (!pkg) {
            if (unreadable) unreadable->push_back({entry->canonicalName, pkg.error()});
            continue;
        }

        const auto taken = take_(*pkg, order, parsed.version, arch).value_or(Taken_{});
        const auto& [platform, version, passedOver] = taken;
        if (version.empty() && !forSearch) continue;
        if (!passedOver.empty() && !forSearch) log::info("{}", passedOver);

        PackageMatch match;
        match.query = parsed.raw;
        match.rawName = *matched;
        match.name = entry->identity.name;
        match.version = version;
        match.platform = platform;
        match.passedOver = passedOver;
        // An alias: a key with a `ref` that is no version (§7.3).
        if (!parsed.version.empty() && parsed.version != "latest" && !semver::parse(parsed.version)) {
            if (auto platformIt = pkg->xpm.entries.find(platform); platformIt != pkg->xpm.entries.end())
                if (auto key = platformIt->second.find(parsed.version);
                    key != platformIt->second.end() && !key->second.ref.empty())
                    match.alias = parsed.version;
        }
        match.namespaceName = entry->identity.namespaceName;
        match.canonicalName = entry->canonicalName;
        match.repoName = state.spec.name;
        match.pkgFile = entry->path;
        match.scope = state.spec.scope;
        match.storeRoot = !state.spec.store.empty() ? state.spec.store
            : (state.spec.scope == PackageScope::Project ? Config::project_data_dir()
                                                         : Config::global_data_dir()) / "xpkgs";
        if (!version.empty()) {
            auto installDir = match.storeRoot
                / package_store_name(match.namespaceName, match.name)
                / match.version_key();
            std::error_code ec;
            match.installed = std::filesystem::exists(installDir, ec)
                && std::filesystem::is_directory(installDir, ec)
                && payload_has_content(installDir);
            // Whether the payload belongs to THIS platform. Recorded,
            // not folded into `installed`: the install planner needs it
            // (an empty plan downloads nothing, so a reinstall would have
            // no artifact to install from -- and llvm.lua's
            // os.tryrm(install_dir) then deletes the payload that WAS
            // there), while remove and list must still see what is on
            // disk. Only a PROVABLE mismatch counts -- Unknown keeps the
            // fast path, so nothing that works today starts reinstalling.
            if (match.installed) {
                match.payloadForeign =
                    classify_payload_platform(installDir)
                        == PayloadPlatform::Foreign;
            }
        }
        matches.push_back(std::move(match));
    }
    return matches;
}

std::vector<PackageMatch> PackageCatalog::collect_matches_(const std::string& target,
                                               std::span<const std::string> order,
                                               std::string_view arch) const {
    auto parsed = detail_::parse_target_(target);
    std::vector<PackageMatch> primaryMatches;
    std::vector<PackageMatch> subMatches;

    // `local:<name>` selects the overlay's recipe of that name, whatever
    // namespace it declares (design 2026-11-27 §21.2 item 6, #747): `local` is
    // reserved, so the selector cannot mean an index's package. A recipe
    // without a namespace is `local:` already; one that declares
    // `farnaherry` was unreachable as `local:dbpp`.
    const bool overlayOnly = parsed.explicitNamespace && parsed.namespaceName == "local";
    auto lookup = parsed;
    if (overlayOnly) {
        lookup.explicitNamespace = false;
        lookup.namespaceName.clear();
    }

    // Read from the names of the indexes, not from the matches: a version the
    // default index lacks does not turn the name into another publisher's.
    const auto own = bare_name_owner_(parsed);

    unreadable_.clear();
    auto collect = [&](const std::vector<RepoState>& repos) {
        for (const auto& repo : repos) {
            if (overlayOnly && repo.spec.name != "local") continue;
            auto matches = build_matches_(repo, lookup, order, arch, false, &unreadable_, own);
            if (repo.spec.subIndex) {
                for (auto& match : matches) {
                    subMatches.push_back(std::move(match));
                }
            } else {
                for (auto& match : matches) {
                    primaryMatches.push_back(std::move(match));
                }
            }
        }
    };
    collect(projectRepos_);
    collect(globalRepos_);

    // For bare names (no explicit namespace): prefer primary repos.
    // Only fall through to sub-repos when no primary match exists.
    // Explicit namespace (e.g. d2x:d2mcpp) always uses all matches.
    if (!parsed.explicitNamespace && !primaryMatches.empty()) {
        return detail_::dedupe_matches_(std::move(primaryMatches));
    }

    // Merge: either explicit namespace or no primary match
    for (auto& m : subMatches) {
        primaryMatches.push_back(std::move(m));
    }
    return detail_::dedupe_matches_(std::move(primaryMatches));
}

std::expected<void, std::string> PackageCatalog::rebuild(bool forceRebuild) {
    projectRepos_.clear();
    globalRepos_.clear();
    loadWarnings_.clear();
    // The recipes behind the cached entries may have just been resynced.
    packageCache_.clear();

    auto specs = repo_specs_();
    log::debug("catalog rebuild: {} repo(s), force={}", specs.size(), forceRebuild);

    for (auto& spec : specs) {
        log::debug("catalog: loading repo '{}' from {}", spec.name, spec.dir.string());
        auto state = make_state_(spec);
        auto hash = get_repo_head_hash(spec.dir);
        auto result = state.index.load_or_rebuild(hash, forceRebuild);
        if (!result) {
            // #374: best-effort. A single degenerate/unsynced repo (no
            // pkgs/, unreachable URL, empty default-namespace redirect
            // target) must NOT collapse the whole catalog — that is the
            // exact ">=2 index_repos -> silent exit 1" trigger. Record
            // the skip and keep loading the rest; the command layer
            // emits these as wire warnings so the skip is never silent.
            // Mirrors the best-effort handling sub-index repos already
            // get in sync_all_repos. loaded_ below still hard-fails only
            // when NOTHING could be loaded.
            loadWarnings_.push_back({spec.name, spec.scope, spec.dir, result.error()});
            log::debug("catalog: skipping repo '{}': {}", spec.name, result.error());
            continue;
        }
        if (spec.scope == PackageScope::Project) {
            projectRepos_.push_back(std::move(state));
        } else {
            globalRepos_.push_back(std::move(state));
        }
    }

    // A namespace an index reserves is taken from that index only: the first
    // to reserve it (the official index comes first) owns it, and a package
    // another index publishes in it is refused, named with its recipe. Generic:
    // xlings knows no namespace by name; the index says which are its own.
    refused_.clear();
    std::map<std::string, std::string> owner;   // namespace -> the index reserving it
    for (auto* repos : {&globalRepos_, &projectRepos_})
        for (const auto& r : *repos)
            for (const auto& ns : reserved_namespaces(r.spec.dir)) owner.try_emplace(ns, r.spec.name);
    for (auto* repos : {&globalRepos_, &projectRepos_})
        for (auto& r : *repos)
            for (const auto& [ns, by] : owner) {
                if (by == r.spec.name) continue;
                for (auto& [package, recipe] : r.index.drop_namespace(ns)) {
                    // Said once per process: a command that rebuilds the
                    // catalog twice (`--add-xpkg`) has one thing to say.
                    static std::set<std::string> said;
                    if (said.insert(recipe.string()).second)
                        log::warn("{} ({}) is not taken: the namespace '{}' is index '{}''s own", package,
                                  recipe.string(), ns, by);
                    refused_.push_back({package, r.spec.name, recipe, by});
                }
            }

    loaded_ = !projectRepos_.empty() || !globalRepos_.empty();
    if (!loaded_) {
        return std::unexpected(loadWarnings_.empty()
            ? std::string("no index repositories configured")
            : loadWarnings_.front().error);
    }
    return {};
}

bool PackageCatalog::is_loaded() const { return loaded_; }

const std::vector<RepoLoadWarning>& PackageCatalog::load_warnings() const { return loadWarnings_; }
const std::vector<RefusedPackage>& PackageCatalog::refused() const { return refused_; }

std::vector<std::string> reserved_namespaces(const std::filesystem::path& indexDir) {
    std::vector<std::string> out;
    const auto file = indexDir / "index-compat.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return out;
    const auto j = nlohmann::json::parse(luban::platform::read_file_to_string(file.string()), nullptr, false);
    if (!j.is_object() || !j.contains("namespaces") || !j["namespaces"].is_object()) return out;
    for (const auto& ns : j["namespaces"].value("reserved", nlohmann::json::array()))
        if (ns.is_string() && !ns.get<std::string>().empty()) out.push_back(ns.get<std::string>());
    return out;
}

std::vector<PackageMatch> PackageCatalog::prefer_project_scope_(std::vector<PackageMatch> matches) {
    return detail_::prefer_project_scope_(std::move(matches));
}

namespace detail_ {

std::optional<DemotionVerdict> demotion_verdict(const std::string& target,
                                                const PackageMatch& chosen) {
    if (chosen.demoted.empty()) return std::nullopt;

    // A `local:` copy at the exact version the index already has is not a
    // conflict -- it is the common case on a dev machine, and announcing it
    // on every command would be exactly the noise this rule exists to
    // remove. Only a REAL alternative (a different version) is worth a
    // word.
    const bool allDuplicates = std::ranges::all_of(
        chosen.demoted,
        [&](const auto& d) { return d.version == chosen.version; });
    if (allDuplicates) return std::nullopt;

    std::string losers;
    for (const auto& d : chosen.demoted) {
        if (!losers.empty()) losers += ", ";
        losers += d.coordinate;
    }
    return DemotionVerdict{
        .fingerprint = target + "\x1f" + chosen.canonicalName + "\x1f" + losers,
        .losers = losers,
    };
}

bool demotion_notice(const std::string& target, const PackageMatch& chosen,
                     const notice::Memo& memo) {
    auto verdict = demotion_verdict(target, chosen);
    if (!verdict) return false;

    // `@version` only when there IS one. The identity-only path
    // (resolve_local_identity, used by inventory) does not select a
    // version, so unconditional formatting printed `local:binutils@` --
    // measured on a real home right after the release. A trailing `@`
    // reads as a version that failed to render, which is worse than not
    // showing one: the whole purpose of this line is that the reader can
    // trust what it says.
    const auto withVersion = [](const std::string& name,
                                const std::string& version) {
        return version.empty() ? name : name + "@" + version;
    };
    return notice::notice_once(memo, "catalog.demoted", verdict->fingerprint, {
        .code    = "xim.namespace_priority",
        .summary = std::format(
            "'{}' also provided by {}; selected {} by namespace "
            "priority (local ranks last)",
            target, verdict->losers,
            withVersion(chosen.canonicalName, chosen.version)),
        .actions = { { "pick the other",
                      std::format("xlings install {}",
                                  chosen.demoted.front().coordinate) } },
    });
}

}  // namespace detail_

void PackageCatalog::announce_demotion_(const std::string& target,
                            const PackageMatch& chosen) const {
    auto verdict = detail_::demotion_verdict(target, chosen);
    if (!verdict) return;
    // Fast in-process gate before the persisted one: `resolve_target` has
    // sixteen callers and several resolve the same target twice in one run
    // (planner, then installer) -- this skips the home-config read
    // `notice::notice_once`'s Memo does for what is, within one process,
    // obviously the same announcement.
    if (!demotionsAnnounced_.insert(verdict->fingerprint).second) return;
    detail_::demotion_notice(target, chosen, notice::config_memo());
}

// Coarse on purpose: the reader is deciding whether to run `xlings update`,
// not measuring anything.
std::string humanize_age(long long seconds) {
    const auto counted = [](long long n, std::string_view unit) { return std::format("{} {}{}", n, unit, n == 1 ? "" : "s"); };
    if (seconds < 90)     return counted(seconds, "second");
    if (seconds < 5400)   return counted(seconds / 60, "minute");
    if (seconds < 172800) return counted(seconds / 3600, "hour");
    return counted(seconds / 86400, "day");
}

std::vector<std::string> PackageCatalog::platforms_offering_(const std::string& target) const {
    // `forSearch` keeps a candidate whose version selection came up empty for
    // the current platform — which is precisely the set we need to inspect.
    // (That flag had no caller until now: `search` reaches the index another
    // way, so the one place it was built for was the one place not using it.)
    auto parsed = detail_::parse_target_(target);
    const auto own = bare_name_owner_(parsed);
    std::vector<std::string> out;
    auto scan = [&](const std::vector<RepoState>& repos) {
        for (const auto& repo : repos) {
            for (auto& m : build_matches_(repo, parsed, /*order=*/{}, /*arch=*/{},
                                          /*forSearch=*/true, nullptr, own)) {
                auto pkg = repo.index.load_package(m.rawName);
                if (!pkg) continue;
                for (auto& [plat, versions] : pkg->xpm.entries) {
                    // THE REQUESTED VERSION has to resolve there — not merely
                    // "this platform has some build".
                    //
                    // Without this the message answers a question nobody
                    // asked: `config-no-payload@9.9.9` fails because 9.9.9
                    // does not exist, and reporting "has no build for linux
                    // (available on: linux, macosx, windows)" states the
                    // opposite of the truth while naming the very platform it
                    // says is unsupported. Caught by E2E-76, which is the
                    // right shape for it — the unit of the defect is a whole
                    // command's output, not a function's return.
                    if (detail_::select_version_(*pkg, plat, parsed.version).empty())
                        continue;
                    if (std::ranges::find(out, plat) == out.end())
                        out.push_back(plat);
                }
            }
        }
    };
    scan(projectRepos_);
    scan(globalRepos_);
    std::ranges::sort(out);
    return out;
}

// "not found" plus the revision it was decided against, and -- only when it
// can actually be the explanation -- the advice to sync.
//
// "Not in the index" and "not in the index YET" were the same string. Between
// a package being merged and the synced index carrying it there is a publish
// step and a CDN, and during that window `install` fails with the exact text
// it uses for a package that does not exist: a human retries and shrugs, CI
// goes red and reads as a defect in the pull request, and (measured, five
// times in one day during the MSVC work) an ALREADY-FIXED defect looks
// unfixed until someone lines up timestamps.
//
// The delay is not the bug and cannot be removed. The ambiguity can, and the
// information is already on disk.
//
// The revision comes from `get_repo_head_hash`, which already existed and
// already knew BOTH shapes an index comes in -- a git working tree and an
// artifact install with no `.git` at all. A second reader here would have
// been blind to the artifact shape and would have silently produced the plain
// message for every home that has one: the same defect this file keeps
// finding, committed while fixing it.
//
// The `xlings update` line is gated on the index actually being stale.
// Attached to every miss it is noise -- told to someone who synced thirty
// seconds ago it is advice that cannot help, which is what it was supposed to
// stop being.
PackageCatalog::IndexFacts PackageCatalog::index_facts() const {
    IndexFacts facts;
    // The same repo reached through the project and the global list is one index, not two.
    const auto once = [](std::vector<std::string>& to, std::string what) {
        if (std::ranges::find(to, what) != to.end()) return false;
        to.push_back(std::move(what));
        return true;
    };
    const auto add = [&](const std::vector<RepoState>& repos) {
        for (const auto& r : repos) {
            once(facts.names, r.spec.name);
            if (!facts.snapshot && r.spec.name == Config::DEFAULT_INDEX_REPO_NAME)
                facts.snapshot = get_repo_snapshot_facts(r.spec.dir);
            const auto revision = get_repo_revision_label(r.spec.dir);
            if (revision.empty() || !once(facts.revisions, r.spec.name + "@" + revision)) continue;
            const auto age = get_repo_sync_age_seconds(r.spec.dir);
            if (age >= 0 && (facts.fetchedAgo < 0 || age < facts.fetchedAgo)) facts.fetchedAgo = age;
        }
    };
    add(projectRepos_);
    add(globalRepos_);
    return facts;
}

std::string PackageCatalog::not_found_(const std::string& target) const {
    // Three. A normal home has six index repos, and the untrimmed line ran past 160 columns.
    constexpr std::size_t kMaxNamed = 3;
    const auto facts = index_facts();
    const auto& snapshot = facts.snapshot;
    // The snapshot's age, said wherever it is known (#751).
    std::string age;
    if (snapshot && snapshot->publishedAgeSeconds >= 0)
        age += std::format("\n  {}'s snapshot was published {} ago{}", Config::DEFAULT_INDEX_REPO_NAME,
                           humanize_age(snapshot->publishedAgeSeconds),
                           facts.regional() ? std::format(" (mirror {})", snapshot->mirror) : std::string{});
    if (snapshot && !snapshot->frozenSince.empty())
        age += std::format("; the {} mirror has held it since {}", snapshot->mirror, snapshot->frozenSince);
    if (facts.revisions.empty()) return std::format("package '{}' not found", target) + age;

    std::string where;
    for (const auto& revision : facts.revisions | std::views::take(kMaxNamed)) {
        if (!where.empty()) where += ", ";
        where += revision;
    }
    if (facts.revisions.size() > kMaxNamed)
        where += std::format(", +{} more", facts.revisions.size() - kMaxNamed);

    auto msg = std::format("package '{}' not found in the synced index ({})",
                           target, where);
    if (facts.fetchedAgo >= 0)
        msg += std::format(", synced {} ago", humanize_age(facts.fetchedAgo));

    // How old the CONTENT is, not the fetch (#751): a regional pointer held
    // back for days is "synced 0 seconds ago" all the same, and calling that
    // index current told a CN user a package published since did not exist.
    msg += age;

    // The advice, only where it can be the explanation. Told to someone who
    // synced a minute ago, `xlings update` is the noise this message exists
    // to remove -- and without the snapshot's age nothing says it is current.
    if (!facts.fresh()) {
        msg += "\n  if it was just published, the index may not carry it yet "
               "— run `xlings update`";
    } else if (facts.regional()) {
        msg += std::format("\n  if it was published after that, the {} mirror has not caught up: "
                           "`xlings config --mirror GLOBAL`, then `xlings update`", snapshot->mirror);
    } else {
        msg += "\n  the name is wrong, or it was published after this snapshot";
    }
    return msg;
}

std::expected<PackageMatch, std::string> PackageCatalog::resolve_target(const std::string& target,
                   const std::string& platform, std::string_view arch) const {
    const auto forArch = arch.empty() ? host_architecture() : std::string(arch);
    const auto order = order_(detail_::parse_target_(target), platform);
    auto matches = collect_matches_(target, order, forArch);
    if (matches.empty()) {
        // "does not exist" and "exists, but not for this platform" are
        // different facts, and reporting the second as the first sends the
        // reader looking for a package that is right there in the index.
        //
        // It also made two commands contradict each other: `xlings search
        // msvc` listed `xim:msvc` while `xlings info msvc` on the same Linux
        // box answered "not found" — measured, not hypothetical.
        // Its recipe is there and could not be read: that, and why -- not
        // "not found", which sent people looking for what is in the index.
        if (!unreadable_.empty()) {
            const auto& u = unreadable_.front();
            return std::unexpected(std::format("the recipe of '{}' could not be read: {}", u.name, u.error));
        }
        if (auto elsewhere = platforms_offering_(target); !elsewhere.empty()) {
            std::string list;
            for (auto& p : elsewhere) {
                if (!list.empty()) list += ", ";
                list += p;
            }
            return std::unexpected(std::format(
                "package '{}' has no build for {} (available on: {})",
                platforms::unstated(target), shown_(order), list) + other_publishers_(target));
        }
        return std::unexpected(not_found_(target) + other_publishers_(target));
    }
    auto decision = decide_(target, std::move(matches));
    if (decision.chosen) return std::move(*decision.chosen);
    return std::unexpected(format_ambiguous_candidates(target, decision.tied, removable_indexes_(decision.tied)));
}

std::string PackageCatalog::other_publishers_(const std::string& target) const {
    const auto parsed = detail_::parse_target_(target);
    const auto own = bare_name_owner_(parsed);
    if (own.empty()) return {};
    std::set<std::string> others;
    const auto scan = [&](const std::vector<RepoState>& repos) {
        for (const auto& repo : repos)
            for (const auto& candidate : repo.index.find_candidates(parsed.name, std::nullopt))
                if (const auto* entry = repo.index.find_entry(repo.index.resolve(candidate));
                    entry && !detail_::answers_bare_name_(entry->identity.namespaceName, own))
                    others.insert(entry->canonicalName);
    };
    scan(projectRepos_);
    scan(globalRepos_);
    if (others.empty()) return {};
    std::string names;
    for (const auto& name : others) names += (names.empty() ? "" : ", ") + name;
    return std::format("\n  '{}' is {}:{}; also published: {}", parsed.name, own, parsed.name, names);
}

std::vector<std::string> PackageCatalog::removable_indexes_(std::span<const PackageMatch> matches) const {
    std::vector<std::string> removable;
    for (const auto& match : matches) {
        if (match.scope != PackageScope::Global) continue;
        const auto it = std::ranges::find_if(globalRepos_, [&](const RepoState& r) {
            return r.spec.name == match.repoName;
        });
        if (it == globalRepos_.end() || it->spec.subIndex) continue;
        if (match.repoName == Config::DEFAULT_INDEX_REPO_NAME
            || match.repoName == "local") continue;
        if (std::ranges::find(removable, match.repoName) == removable.end())
            removable.push_back(match.repoName);
    }
    return removable;
}

PackageCatalog::Decision_
PackageCatalog::decide_(const std::string& target,
                        std::vector<PackageMatch> matches) const {
    if (matches.size() == 1) return { .chosen = std::move(matches.front()) };
    matches = prefer_project_scope_(std::move(matches));
    if (matches.size() == 1) return { .chosen = std::move(matches.front()) };
    // The same package from the overlay and from an index -- a recipe added
    // with --add-xpkg that declares the namespace an index publishes it in
    // (#747): the index's, as a bare name gets; the overlay's copy is
    // `local:<name>`, named in the notice. It was a tie whose two "use one of"
    // commands were the same command.
    {
        // Decided for every match before any is moved: the order the
        // indexes come in must not decide it.
        std::vector<bool> shadowed;
        for (const auto& m : matches)
            shadowed.push_back(m.repoName == "local"
                && std::ranges::any_of(matches, [&](const PackageMatch& o) {
                       return o.repoName != "local" && o.canonicalName == m.canonicalName;
                   }));
        std::vector<PackageMatch> kept;
        std::vector<DemotedCandidate> overlay;
        for (std::size_t i = 0; i < matches.size(); ++i) {
            auto& m = matches[i];
            if (!shadowed[i]) { kept.push_back(std::move(m)); continue; }
            const auto selector = "local:" + m.name;
            overlay.push_back({.coordinate = m.version.empty() ? selector : selector + "@" + m.version,
                               .version = m.version});
        }
        matches = std::move(kept);
        if (!overlay.empty() && matches.size() == 1) {
            auto chosen = std::move(matches.front());
            chosen.demoted = std::move(overlay);
            announce_demotion_(target, chosen);
            return { .chosen = std::move(chosen) };
        }
    }
    if (!detail_::parse_target_(target).explicitNamespace) {
        auto ranked = detail_::prefer_namespace_rank_(matches);
        if (ranked.kept.size() == 1) {
            auto chosen = std::move(ranked.kept.front());
            chosen.demoted = std::move(ranked.demoted);
            announce_demotion_(target, chosen);
            return { .chosen = std::move(chosen) };
        }
    }
    // The candidate list stays COMPLETE here on purpose. Ranking failed to
    // decide, so a person has to; hiding the demoted candidate would offer a
    // menu that does not contain the answer they may want.
    return { .tied = std::move(matches) };
}

std::expected<PackageMatch, std::string>
PackageCatalog::resolve_dependency(const std::string& spec,
                                   const DeclaringRepo& declarer,
                                   const std::string& platform,
                                   std::string_view arch) const {
    const auto parsed = detail_::parse_target_(spec);
    if (parsed.explicitNamespace || declarer.repoName.empty()) {
        // Written in full, it is the package every index has under that name; of its platforms, the declaring one's first.
        if (const auto own = platforms::named(declarer.platform); parsed.platform.empty() && platform.empty())
            if (auto same = resolve_target(spec, own, arch)) return same;
        return resolve_target(spec, platform, arch);
    }
    const auto forArch = arch.empty() ? host_architecture() : std::string(arch);
    auto order = parsed.platform.empty() && platform.empty() ? Config::platforms_for(declarer.platform) : order_(parsed, platform);
    if (parsed.platform.empty() && !platform.empty() && !declarer.platform.empty() && declarer.platform != platform)
        order.insert(order.begin(), declarer.platform);

    // The declaring index, and only it. `forSearch` keeps a candidate whose
    // version could not be selected, so "this index has the name but not the
    // version" stays distinguishable from "this index does not have it".
    const auto& repos = declarer.scope == PackageScope::Project
        ? projectRepos_ : globalRepos_;
    std::vector<PackageMatch> own;
    std::vector<PackageMatch> nameOnly;
    for (const auto& repo : repos) {
        if (repo.spec.name != declarer.repoName) continue;
        // Of the publishers one index has, the index's own comes first (D245).
        const auto first = publishes_(repo, repo.spec.defaultNamespace, parsed.name) ? repo.spec.defaultNamespace
                                                                                     : std::string{};
        for (auto& match : build_matches_(repo, parsed, order, forArch, /*forSearch=*/true, nullptr, first)) {
            (match.version.empty() ? nameOnly : own).push_back(std::move(match));
        }
    }
    own = detail_::dedupe_matches_(std::move(own));
    if (!own.empty()) {
        auto decision = decide_(spec, std::move(own));
        if (decision.chosen) return std::move(*decision.chosen);
        return std::unexpected(format_ambiguous_candidates(spec, decision.tied, removable_indexes_(decision.tied)));
    }
    if (!nameOnly.empty()) {
        // The name binds to this index. Switching to another index's package
        // because this one lacks a version is a provider change nobody asked
        // for -- the shape that put a source tarball under xmake.
        const auto& found = nameOnly.front();
        const auto where = shown_(order);
        return std::unexpected(parsed.version.empty()
            ? std::format("dependency '{}' is {} from '{}', the index that "
                          "declares it, and that package has no build for {}",
                          spec, found.canonicalName, declarer.repoName, where)
            : std::format("dependency '{}' is {} from '{}', the index that "
                          "declares it, and that package has no version "
                          "matching '{}' for {}",
                          spec, found.canonicalName, declarer.repoName,
                          parsed.version, where));
    }

    // Not in the declaring index: the global rule, worded as a dependency.
    auto matches = collect_matches_(spec, order, forArch);
    if (matches.empty()) return resolve_target(spec, platform, forArch);
    auto decision = decide_(spec, std::move(matches));
    if (decision.chosen) return std::move(*decision.chosen);
    return std::unexpected(format_ambiguous_dependency(
        spec, declarer.repoName, decision.tied, removable_indexes_(decision.tied)));
}

std::expected<PackageMatch, std::string> PackageCatalog::local_identity_(const std::string& target) const {
    std::vector<catalog_detail::LocalIdentityRepoView> views;
    views.reserve(projectRepos_.size() + globalRepos_.size());
    const auto append = [&](const std::vector<RepoState>& repos) {
        for (const auto& repo : repos) {
            views.push_back({
                .repoName = repo.spec.name,
                .scope = repo.spec.scope,
                .subIndex = repo.spec.subIndex,
                .index = &repo.index,
                .storeRoot = !repo.spec.store.empty() ? repo.spec.store
                    : (repo.spec.scope == PackageScope::Project ? Config::project_data_dir()
                                                                : Config::global_data_dir()) / "xpkgs",
            });
        }
    };
    append(projectRepos_);
    append(globalRepos_);
    return catalog_detail::resolve_local_identity_from_repos(views, target);
}

std::string PackageCatalog::full_name(const std::string& name, const DeclaringRepo* declarer) const {
    const auto parsed = detail_::parse_target_(name);
    std::set<std::string> own;   // the declaring index's packages of this name
    if (!parsed.explicitNamespace && declarer && !declarer->repoName.empty())
        for (const auto& repo : declarer->scope == PackageScope::Project ? projectRepos_ : globalRepos_) {
            if (repo.spec.name != declarer->repoName) continue;
            auto candidates = repo.index.find_candidates(parsed.name, repo.spec.defaultNamespace);
            if (candidates.empty()) candidates = repo.index.find_candidates(parsed.name, std::nullopt);
            for (const auto& candidate : candidates)
                if (const auto* entry = repo.index.find_entry(repo.index.resolve(candidate))) own.insert(entry->canonicalName);
        }
    if (own.size() == 1) return *own.begin();
    if (!own.empty()) return name;
    // A name written in full may be another name of a package (an entry that refers to one): that package.
    const auto match = local_identity_(name.substr(0, name.find('@')));
    return match ? match->canonicalName : name;
}

std::expected<PackageMatch, std::string> PackageCatalog::resolve_local_identity(const std::string& target) const {
    auto match = local_identity_(target);
    // Announce here too. Self-review caught the asymmetry: this path
    // applied the namespace priority and said nothing, so a bare stamped
    // identity resolved by inventory would have been a SILENT pick -- the
    // one thing the rule must not become, and precisely the objection that
    // justified refusing before it existed.
    if (match) announce_demotion_(target, *match);
    return match;
}

std::vector<PackageMatch> PackageCatalog::search(const std::string& query, const std::string& platform) {
    std::vector<PackageMatch> results;
    std::unordered_set<std::string> seen;
    const auto order = order_({}, platform);

    auto append = [&](std::vector<RepoState>& repos) {
        for (auto& repo : repos) {
            for (auto& raw : repo.index.search(query)) {
                for (auto& match : build_matches_(
                        repo, detail_::parse_target_(raw), order, host_architecture(), true)) {
                    auto key = match.canonicalName + "@" + match.version_key()
                        + ":" + match.repoName;
                    if (seen.insert(key).second) {
                        results.push_back(std::move(match));
                    }
                }
            }
        }
    };

    append(projectRepos_);
    append(globalRepos_);
    return detail_::dedupe_matches_(std::move(results));
}

std::expected<xpkg::Package, std::string> PackageCatalog::load_package(const PackageMatch& match) {
    // Loading a package means starting a Lua state and executing the
    // recipe file. `search()` already does that once per candidate while
    // it builds the matches, so every caller that then asks for the same
    // package pays for a second evaluation of the same file.
    //
    // Keyed by what identifies the file, not by the query that found it.
    // Lifetime is the process: an index that changed underneath a running
    // command would invalidate the matches too, and `rebuild()` clears it.
    const auto key = std::format("{}\x1f{}\x1f{}",
        match.scope == PackageScope::Project ? "p" : "g",
        match.repoName, match.rawName);
    if (const auto cached = packageCache_.find(key);
        cached != packageCache_.end()) {
        return cached->second;
    }

    auto load = [&](std::vector<RepoState>& repos) -> std::expected<xpkg::Package, std::string> {
        for (auto& repo : repos) {
            if (repo.spec.name != match.repoName || repo.spec.scope != match.scope) continue;
            return repo.index.load_package(match.rawName);
        }
        return std::unexpected(std::format("package '{}' not loaded", match.canonicalName));
    };

    auto result = match.scope == PackageScope::Project
        ? load(projectRepos_) : load(globalRepos_);
    if (result) packageCache_.emplace(key, *result);
    return result;
}

void PackageCatalog::mark_installed(const PackageMatch& match, bool installed) {
    auto update = [&](std::vector<RepoState>& repos) {
        for (auto& repo : repos) {
            if (repo.spec.name == match.repoName && repo.spec.scope == match.scope) {
                repo.index.mark_installed(match.rawName, installed);
                return;
            }
        }
    };
    if (match.scope == PackageScope::Project) {
        update(projectRepos_);
    } else {
        update(globalRepos_);
    }
}

} // namespace xlings::xim
