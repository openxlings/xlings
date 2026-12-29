module xlings.core.subos.store_closure;

import std;
import xlings.core.home_config;
import xlings.core.home;
import xlings.core.home_health;
import xlings.core.home.evidence;
import xlings.core.home.layers;
import xlings.core.home.domain_producer_source;
import xlings.core.xvm.owner;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;
import luban.okelf;
import luban.subos.rootfs;
import luban.subos.home_view;
import nlohmann.json;
import xlings.compat.companions;

namespace xlings::subos_root::store_closure {
namespace ev = home::evidence;
namespace source_view = home::domain_producer_source;

Inputs::Inputs() : versions(xvm::empty_version_db()) {
}
Inputs::~Inputs() = default;
Inputs::Inputs(const Inputs& other)
    : home(other.home), scope(other.scope), instance(other.instance), root(other.root),
      versions(other.versions), active(other.active), installed(other.installed),
      logicalHome(other.logicalHome), controlInstance(other.controlInstance) {
}
Inputs& Inputs::operator=(const Inputs& other) {
    if (this != &other) {
        home = other.home;
        scope = other.scope;
        instance = other.instance;
        root = other.root;
        versions = other.versions;
        active = other.active;
        installed = other.installed;
        logicalHome = other.logicalHome;
        controlInstance = other.controlInstance;
    }
    return *this;
}
Inputs::Inputs(Inputs&& other)
    : home(std::move(other.home)), scope(std::move(other.scope)),
      instance(std::move(other.instance)), root(std::move(other.root)),
      versions(std::move(other.versions)), active(std::move(other.active)),
      installed(std::move(other.installed)), logicalHome(std::move(other.logicalHome)),
      controlInstance(std::move(other.controlInstance)) {
}
Inputs& Inputs::operator=(Inputs&& other) {
    if (this != &other) {
        home = std::move(other.home);
        scope = std::move(other.scope);
        instance = std::move(other.instance);
        root = std::move(other.root);
        versions = std::move(other.versions);
        active = std::move(other.active);
        installed = std::move(other.installed);
        logicalHome = std::move(other.logicalHome);
        controlInstance = std::move(other.controlInstance);
    }
    return *this;
}

namespace {
bool within(const fs::path& root, const fs::path& path) {
    const auto relative = path.lexically_relative(root);
    return path == root ||
           (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..");
}
bool opted_in(const xvm::WorkspaceInstalled& installed, const std::string& target,
              const std::string& key) {
    const auto it = installed.find(target);
    return it != installed.end() && std::ranges::find(it->second, key) != it->second.end();
}
} // namespace

std::expected<Closure, std::string> collect(const Inputs& inputs) {
    try {
        std::error_code ec;
        const auto canonicalHome = fs::canonical(inputs.home, ec);
        if (ec)
            return std::unexpected("root closure home is unreadable: " + inputs.home.string());
        auto installed = inputs.installed;
        for (const auto& [target, key] : inputs.active) {
            auto& versions = installed[target];
            if (std::ranges::find(versions, key) == versions.end())
                versions.push_back(key);
        }
        auto mapping = source_view::read();
        if (!mapping)
            return std::unexpected(mapping.error());
        std::map<fs::path, ev::OwnedPayload> allowed;
        std::map<fs::path, fs::path> guestHomes;
        std::map<std::pair<fs::path, std::string>, SourceScope> sources;
        std::set<std::pair<std::string, std::string>> checked;
        xvm::BindingSelectionResolver resolver(inputs.versions);
        for (const auto& [target, keys] : installed) {
            for (const auto& key : keys) {
                if (checked.contains({target, key}))
                    continue;
                auto selection = resolver.resolve(target, key);
                if (!selection)
                    return std::unexpected(selection.error().message);
                for (const auto& [member, memberKey] : selection->members) {
                    // A member this scope never took is not its: not projected.
                    // Systems sharing a home's store see a release as its
                    // latest registration has it -- one installed again at a
                    // later revision may name a member this one never had.
                    if (!opted_in(installed, member, memberKey))
                        continue;
                    const auto* data = xvm::get_vdata(inputs.versions, member, memberKey);
                    const auto owner = xvm::recorded_owner(inputs.versions, member, memberKey);
                    if (!data || !owner)
                        return std::unexpected(
                            member + ": root closure needs a formal package registration");
                    const auto sourceHome =
                        data->sourceHome.empty() ? canonicalHome : fs::path(data->sourceHome);
                    const auto recordedHome =
                        inputs.logicalHome.empty() ? canonicalHome : inputs.logicalHome;
                    fs::path expanded = xvm::expand_path(data->path, recordedHome.string());
                    if (data->sourceHome.empty() &&
                        within(recordedHome, expanded.lexically_normal()))
                        expanded = canonicalHome /
                                   expanded.lexically_normal().lexically_relative(recordedHome);
                    auto executionHome = data->sourceHome.empty()
                                             ? std::expected<fs::path, std::string>(canonicalHome)
                                             : source_view::execution_home(sourceHome);
                    if (!executionHome)
                        return std::unexpected(executionHome.error());
                    const bool mappedSource = !data->sourceHome.empty() && *mapping &&
                                              (**mapping).physicalHome == sourceHome;
                    if (mappedSource) {
                        auto mapped = source_view::map_path(**mapping, expanded.lexically_normal(),
                                                            *executionHome);
                        if (!mapped)
                            return std::unexpected(mapped.error());
                        expanded = *mapped;
                    }
                    if (!data->sourceHome.empty() && *executionHome == canonicalHome)
                        return std::unexpected(
                            member + ": borrowed source must be distinct from the owning home");
                    auto physical = ev::physical_store_root(*executionHome, expanded);
                    if (!physical)
                        return std::unexpected(physical.error());
                    if (*owner != physical->coordinate)
                        return std::unexpected(
                            member +
                            ": root registration contradicts its physical package provider");
                    if (!data->sourceHome.empty()) {
                        if (data->sourceScope.empty())
                            return std::unexpected(member + ": missing borrowed source scope");
                        auto source =
                            home::layers::read_source_snapshot(sourceHome, data->sourceScope);
                        if (!source)
                            return std::unexpected(source.error());
                        auto proof = home::layers::plan_borrow(*source, {}, member, memberKey);
                        if (!proof || proof->requestedPayload != physical->root)
                            return std::unexpected(
                                member + ": borrowed source no longer proves this payload");
                    }
                    if (data->sourceHome.empty()) {
                        physical->recordedHome = recordedHome;
                        guestHomes[physical->root] = recordedHome;
                    } else {
                        physical->recordedHome = physical->home;
                        const auto guest = mappedSource ? (**mapping).logicalHome : physical->home;
                        guestHomes[physical->root] = guest;
                        auto& source = sources[{physical->home, data->sourceScope}];
                        source.physicalHome = sourceHome;
                        source.executionHome = physical->home;
                        source.guestHome = guest;
                        source.scope = data->sourceScope;
                        auto& keys = source.installed[member];
                        if (std::ranges::find(keys, memberKey) == keys.end())
                            keys.push_back(memberKey);
                    }
                    allowed[physical->root] = std::move(*physical);
                    checked.insert({member, memberKey});
                }
            }
        }
        auto recorded_source =
            [&](const fs::path& path) -> std::expected<ev::OwnedPayload, std::string> {
            for (const auto& [root, authority] : allowed) {
                auto physicalPath = path.lexically_normal();
                if (!authority.recordedHome.empty() && within(authority.recordedHome, physicalPath))
                    physicalPath =
                        authority.home / physicalPath.lexically_relative(authority.recordedHome);
                if (*mapping && authority.home == (**mapping).recordedHome &&
                    within((**mapping).logicalHome, physicalPath))
                    physicalPath =
                        authority.home / physicalPath.lexically_relative((**mapping).logicalHome);
                const auto actual = fs::canonical(physicalPath, ec);
                if (!ec && within(root, actual))
                    return authority;
                ec.clear();
            }
            return std::unexpected(path.string() +
                                   ": recorded runtime dependency is not opted into this root "
                                   "scope; run owner install --reconfig");
        };
        std::map<fs::path, unsigned> visited;
        std::function<std::expected<void, std::string>(const ev::OwnedPayload&)> visit;
        visit = [&](const ev::OwnedPayload& authority) -> std::expected<void, std::string> {
            auto& state = visited[authority.root];
            if (state == 1)
                return std::unexpected(authority.root.string() +
                                       ": cyclic checked runtime evidence");
            if (state == 2)
                return {};
            if (visited.size() > 4096)
                return std::unexpected("root closure exceeds 4096 payloads");
            state = 1;
            auto resolution = ev::read_checked_resolution(authority, recorded_source);
            if (!resolution)
                return std::unexpected(resolution.error());
            for (const auto& dependency : resolution->dependencies) {
                auto nested = visit(dependency.payload);
                if (!nested)
                    return nested;
            }
            state = 2;
            return {};
        };
        for (const auto& [root, authority] : allowed) {
            auto resolution = visit(authority);
            if (!resolution)
                return std::unexpected(resolution.error());
        }
        Closure result;
        for (const auto& [root, authority] : allowed) {
            result.payloads.push_back(root);
            const auto guestHome = guestHomes.at(root);
            result.mounts.push_back({root, guestHome / root.lexically_relative(authority.home),
                                     authority.home, guestHome});
        }
        for (auto& [identity, source] : sources)
            result.sources.push_back(std::move(source));
        auto permitted_elf_path = [&](const fs::path& path) {
            // The environment's runtime indirection (part 3 §4): a root
            // carries its own in its generation, mounted there.
            for (const auto& mount : result.mounts)
                if (within(mount.guestHome / "abi", path.lexically_normal())) return true;
            for (const auto& mount : result.mounts) {
                auto candidate = path.lexically_normal();
                if (within(mount.destination, candidate))
                    candidate = mount.source / candidate.lexically_relative(mount.destination);
                const auto actual = fs::weakly_canonical(candidate, ec);
                if (!ec && within(mount.source, actual))
                    return true;
                ec.clear();
            }
            return false;
        };
        for (const auto& root : result.payloads) {
            for (auto it = fs::recursive_directory_iterator(root, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec))
                    continue;
                // A link into another payload is that payload's file: checked
                // as its own when it is in this closure, and not there in the
                // root when it is not (libglvnd's lib/glx-vendor, which the
                // graphics stack fills per host with Mesa's and NVIDIA's).
                if (it->is_symlink(ec)) {
                    const auto target = fs::canonical(it->path(), ec);
                    if (!ec && !within(root, target))
                        continue;
                    ec.clear();
                }
                const auto file = it->path();
                if (!luban::okelf::is_elf(file))
                    continue;
                const auto info = luban::okelf::read(file);
                if (!info)
                    return std::unexpected(file.string() + ": cannot verify ELF runtime paths");
                if (!info->interpreter.empty()) {
                    const fs::path interpreter(info->interpreter);
                    const bool rootLoader = interpreter == "/lib64/ld-linux-x86-64.so.2" ||
                                            interpreter == "/lib/ld-linux-aarch64.so.1";
                    if (!rootLoader && !permitted_elf_path(interpreter))
                        return std::unexpected(
                            file.string() + ": ELF interpreter " + info->interpreter +
                            " is outside its checked root closure");
                }
                for (auto search : info->searchPaths) {
                    for (const auto token : {"${ORIGIN}", "$ORIGIN"}) {
                        std::size_t position;
                        while ((position = search.find(token)) != std::string::npos)
                            search.replace(position, std::string_view(token).size(),
                                           file.parent_path().string());
                    }
                    const fs::path directory(search);
                    if (directory == "/usr/lib" || directory == "/usr/lib64" ||
                        directory == "/lib" || directory == "/lib64")
                        continue;
                    if (!directory.is_absolute() || search.find('$') != std::string::npos ||
                        !permitted_elf_path(directory))
                        return std::unexpected(
                            file.string() +
                            ": ELF search path is outside its recorded root closure: " + search);
                }
            }
            if (ec)
                return std::unexpected(root.string() +
                                       ": cannot inspect payload runtime paths: " + ec.message());
        }
        for (const auto& path : {canonicalHome / ".xlings.json", canonicalHome / ".xlings-home"}) {
            const auto status = fs::symlink_status(path, ec);
            if (status.type() == fs::file_type::not_found) {
                ec.clear();
                continue;
            }
            if (ec || !fs::is_regular_file(status))
                return std::unexpected(path.string() +
                                       ": root metadata is not a readable regular file");
            result.metadata.push_back(path);
        }
        const auto config = canonicalHome / "config/subos" / inputs.scope;
        const auto configStatus = fs::symlink_status(config, ec);
        if (configStatus.type() != fs::file_type::not_found ||
            (ec && ec != std::errc::no_such_file_or_directory)) {
            if (ec || !fs::is_directory(configStatus))
                return std::unexpected(config.string() +
                                       ": root policy metadata is not a real directory");
            const auto policy = config / "policy.json";
            const auto status = fs::symlink_status(policy, ec);
            if (status.type() != fs::file_type::not_found ||
                (ec && ec != std::errc::no_such_file_or_directory)) {
                if (ec || !fs::is_regular_file(status))
                    return std::unexpected(policy.string() + ": root policy is not a regular file");
                result.metadata.push_back(policy);
            }
        }
        // The generation it is at, when its presenter has committed one (a plan for the next one
        // is made before it).
        if (auto generation = luban::subos::rootfs::current(inputs.instance)) {
            if (auto valid = luban::subos::rootfs::validate_generation(inputs.instance, *generation);
                !valid)
                return std::unexpected(valid.error());
            result.generation = *generation;
            const auto path = inputs.instance / std::string(luban::subos::rootfs::kGenerations) /
                              std::to_string(*generation) / "usr";
            result.generationUsr = fs::canonical(path, ec);
            if (ec)
                return std::unexpected("root generation is unreadable");
        }
        return result;
    } catch (const std::exception& error) {
        return std::unexpected("cannot collect root store closure: " + std::string(error.what()));
    }
}
std::expected<Inputs, std::string> read_scope(const fs::path& home, const std::string& scope,
                                              const fs::path& root) {
    auto snapshot = home::layers::read_snapshot(home, scope);
    if (!snapshot)
        return std::unexpected(snapshot.error());
    Inputs inputs;
    inputs.home = snapshot->home;
    inputs.scope = snapshot->scope;
    inputs.instance = luban::subos::HomeView{snapshot->home}.instance(snapshot->scope);
    inputs.root = root;
    inputs.versions = std::move(snapshot->versions);
    inputs.active = std::move(snapshot->workspace.active);
    inputs.installed = std::move(snapshot->workspace.installed);
    return inputs;
}

namespace {
using json = nlohmann::json;

void filter_versions_(json& versions, const xvm::WorkspaceInstalled& installed) {
    for (auto target = versions.begin(); target != versions.end();) {
        const auto selected = installed.find(target.key());
        if (selected == installed.end()) {
            target = versions.erase(target);
            continue;
        }
        auto& entries = target.value().at("versions");
        for (auto version = entries.begin(); version != entries.end();) {
            if (std::ranges::find(selected->second, version.key()) == selected->second.end())
                version = entries.erase(version);
            else
                ++version;
        }
        ++target;
    }
}

json bind_(const fs::path& home, const fs::path& source, const fs::path& destination) {
    return {{"op", "bind"}, {"home", home.string()}, {"source", source.string()},
            {"destination", destination.string()}};
}

json document_(const fs::path& home, const fs::path& destination, json value) {
    return {{"op", "document"}, {"home", home.string()}, {"destination", destination.string()},
            {"value", std::move(value)}};
}
} // namespace

json owner_of(const Inputs& inputs) {
    return {{"home", inputs.home.string()}, {"scope", inputs.scope}, {"instance", inputs.instance.string()},
            {"root", inputs.root.string()}, {"logical_home", inputs.logicalHome.string()},
            {"control_instance", inputs.controlInstance.string()}};
}

std::expected<Inputs, std::string> inputs_of(const json& owner) {
    try {
        auto inputs = read_scope(owner.at("home").get<std::string>(), owner.at("scope").get<std::string>(),
                                 owner.at("root").get<std::string>());
        if (!inputs) return inputs;
        if (fs::path(owner.at("instance").get<std::string>()) != inputs->instance)
            return std::unexpected("root refresh owner identity changed");
        inputs->logicalHome = owner.value("logical_home", std::string{});
        inputs->controlInstance = owner.value("control_instance", std::string{});
        return inputs;
    } catch (const std::exception& error) {
        return std::unexpected("the root view's owner is not a scope: " + std::string(error.what()));
    }
}

std::expected<json, std::string> view_plan(const Inputs& inputs) {
    auto closure = collect(inputs);
    if (!closure) return std::unexpected(closure.error());
    try {
        std::error_code ec;
        const auto physicalHome = fs::canonical(inputs.home);
        const auto guestHome = inputs.logicalHome.empty() ? physicalHome : inputs.logicalHome;
        if (!guestHome.is_absolute() || guestHome.lexically_normal() != guestHome)
            return std::unexpected("root view logical home must be a normalized absolute path");
        auto owner = owner_of(inputs);
        owner["home"] = physicalHome.string();
        json plan{{"schema", 1}, {"owner", std::move(owner)}, {"scope", inputs.scope},
                  {"stage", (physicalHome / "run/subos" / inputs.scope).string()},
                  {"instance", inputs.instance.string()},
                  // What a home looks like where the root sees one: its directories, empty.
                  {"skeleton", {"data/xpkgs", "subos", "config", "logs", "run", "state", "bin", "abi"}},
                  {"homes", json::array()}, {"mounts", json::array()}, {"steps", json::array()}};
        auto& steps = plan["steps"];
        for (const auto& m : closure->mounts)
            plan["mounts"].push_back({{"source", m.source.string()}, {"destination", m.destination.string()}});

        std::set<fs::path> homes{guestHome};
        for (const auto& payload : closure->mounts) homes.insert(payload.guestHome);
        auto mapping = home::domain_producer_source::read();
        if (!mapping) return std::unexpected(mapping.error());
        auto system = home::read_system_layer();
        if (!system) return std::unexpected(system.error());
        if (*system && **system != physicalHome) homes.insert(**system);
        for (const auto& source : closure->sources) homes.insert(source.executionHome);
        const fs::path context(home::domain_producer_source::CONTEXT_FILE);
        if (*mapping) {
            homes.insert((**mapping).recordedHome);
            homes.insert(context.parent_path());
        }
        for (const auto& h : homes) plan["homes"].push_back(h.string());

        std::map<fs::path, fs::path> slots;
        for (const auto& payload : closure->mounts) {
            const auto [slot, inserted] = slots.emplace(payload.destination, payload.source);
            if (!inserted && slot->second != payload.source)
                return std::unexpected("two physical payloads claim the same root slot: " +
                                       payload.destination.string());
            if (inserted) steps.push_back(bind_(payload.guestHome, payload.source, payload.destination));
            if (payload.home != payload.guestHome) {
                steps.push_back(bind_(payload.home, payload.source, payload.source));
                const auto record = payload.source / ".xlings-resolution.json";
                steps.push_back(bind_(payload.home, record, record));
                steps.push_back(bind_(payload.guestHome, record, payload.destination / ".xlings-resolution.json"));
            }
        }

        std::map<fs::path, xvm::WorkspaceInstalled> sourceInstalled;
        for (const auto& source : closure->sources)
            for (const auto& [target, keys] : source.installed) {
                auto& selected = sourceInstalled[source.executionHome][target];
                for (const auto& key : keys)
                    if (std::ranges::find(selected, key) == selected.end()) selected.push_back(key);
            }
        if (*mapping) {
            const auto alias = (**mapping).recordedHome;
            sourceInstalled.try_emplace(alias);
            steps.push_back(bind_(context.parent_path(), context, context));
            steps.push_back(bind_(alias, alias / ".xlings-home", alias / ".xlings-home"));
        }
        for (const auto& [sourceHome, selected] : sourceInstalled) {
            auto primary = home_health::known(sourceHome);
            if (!primary) return std::unexpected(primary.error());
            auto versions = load_versions_json(sourceHome).value_or(json::object());
            filter_versions_(versions, selected);
            (*primary)["versions"] = std::move(versions);
            primary->erase("dbIndex");
            primary->erase("knownProjects");
            steps.push_back(document_(sourceHome, sourceHome / ".xlings.json", std::move(*primary)));
            const auto marker = sourceHome / ".xlings-home";
            if (!*mapping || sourceHome != (**mapping).recordedHome) steps.push_back(bind_(sourceHome, marker, marker));
        }
        for (const auto& source : closure->sources) {
            const auto path = luban::subos::HomeView{source.executionHome}.instance(source.scope) / ".xlings.json";
            auto document = home::read_json_for_update(path);
            if (!document) return std::unexpected(document.error());
            auto held = subos_selection(source.executionHome, luban::subos::HomeView{source.executionHome}.instance(source.scope));
            if (!held) return std::unexpected(held.error());
            // The root's own xlings makes its records of what it is given here.
            auto& workspace = (*document)["workspace"] = xvm::subos_workspace_to_json(std::move(*held).value_or(xvm::SubosWorkspace{}));
            for (auto target = workspace.begin(); target != workspace.end();) {
                const auto selected = source.installed.find(target.key());
                if (selected == source.installed.end()) {
                    target = workspace.erase(target);
                    continue;
                }
                target.value()["installed"] = selected->second;
                if (target.value().contains("active") &&
                    std::ranges::find(selected->second, target.value()["active"].get<std::string>()) ==
                        selected->second.end())
                    target.value().erase("active");
                ++target;
            }
            steps.push_back(document_(source.executionHome, path, std::move(*document)));
        }

        // The instance as the root sees it, with its generation's /usr and the root's own mounts.
        const auto guestInstance = luban::subos::HomeView{guestHome}.instance(inputs.scope);
        steps.push_back({{"op", "instance"}, {"home", guestHome.string()}, {"destination", guestInstance.string()}});
        const auto skeletonInstance = [&](std::string_view name) {
            return luban::subos::HomeView{fs::path{}}.instance(name).relative_path();
        };
        if (inputs.scope != "default")
            steps.push_back({{"op", "link"}, {"home", guestHome.string()},
                             {"path", skeletonInstance("default").string()}, {"target", inputs.scope}});
        steps.push_back({{"op", "link"}, {"home", guestHome.string()},
                         {"path", skeletonInstance("current").string()}, {"target", inputs.scope}});

        // etc: what a package places into the system (ca-certificates' bundle, the files a recipe
        // declares), which the root's /etc links name.
        for (const auto name : {"usr", "lib", "bin", "share", "etc"}) {
            const auto source = inputs.instance / name;
            const auto status = fs::symlink_status(source, ec);
            if (status.type() == fs::file_type::not_found) continue;
            steps.push_back(bind_(guestHome, source, guestInstance / name));
        }
        // The entry, and the programs an older archive placed beside it (projected into every root):
        // what the root's links name.
        auto beside = compat::companions::v2026_12::beside_the_entry(physicalHome / "bin");
        beside.insert(beside.begin(), "xlings");
        for (const auto& program : beside) {
            const auto entry = physicalHome / "bin" / program;
            const auto entryStatus = fs::symlink_status(entry, ec);
            if (entryStatus.type() != fs::file_type::not_found)
                steps.push_back(bind_(guestHome, fs::canonical(entry), guestHome / "bin" / program));
        }

        auto primary = home_health::known(physicalHome);
        if (!primary) return std::unexpected(primary.error());
        auto versions = xvm::versions_to_json(inputs.versions);
        auto installed = inputs.installed;
        for (const auto& [target, version] : inputs.active) {
            auto& keys = installed[target];
            if (std::ranges::find(keys, version) == keys.end()) keys.push_back(version);
        }
        filter_versions_(versions, installed);
        (*primary)["versions"] = std::move(versions);
        primary->erase("dbIndex");
        primary->erase("knownProjects");
        (*primary)["activeSubos"] = inputs.scope;
        steps.push_back(document_(guestHome, guestHome / ".xlings.json", std::move(*primary)));

        auto workspace = home::read_json_for_update(inputs.instance / ".xlings.json");
        if (!workspace) return std::unexpected(workspace.error());
        steps.push_back(document_(guestHome, guestInstance / ".xlings.json", std::move(*workspace)));
        for (const auto& source : closure->metadata) {
            if (source == physicalHome / ".xlings.json") continue;
            steps.push_back(bind_(guestHome, source, guestHome / source.lexically_relative(physicalHome)));
        }
        // The home's package index, read-only: inside, every query has it; an install goes
        // through the broker, which syncs it here.
        for (fs::directory_iterator it(physicalHome / "data", ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().string();
            if (!name.starts_with("xim-pkgindex") && name != "xim-index-repos") continue;
            if (std::error_code dec; !it->is_directory(dec) || it->is_symlink(dec)) continue;
            steps.push_back(bind_(guestHome, it->path(), guestHome / "data" / name));
        }
        return plan;
    } catch (const std::exception& error) {
        return std::unexpected("cannot plan the root view: " + std::string(error.what()));
    }
}

} // namespace xlings::subos_root::store_closure
