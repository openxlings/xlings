module xlings.core.xvm.owner;

import std;
import xlings.core.platforms;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;

namespace xlings::xvm {

std::vector<InstallCoordinate>
owner_candidates(const VersionDB& db,
                 const std::string& target,
                 const std::string& version) {
    std::vector<InstallCoordinate> candidates;
    const auto push = [&](InstallCoordinate coord) {
        if (coord.empty() || coord.version.empty()) return;
        if (std::ranges::find(candidates, coord) != candidates.end()) return;
        candidates.push_back(std::move(coord));
    };
    // A target/version pair as stored becomes a coordinate by moving the
    // namespace from the version onto the front.
    const auto from_entry = [](const std::string& name,
                               const std::string& versionKey) {
        const auto [ns, bare] = parse_ns_version(versionKey);
        return InstallCoordinate{.ns = ns, .package = name, .version = bare};
    };

    const VData* data = nullptr;
    if (const auto infoIt = db.find(target); infoIt != db.end()) {
        if (const auto dataIt = infoIt->second.versions.find(version);
            dataIt != infoIt->second.versions.end()) {
            data = &dataIt->second;
        }
    }

    if (data && data->bindingGroup) {
        // `provider` is stored canonically ("xim:llvm"), so it already carries
        // its namespace and must not be given a second one.
        const auto& group = *data->bindingGroup;
        const auto colon = group.provider.find(':');
        InstallCoordinate coord;
        if (colon == std::string::npos) {
            coord.package = group.provider;
        } else {
            coord.ns      = group.provider.substr(0, colon);
            coord.package = group.provider.substr(colon + 1);
        }
        coord.version = strip_namespace(group.providerVersion);
        push(std::move(coord));
    }

    if (data) {
        if (auto fromPath = coordinate_from_payload_path(data->path)) {
            push(std::move(*fromPath));
        }
    }

    push(from_entry(target, version));

    if (auto selection = resolve_binding_selection(db, target, version)) {
        for (const auto& [memberTarget, memberVersion] : selection->members) {
            if (memberTarget == target) continue;
            if (!is_binding_root(db, memberTarget, memberVersion)) continue;
            push(from_entry(memberTarget, memberVersion));
            if (const auto memberInfoIt = db.find(memberTarget);
                memberInfoIt != db.end()) {
                const auto memberDataIt =
                    memberInfoIt->second.versions.find(memberVersion);
                if (memberDataIt != memberInfoIt->second.versions.end()) {
                    if (auto fromPath = coordinate_from_payload_path(
                            memberDataIt->second.path)) {
                        push(std::move(*fromPath));
                    }
                }
            }
        }
    }

    return candidates;
}

std::optional<InstallCoordinate>
recorded_owner(const VersionDB& db,
               const std::string& target,
               const std::string& version) {
    const auto infoIt = db.find(target);
    if (infoIt == db.end()) return std::nullopt;
    const auto dataIt = infoIt->second.versions.find(version);
    return dataIt == infoIt->second.versions.end() ? std::nullopt : recorded_owner(dataIt->second);
}

std::optional<InstallCoordinate> recorded_owner(const VData& data) {
    // 1. the recorded provider -- written by every current client.
    if (data.bindingGroup) {
        const auto& group = *data.bindingGroup;
        const auto colon = group.provider.find(':');
        InstallCoordinate coord;
        if (colon == std::string::npos) {
            coord.package = group.provider;
        } else {
            coord.ns      = group.provider.substr(0, colon);
            coord.package = group.provider.substr(colon + 1);
        }
        coord.version = strip_namespace(group.providerVersion);
        if (!coord.empty() && !coord.version.empty()) return coord;
    }
    // 2. the payload path the installer recorded; it carries the identity.
    if (auto fromPath = coordinate_from_payload_path(data.path);
        fromPath && !fromPath->empty() && !fromPath->version.empty()) {
        return fromPath;
    }
    return std::nullopt;
}

InstallCoordinate package_of(const VersionDB& db, const std::string& target, const std::string& key) {
    InstallCoordinate out;
    if (auto recorded = recorded_owner(db, target, key)) {
        out = std::move(*recorded);
    } else {
        const auto* data = get_vdata(db, target, key);
        out.package = target;
        out.version = strip_namespace(key);
        if (data) out.ns = record_namespace(key, *data);
        else out.ns = get_namespace(key);
        auto of = platforms::split(out.version);
        if (const auto suffix = data ? "-" + data->flavor : std::string{};
            suffix.size() > 1 && of.version.ends_with(suffix)) {
            of.version.resize(of.version.size() - suffix.size());
            out.version = platforms::key(of.platform, of.version);
        }
    }
    if (out.ns.empty()) out.ns = kDefaultNamespace;
    return out;
}

std::string key_of_package(const VersionDB& db, const std::string& target, std::string_view package,
                           std::string_view version) {
    const auto* info = get_vinfo(db, target);
    if (!info) return {};
    const auto wanted = normalized_package(package);
    for (const auto& [key, _] : info->versions) {
        const auto of = package_of(db, target, key);
        if (of.version == version && normalized_package(of.ns + ":" + of.package) == wanted)
            return representative_version_key(db, target, key);
    }
    return {};
}

std::optional<std::pair<std::string, std::string>>
registration_of_package(const VersionDB& db, std::string_view package, std::string_view version) {
    const auto of = [&](const std::string& target) -> std::optional<std::pair<std::string, std::string>> {
        auto key = key_of_package(db, target, package, version);
        return key.empty() ? std::nullopt : std::optional(std::pair{target, std::move(key)});
    };
    if (auto own = of(std::string(package.substr(package.rfind(':') + 1)))) return own;
    for (const auto& [target, _] : db)
        if (auto one = of(target)) return one;
    return std::nullopt;
}

std::vector<NamedPackage> packages_named(const VersionDB& db, const WorkspaceInstalled& installed, const Workspace& active,
                                         std::span<const std::string> configured, const std::string& name) {
    std::map<std::string, NamedPackage> found;
    const auto take = [&](std::string id, std::string version) -> NamedPackage& {
        auto& package = found[id];
        package.id = std::move(id);
        if (!std::ranges::contains(package.versions, version)) package.versions.push_back(std::move(version));
        return package;
    };
    const auto serving = get_active_version(active, name);
    // An entry that names no record may be the other spelling of one; one of no record at all still says what the
    // scope took in: its namespace, and this name.
    const auto record = [&](const std::string& entry) {
        const auto key = has_version(db, name, entry) ? entry : resolve_exact_version_key(db, name, entry).value_or(entry);
        const auto of = package_of(db, name, key);
        if (of.package != name) return;   // another package's command of this name
        auto& package = take(normalized_package(of.ns + ":" + of.package), of.version);
        if (entry == serving) package.active = of.version;
    };
    if (const auto it = installed.find(name); it != installed.end()) std::ranges::for_each(it->second, record);
    // What a declaration writes for a version (`^16`, one not installed yet) names no record, and nothing was taken in.
    if (has_version(db, name, serving)) record(serving);
    for (const auto& identity : configured)
        if (const auto of = coordinate_from_identity(identity); of && of->package == name)
            take(normalized_package(of->ns.empty() ? of->package : of->ns + ":" + of->package), of->version);
    std::vector<NamedPackage> out;
    for (auto& [_, package] : found) {
        std::ranges::sort(package.versions, version_key_greater);
        out.push_back(std::move(package));
    }
    std::ranges::stable_partition(out, [](const NamedPackage& p) { return !p.id.contains(':'); });
    return out;
}

const NamedPackage* bare_choice(std::span<const NamedPackage> packages) {
    if (packages.empty()) return nullptr;
    const auto& first = packages.front();
    return packages.size() == 1 || !first.id.contains(':') ? &first : nullptr;
}

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::xvm {

[[nodiscard]] bool
payload_path_names_another_package(std::string_view payloadPath,
                                   std::string_view ns,
                                   std::string_view package) {
    // The version is deliberately NOT compared. The caller has already
    // resolved a version through the DB, and a payload path under a different
    // version of the SAME package is that package's business -- the question
    // here is only whether the identity matches.
    auto coord = coordinate_from_payload_path(payloadPath);
    if (!coord) return false;          // unparseable proves nothing; see header
    return coord->ns != ns || coord->package != package;
}

} // namespace xlings::xvm
