module xlings.core.xim.installer;

import xlings.core.xim.lua_boundary;
import xlings.core.xim.hook_context;
import std;
import xlings.core.xim.stages;
import luban.journal;
import mcpplibs.xpkg;
import mcpplibs.xpkg.loader;
import mcpplibs.xpkg.compat;
import mcpplibs.xpkg.executor;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.compatibility;
import xlings.core.xim.machine_rule;
import xlings.core.xim.build_paths;
import xlings.core.xim.payload;
import xlings.core.xim.retention;
import xlings.core.xim.install_state;
import xlings.core.xim.host_facts;
import xlings.core.xim.index;
import xlings.core.xim.catalog;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.archives;
import xlings.core.xim.completion_adapters;
import xlings.core.log;
import luban.platform;
import luban.platform.target;
import mcpplibs.os;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.system;
import xlings.core.view.scope;
import xlings.core.home;
import xlings.core.home.layers;
import xlings.core.home.evidence;
import xlings.core.home.domain_producer_source;
import xlings.core.semver;
import xlings.core.entry_binary;
import xlings.core.elf_same_source;
import xlings.core.closure_check;
import xlings.core.abi;
import nlohmann.json;
import xlings.core.xself;
import xlings.core.xself.scope_change;
import xlings.core.xvm.types;
import xlings.core.xvm.slice;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import xlings.core.xvm.bindings;
import xlings.core.xvm.removal;
import xlings.core.xvm.registration;
import xlings.core.xvm.materialize;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.runner;
import xlings.core.platforms;
import xlings.core.xvm.errors;
import xlings.core.xvm.inspect;
import luban.subos.manifest;
import luban.subos.tools;
import xlings.core.profile;
import xlings.core.xvm.commands;
import xlings.core.xvm.shim;
import xlings.core.xim.libxpkg.types.script;
import xlings.core.xim.libxpkg.types.subos;
import luban.runtime.cancellation;
import luban.subos.home_view;
import xlings.core.diag;


namespace xlings::xim {

namespace detail_ {

// The registrations a scope's writer replaces, read for the update. A project's state that cannot
// be read is derived: each package it registered is in the store, and the install that wants one
// registers it again without a download. So it is moved aside, said once, and rebuilt from empty,
// where before every install into the project failed and named no file. The home's own file is
// never moved: it also holds the mirror, the SubOS registry and the known projects.
std::expected<nlohmann::json, std::string> read_versions_for_update_(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    auto read = home::read_json_for_update(path);
    if (read || path.empty() || path != Config::project_state_path()) return read;
    // A file that is there and is not a JSON object; one this user cannot read is not data gone bad.
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || !luban::platform::read_file(path)) return read;
    auto aside = path;
    aside += ".unreadable";
    fs::remove(aside, ec);
    fs::rename(path, aside, ec);
    if (ec) return read;
    diag::emit({
        .level   = diag::Level::Note,
        .code    = "scope.state_rebuilt",
        .summary = std::format("{} could not be read; it is kept as {} and rebuilt as installs register their packages again",
                               Config::display_path(path.string()), aside.filename().string()),
        .source  = Config::display_path(path.string()),
        .facts   = { { "reason", read.error() } },
    });
    return nlohmann::json::object();
}

// Every scope of the home that can pin a payload: its SubOS and the projects that installed through it, whichever scope
// the command acts on. A side read alone has twice deleted what the other used: a package a project had from the store
// went with a `remove` in the home, and one project's with a `remove` in another.
//
// Erring toward the union can only keep a payload too long, which `xlings self clean` ends (it reads the same scopes).
// The opposite error deletes something in use, and cannot be undone from the scope it broke.
VersionUsers version_users_(const std::string& target, const std::string& version, const xvm::InstallCoordinate& package,
                            const std::filesystem::path& excludePath) {
    namespace fs = std::filesystem;
    VersionUsers out;
    const auto canonical = [](const fs::path& path) {
        std::error_code ec;
        return fs::weakly_canonical(path, ec);
    };
    const auto own = excludePath.empty() ? fs::path{} : canonical(excludePath);
    // Both spellings of a key name the same record (xvm::version_key_matches);
    // installed[] pins the payload as hard as active does. A key whose record
    // is another package's of the same version uses that one's payload; one
    // that no record proves may be this one.
    // `state`: a project's own registrations, before the home's.
    const auto matches = [&](const std::string& stored, const xvm::VersionDB& state) {
        if (version.empty() || !xvm::version_key_matches(version, stored)) return false;
        auto of = xvm::recorded_owner(state, target, stored);
        if (!of) of = xvm::recorded_owner(Config::global_versions(), target, stored);
        return !of || package.empty() || of->same_as(package);
    };
    const auto recorded = [&](const auto& configured) {
        const auto of = xvm::coordinate_from_identity(configured.first);
        return of && of->same_as(package);
    };
    const auto uses = [&](const xvm::SubosWorkspace& workspace, const xvm::VersionDB& state) {
        if (std::ranges::any_of(workspace.configured, recorded)) return true;
        if (const auto it = workspace.active.find(target); it != workspace.active.end() && matches(it->second, state)) return true;
        const auto it = workspace.installed.find(target);
        return it != workspace.installed.end()
            && std::ranges::any_of(it->second, [&](const std::string& stored) { return matches(stored, state); });
    };
    const auto add = [&](const fs::path& file, std::string name, const xvm::SubosWorkspace& workspace, const xvm::VersionDB& state) {
        if (canonical(file) == own || !uses(workspace, state) || std::ranges::contains(out.users, name)) return;
        out.users.push_back(std::move(name));
    };

    // An unreadable scope "might still use it" (the controller ruling of 2026.9.12, see is_version_referenced_anywhere_):
    // recorded, and the scan continues. Not this command's own: what it detaches from there it has read already.
    const auto& home = Config::paths().homeDir;
    std::vector<std::string> unreadable;
    for (const auto& subos : profile::load_subos_snapshots(home, &unreadable))
        add(subos.dir / ".xlings.json", subos.name, subos.workspace, Config::global_versions());
    for (auto& name : unreadable) {
        if (canonical(::luban::subos::HomeView{home}.subos_root() / name / ".xlings.json") == own) continue;
        out.unreadable.push_back({name, std::format("xlings self doctor --subos {}", name)});
    }
    const auto places = Config::project_places();
    const auto projects = profile::load_project_snapshots(home, places);
    for (const auto& project : projects.readable) {
        const auto name = std::format("project {}", project.place.root.string());
        add(project.file, project.environment.empty() ? name : std::format("{} (subos {})", name, project.environment),
            project.workspace, project.versions);
    }
    for (const auto& place : projects.unreadable) {
        if (canonical(place.state_file()) == own) continue;
        out.unreadable.push_back({std::format("project {}", place.root.string()),
                                  std::format("cd {} && xlings install", place.root.string())});
    }
    return out;
}

bool is_version_referenced_anywhere_(const std::string& target, const std::string& version,
                                     const xvm::InstallCoordinate& package, const std::filesystem::path& excludePath) {
    // The whole scan before any decision, so the decision and the report of who keeps the payload name the same scopes.
    // Reading an unreadable one as "does not use it" is how `xlings remove` deleted a payload a corrupted sibling subos
    // was still using.
    const auto found = version_users_(target, version, package, excludePath);
    if (!found.users.empty()) return true;
    if (found.unreadable.empty()) return false;
    std::string names, repairs;
    for (const auto& scope : found.unreadable) {
        names += (names.empty() ? "" : ", ") + scope.name;
        repairs += std::format("{}`{}`", repairs.empty() ? "" : ", ", scope.repair);
    }
    log::warn("{}@{} is kept: the workspace of {} could not be read, so it may still be used there, which --force does not override; {} repairs it",
              package.empty() ? target : package.package, package.empty() ? version : package.version, names, repairs);
    return true;
}

// Members of the release `target@version` belongs to, plus the coordinate
// itself.
//
// The fallback matters as much as the resolution: a release that no longer
// resolves -- a legacy edge pointing at a version that is gone -- must still
// be removable, or the user has no command that gets them out. Same direction
// `snapshot_removal_context` takes, and for the same reason.
std::map<std::string, std::string>
release_members_(const xvm::VersionDB& db,
                 const std::string& target,
                 const std::string& version) {
    std::map<std::string, std::string> members;
    if (auto selection = xvm::resolve_binding_selection(db, target, version)) {
        members = std::move(selection->members);
    }
    members.emplace(target, version);
    return members;
}

void detach_selection_(const xvm::VersionDB& db, xvm::Workspace& active,
                       xvm::WorkspaceInstalled& installed, const std::string& target,
                       const std::string& version) {
    const auto members = release_members_(db, target, version);
    for (const auto& [name, key] : members) {
        if (auto it = installed.find(name); it != installed.end()) {
            std::erase(it->second, key);
            if (it->second.empty())
                installed.erase(it);
        }
    }
    const auto selected = active.find(target);
    if (selected == active.end() || selected->second != version)
        return;
    std::string fallback;
    if (const auto it = installed.find(target); it != installed.end() && !it->second.empty())
        fallback = it->second.back();
    for (const auto& [name, key] : members) {
        if (const auto it = active.find(name); it != active.end() && it->second == key)
            active.erase(it);
    }
    if (!fallback.empty()) {
        for (const auto& [name, key] : release_members_(db, target, fallback))
            active[name] = key;
    }
}

std::expected<void, std::string>
publish_removal_state_(xvm::VersionDB candidateDb, xvm::Workspace candidateWorkspace,
                       xvm::WorkspaceInstalled candidateInstalled,
                       const std::vector<mcpplibs::xpkg::XvmOp>& operations) {
    normalize_scope_metadata(candidateWorkspace, candidateInstalled);
    auto repaired = drop_dangling_references_(candidateDb, candidateWorkspace, candidateInstalled);
    const auto& before = Config::versions_view();
    const auto homeDir = Config::paths().homeDir.string();
    auto moved = xself::altered(before, candidateDb);
    const auto differs = [&](const auto& was, const auto& next) {
        for (const auto& [target, value] : was)
            if (const auto it = next.find(target); it == next.end() || it->second != value) moved.insert(target);
        for (const auto& [target, value] : next)
            if (!was.contains(target)) moved.insert(target);
    };
    differs(Config::workspace(), candidateWorkspace);
    differs(Config::workspace_installed(), candidateInstalled);
    std::vector<std::filesystem::path> released;
    for (const auto& op : operations)
        if (op.op == "remove_headers")
            released.push_back(xvm::expand_path(op.includedir, homeDir));
    if (&Config::scope_versions() != &Config::global_versions())
        if (const auto readable = detail_::read_versions_for_update_(Config::project_state_path()); !readable)
            return std::unexpected(std::format("cannot observe metadata before removal: {}", readable.error()));
    auto transaction = xself::ScopeTransaction::prepare({
        .targets = Config::versions_around({ .targets = std::move(moved) }), .versions = std::move(candidateDb),
        .active = std::move(candidateWorkspace), .installed = std::move(candidateInstalled),
        .released = std::move(released), .removes = true });
    if (!transaction) return std::unexpected(transaction.error());
    if (const auto published = transaction->publish(); !published)
        return std::unexpected(transaction->undo(published.error()));
    if (const auto committed = transaction->commit(); !committed) return committed;
    publish_scope_repairs_(std::move(repaired));
    return {};
}

std::expected<void, std::string> take_back_home_registration_(const std::string& provider, const std::string& version) {
    if (&Config::versions_mut() == &Config::global_versions()) return {};   // the scope's own, taken back with it
    auto home = Config::global_versions();
    const auto at = xvm::registration_of_package(home, provider, version);
    if (!at) return {};
    const auto context = snapshot_xpkg_removal_context(home, {}, {}, provider, version, at->first, at->second);
    if (!context) return std::unexpected(context.error().message);
    xvm::Workspace active;   // no scope of the home uses it: the payload would have been kept
    xvm::WorkspaceInstalled installed;
    const auto removed = apply_xpkg_removal_operations(
        home, active, installed, {{.op = "remove", .name = at->first, .version = at->second}}, *context,
        {.purgeSelection = true});
    if (!removed) return std::unexpected(removed.error().message);
    try {
        Config::save_home_versions(std::move(home));
    } catch (const std::exception& error) {
        return std::unexpected(std::string(error.what()));
    }
    return {};
}

std::expected<void, std::string> detach_current_subos_(const std::string& target, const std::string& version,
                                                       const std::map<std::string, std::string>& members) {
    if (version.empty() && members.empty()) return {};
    const auto db = Config::versions();
    auto active = Config::workspace();
    auto installed = Config::workspace_installed();
    if (!version.empty()) detach_selection_(db, active, installed, target, version);
    for (const auto& [name, key] : members) detach_selection_(db, active, installed, name, key);
    return publish_removal_state_(db, std::move(active), std::move(installed));
}

std::expected<void, std::string> apply_subos_env_ops_(const std::vector<mcpplibs::xpkg::XvmOp>& operations,
                                                      const PlanNode& node) {
    namespace mf = luban::subos::manifest;

    std::vector<const mcpplibs::xpkg::XvmOp*> declarations;
    for (const auto& op : operations)
        if (op.op == "subos_env") declarations.push_back(&op);
    if (declarations.empty()) return {};

    const auto canonical = node.canonicalName.empty()
        ? canonical_package_name(node.namespaceName, node.name)
        : node.canonicalName;

    const auto subosDir = Config::xvm_artifact_subos_dir();
    auto docPath = mf::config_path(subosDir);
    auto doc = mf::read_document(subosDir);
    if (!doc) {
        // Absent is recoverable (an old subos predates the block); unreadable
        // is not, and must not be papered over by starting from {} -- that
        // would discard a workspace we never managed to parse.
        std::error_code ec;
        if (std::filesystem::exists(docPath, ec)) {
            return std::unexpected(std::format("[xim] {} is not readable JSON; refusing to record "
                       "subos env declarations for {}@{}",
                       docPath.string(), canonical, node.version_key()));
        }
        nlohmann::json fresh;
        fresh["workspace"] = nlohmann::json::object();
        // Describe, not Create. This is `install` finding a subos whose
        // config file is missing -- an OLD or damaged subos, never a fresh
        // one: `subos new` writes the block before any install runs. And
        // there is no `--runtime` on `install` to have declined, so a
        // constant here would record "the user took the default" about a
        // question nobody was asked. The sysroot may still answer it.
        fresh[std::string(mf::BLOCK)] = mf::describe_block(
            subosDir, fresh, std::format("xlings {}", Info::VERSION),
            luban::platform::host_glibc_version());
        doc = std::move(fresh);
    }
    if (!doc->contains(std::string(mf::BLOCK))
        || !doc->at(std::string(mf::BLOCK)).is_object()) {
        // The file is here and carries a workspace -- which routinely names
        // the active runtime. Writing the default over it was the whole of
        // openxlings/xlings#547: 17 subos on one measured home record
        // glibc@2.39 right here and were being declared glibc@2.44.
        (*doc)[std::string(mf::BLOCK)] = mf::describe_block(
            subosDir, *doc, std::format("xlings {}", Info::VERSION),
            luban::platform::host_glibc_version());
    }

    // C1 -- the subos layer's "exactly one", for the case where nothing else
    // can supply it.
    //
    // The store keeps many versions by design; each consumer freezes one into
    // its own RPATH; the subos in between holds exactly one. Nothing enforced
    // that, so installing a second version appended a second provider section
    // and BOTH contributed. Measured: mesa@25.0.7 and mesa@25.0.7.1 both bound
    // in one subos, both on __EGL_VENDOR_LIBRARY_DIRS, EGL enumerating the
    // device twice, doctor silent. The two records agreed -- on an answer the
    // model forbids.
    //
    // The live version is normally decided by xvm and read back at activation
    // (manifest::select_effective), so a package WITH an active version needs
    // nothing here: installing a second version leaves the first live until
    // `xlings use` says otherwise, which is what install and use have meant
    // since 2026.7.31. Superseding here as well would make install a second
    // selector -- another answerer to a question that has one, which is the
    // defect, not the fix.
    //
    // What is left is the case where xvm has no answer at all. Measured: a bare
    // `xvm.add(name)` DOES record an active version, so an ordinary install
    // never reaches this branch -- it covers a manifest whose workspace record
    // was lost while its declarations survived (a payload pruned out from under
    // it, a subos config copied between homes, a hand edit). There every
    // provider contributes, so a second version really does double the
    // environment, and the only moment anything can choose is now, while a
    // human is naming a version. So: supersede only when nothing else can.
    //
    // Before the ownership checks below, deliberately: those return false on a
    // malformed declaration, and unbinding first would leave the subos holding
    // neither version.
    std::vector<std::string> superseded;
    {
        const auto& active = Config::workspace();
        std::set<std::string> ownNames;
        for (const auto* op : declarations) {
            if (!mf::is_binding(op->binding)) continue;
            ownNames.insert(std::string(mf::binding_name(op->binding)));
        }
        for (const auto& name : ownNames) {
            if (active.contains(name)) continue;   // xvm decides, not install
            for (const auto& existing : mf::providers_named(*doc, name)) {
                const bool sameBinding = std::ranges::any_of(
                    declarations, [&](const auto* op) {
                        return op->binding == existing;
                    });
                if (sameBinding) continue;     // re-install of the same version
                superseded.push_back(existing);
            }
        }
    }

    bool changed = false;
    // Collected per binding first, so each section can be written as a whole.
    // std::map, not unordered: the write order of sections shows up in the file
    // a user reads and in diffs of it.
    std::map<std::string, std::vector<mf::EnvDecl>> perBinding;
    // What each binding's section says BEFORE this run replaces it -- the
    // other side of the comparison the privileged-env notice below needs.
    const auto recorded = mf::parse(*doc).envs;
    const auto already_recorded = [&](const mcpplibs::xpkg::XvmOp& op) {
        for (const auto& provider : recorded) {
            // The package's, whichever version recorded it: a new version
            // declaring the same is not news (J27).
            if (mf::binding_name(provider.binding) != mf::binding_name(op.binding)) continue;
            for (const auto& decl : provider.decls) {
                if (decl.var == op.var && decl.op == op.mode
                    && decl.value == op.value) {
                    return true;
                }
            }
        }
        return false;
    };
    for (const auto* op : declarations) {
        if (!mf::is_binding(op->binding)) {
            return std::unexpected(std::format("[xim] {}@{} declared env '{}' with binding '{}' "
                       "(expected <name>@<version>); nothing recorded",
                       canonical, node.version_key(), op->var, op->binding));
        }
        const auto owner = mf::binding_name(op->binding);
        if (owner != node.name && owner != canonical) {
            return std::unexpected(std::format("[xim] {}@{} declared env '{}' for '{}', which it does "
                       "not own; nothing recorded",
                       canonical, node.version_key(), op->var, op->binding));
        }
        // B5 / B3: a declaration that can put our code into someone else's
        // process is a privileged operation, and install is the only moment a
        // human is watching. Reported, not refused -- nvidia-gl-host-link
        // legitimately needs one today, and refusing would leave the user with
        // no GPU and no way forward. What must not happen is that it lands
        // silently: the last one did, and `xlings subos use` returned a
        // /bin/bash that died of SIGSEGV before printing a character.
        //
        // Default-deny by variable name (manifest::names_only_data), so a
        // variable nobody has classified reads as privileged. See AD-3.
        //
        // Said when the declaration is NEW to this binding's section, not on
        // every re-record of it (#632 §4): a config that runs again records
        // the same lines, and eight identical warnings on every install whose
        // closure reaches the graphics stack taught users to skip them. The
        // human-is-watching moment is the first one, and a CHANGED value is a
        // new declaration by this test.
        if (mf::is_privileged_env(op->var, op->value) && !already_recorded(*op)) {
            log::warn("[xim] {}@{} declares {} = {}", canonical, node.version_key(),
                      op->var, op->value);
            // warn-ok: the declaration is applied; this is its risk, said to the user
            log::warn("      This variable can load code from our payload into "
                      "processes we do not own, including host binaries running "
                      "under the host loader. Prefer RPATH on the consumer; use "
                      "this only where RPATH cannot reach (a library that opens "
                      "its plugins itself), and say why in the recipe.");
        }
        perBinding[op->binding].push_back(
            {.var = op->var, .op = op->mode, .value = op->value});
    }

    // Written as a REPLACEMENT of each binding's section, not a union with it.
    //
    // `add_env` is idempotent per (var, op, value) triple, which keeps a re-run
    // of the same declarations steady and silently accumulates a second
    // generation when the recipe's declarations CHANGE. Measured while moving
    // mesa's discovery paths from `${pkgdir}` to `${subosdir}`: the section held
    // both, so LIBGL_DRIVERS_PATH resolved to the new subos directory followed
    // by a stale payload path and __EGL_VENDOR_LIBRARY_DIRS listed one directory
    // twice -- with nothing reporting it, and the stale entry becoming a dead
    // directory as soon as that payload is collected.
    //
    // Only bindings that declared something THIS run are touched. A binding
    // belonging to another package keeps its section; that is the same
    // ownership-by-binding rule that lets uninstall need no recipe cleanup.
    //
    // A package that stops declaring env entirely is NOT handled here and must
    // not be: `declarations` is empty then, this function returns before the
    // ownership checks, and the stale section is removed by uninstall or by
    // `superseded` above. Clearing on an empty batch would delete a live
    // section every time an unrelated dependent's install re-ran a hook that
    // happens to declare nothing.
    for (const auto& [binding, decls] : perBinding) {
        changed |= mf::set_env_section(*doc, binding, decls);
    }

    // Only now that every declaration passed. Reported at info level, not
    // debug: a version silently leaving a subos is exactly the kind of state
    // change users later cannot account for.
    for (const auto& binding : superseded) {
        if (!mf::remove_provider(*doc, binding)) continue;
        changed = true;
        // The unbound version's `configured` record (#632) goes with it, in
        // memory and in the document this function writes back -- which is the
        // same subos file, read before any of this, so an erase made in memory
        // alone would be overwritten by the write below.
        Config::forget_configured_binding(binding);
        if (auto it = doc->find("configured"); it != doc->end() && it->is_object()) {
            for (auto e = it->begin(); e != it->end();) {
                const auto& key = e.key();
                const auto colon = key.find(':');
                const std::string_view bare = colon == std::string::npos
                    ? std::string_view(key) : std::string_view(key).substr(colon + 1);
                if (bare == binding) e = it->erase(e);
                else ++e;
            }
        }
        log::info("[xim] subos '{}' now holds {}@{}; unbound {} (it declares no "
                  "xvm version, so nothing else could say which is live)",
                  Config::paths().activeSubos.empty()
                      ? std::string{"default"} : Config::paths().activeSubos,
                  canonical, node.version_key(), binding);
        log::info("      Its payload is untouched -- the store keeps every "
                  "installed version. To keep both active, use separate subos.");
    }

    if (!changed) return {};

    if (auto findings = mf::validate_block(*doc); !findings.empty()) {
        return std::unexpected(std::format("[xim] recording env declarations for {}@{} would leave an "
                   "invalid subos manifest: {}", canonical, node.version_key(),
                   mf::describe(findings.front().kind)));
    }

    try {
        luban::platform::write_string_to_file(docPath.string(), doc->dump(2));
    } catch (const std::exception& e) {
        return std::unexpected(std::format("[xim] failed to write {}: {}", docPath.string(), e.what()));
    }
    log::debug("[xim] recorded {} subos env declaration(s) for {}@{}",
               declarations.size(), canonical, node.version_key());
    return {};
}

// Every refusal carries its reason to the caller, which reports it as the
// package's failure (InstallStatus.message): a reason only in the log is a
// failure an interface client cannot show (#652).
namespace {

std::string registering_package_(const PlanNode& node) {
    return node.canonicalName.empty() ? canonical_package_name(node.namespaceName, node.name) : node.canonicalName;
}

// The records of a package's own releases.
xvm::VersionDB package_records_(const PlanNode& node) {
    return xvm::part_of(Config::versions_view(), Config::versions_around({.packages = {registering_package_(node)}}));
}

// What a package's registration names: its own releases, the targets of its operations and of what it borrows, and the
// places of its files and libraries.
xvm::Neighbours::Change change_of_(const PlanNode& node, const std::vector<mcpplibs::xpkg::XvmOp>& operations,
                                   const xvm::RegistrationBatch& batch, const home::layers::BorrowPlan* borrowed) {
    xvm::Neighbours::Change change{.packages = {registering_package_(node), batch.provider}};
    for (const auto& operation : operations) change.targets.insert(operation.name);
    for (const auto& one : batch.nodes) {
        change.targets.insert(one.target);
        if (one.binding) change.targets.insert(one.binding->rootTarget);
        if (!one.fileDst.empty()) change.places.insert(one.fileDst);
        if (one.kind == "lib") change.places.insert("lib/" + (one.destinationName.empty() ? one.sourceName : one.destinationName));
    }
    if (borrowed) {
        for (const auto& [target, info] : borrowed->registrations) change.targets.insert(target);
        for (const auto& [target, key] : borrowed->members) change.targets.insert(target);
        for (const auto& [target, key] : borrowed->requestedMembers) change.targets.insert(target);
    }
    return change;
}

}  // namespace

namespace {
// The file of the payload a registration states for its program, on the machine this is; empty when it states none.
std::filesystem::path stated_file_(const mcpplibs::xpkg::XvmOp& operation) {
    if (operation.op != "add" || (!operation.type.empty() && operation.type != "program")) return {};
    auto relative = operation.file;
    constexpr std::string_view arch = "${arch}";
    for (auto at = relative.find(arch); at != relative.npos; at = relative.find(arch)) relative.replace(at, arch.size(), image_arch(Config::system()));
    return relative;
}

// A registration names a file its payload holds. One that is not there is the install's failure, with its name, and not
// the first start's.
std::optional<std::string> file_not_there_(const std::vector<mcpplibs::xpkg::XvmOp>& operations, const std::filesystem::path& payload) {
    for (const auto& operation : operations) {
        std::error_code ec;
        const auto file = stated_file_(operation);
        if (!file.empty() && !std::filesystem::exists(payload / file, ec))
            return std::format("config() registers '{}' with the file '{}', and the payload does not hold it", operation.name, file.generic_string());
    }
    return std::nullopt;
}

// A program of the payload that the system starts itself can be started, whatever its archive recorded of it: an image is
// data in the archive of a build, and a program where the system starts images.
void can_be_started_(const mcpplibs::xpkg::XvmOp& operation, const std::filesystem::path& payload) {
    namespace fs = std::filesystem;
    if (operation.op != "add" || (!operation.type.empty() && operation.type != "program") || !operation.alias.empty()) return;
    if (operation.format.empty() || !xvm::runner::native(operation.format, Config::runners())) return;
    const auto relative = stated_file_(operation);
    const auto file = !relative.empty() ? payload / relative
        : operation.bindir.empty() ? fs::path{} : fs::path(operation.bindir) / (operation.filename.empty() ? operation.name : operation.filename);
    const auto inside = file.lexically_normal().lexically_relative(payload.lexically_normal());
    std::error_code ec;
    if (file.empty() || inside.empty() || *inside.begin() == ".." || !fs::is_regular_file(file, ec)) return;
    if ((fs::status(file, ec).permissions() & fs::perms::owner_exec) == fs::perms::none && !ec) (void)mcpplibs::os::fs::set_executable(file, true);
}
}  // namespace

std::expected<void, std::string> process_xvm_operations_(const PlanNode& node, const std::filesystem::path& dataDir,
                                                         mcpplibs::xpkg::PackageExecutor& executor, bool useAfterInstall,
                                                         const home::layers::BorrowPlan* borrowed,
                                                         const std::function<void(const InstallStatus&)>& onStatus) {
    stages::Timed timed(stages::Stage::Register);
    const auto xvmOps = operations_of_platform(executor.xvm_operations(), node, node_payload_path(node, dataDir));
    if (!borrowed) {
        const auto payload = node_payload_path(node, dataDir);
        // As the recipe states it: for a package of another system the file's name is derived, and its system completes it.
        const auto stated = operations_of_platform(executor.xvm_operations(), node.platform);
        if (auto missing = file_not_there_(stated, payload)) return std::unexpected(std::format("{}@{}: {}", node.name, node.version_key(), *missing));
        for (const auto& operation : xvmOps) can_be_started_(operation, payload);
    }
    const auto scope = Config::xvm_artifact_subos_dir();
    const auto homeDir = Config::paths().homeDir.string();
    const auto versionNamespace = effective_version_namespace_(package_records_(node), node, dataDir);
    auto registration =
        normalize_xpkg_registration_plan(node, xvmOps, versionNamespace, dataDir, useAfterInstall);
    if (!registration) {
        return std::unexpected(std::format("xvm registration refused for {}@{}: {}", node.name, node.version_key(),
                   registration.error().message));
    }
    registration->batch.servedBefore = ServedBefore::commands();
    // The records this registration has to do with. The home has thousands of them, and what follows reads all it is
    // given several times over (design 2026-12-29 §6).
    auto concerned = Config::versions_around(change_of_(node, xvmOps, registration->batch, borrowed));
    // First, before this package's registration reads the scope: the
    // transaction starts from a scope whose every reference resolves, so the
    // only thing that can refuse it is this package's own change (P4).
    std::vector<ScopeRepair> repaired;
    if (static std::set<std::filesystem::path> whole; whole.insert(scope).second) {   // a command leaves none behind it
        auto active = Config::workspace();
        auto installed = Config::workspace_installed();
        repaired = drop_dangling_references_(Config::versions_view(), active, installed);
        for (const auto& one : repaired) concerned.insert(one.target);
    }
    const auto dbBefore = xvm::part_of(Config::versions_view(), concerned);
    const auto workspaceBefore = xvm::part_of(Config::workspace(), concerned);
    const auto installedBefore = xvm::part_of(Config::workspace_installed(), concerned);
    auto candidateWorkspace = workspaceBefore;
    auto candidateInstalled = installedBefore;
    (void)drop_dangling_references_(dbBefore, candidateWorkspace, candidateInstalled);
    auto candidateDb = dbBefore;
    // A program that answers the cmdline completion protocol gets its
    // adapters in its payload before they are placed (design 2026-11-27
    // §22.3 item 8). One that cannot be written is said, never a failure.
    for (const auto& file : completion_adapters::write(
             completion_adapters::declared(xvmOps, node_payload_path(node, dataDir))))
        log::info("{}: its shell completion could not be written ({})", node.name, file.string());
    const bool declarativeBorrow =
        borrowed && xvmOps.empty() && (node.pkgType == 1 || node.pkgType == 4);
    std::string systemRecord;   // the system's, as it was when this was configured from it
    if (borrowed) {
        auto source = home::layers::read_source_snapshot(node.sourceHome, node.sourceScope);
        if (!source) {
            return std::unexpected(std::format("{}", source.error()));
        }
        auto checked = home::layers::plan_borrow_package(
            *source, dbBefore, registration->batch.provider, node.version_key());
        if (!checked || !*checked || (**checked).requestedPayload != node.borrowedPayload) {
            return std::unexpected(std::format("{}: the checked system release changed before configuration", node.name));
        }
        systemRecord = release_mark(source->home, registration->batch.provider, node.version_key());
        for (const auto& [target, imported] : borrowed->registrations) {
            const bool requested = borrowed->requestedMembers.contains(target);
            if (requested && !declarativeBorrow)
                continue;
            auto& into = candidateDb[target];
            into.type = imported.type;
            into.filename = imported.filename;
            for (const auto& [key, value] : imported.versions)
                into.versions[key] = value;
            for (const auto& [peer, edges] : imported.bindings)
                for (const auto& [key, linked] : edges)
                    into.bindings[peer][key] = linked;
        }
        for (const auto& [target, key] : borrowed->members) {
            if (borrowed->requestedMembers.contains(target) && !declarativeBorrow)
                continue;
            auto& versions = candidateInstalled[target];
            if (std::ranges::find(versions, key) == versions.end())
                versions.push_back(key);
            if (useAfterInstall || !candidateWorkspace.contains(target))
                candidateWorkspace[target] = key;
        }
    }
    xvm::RemovalContext removal;
    if (std::ranges::any_of(
            xvmOps, [](const auto& op) { return op.op == "remove" || op.op == "remove_all"; })) {
        auto selected = snapshot_xpkg_removal_context(candidateDb, candidateWorkspace, xvmOps,
                                                      registration->batch.provider,
                                                      registration->batch.providerVersion);
        if (!selected) {
            return std::unexpected(std::format("{}", xvm::render(xvm::describe(selected.error(), node.name), true)));
        }
        removal = std::move(*selected);
    }
    auto metadata = apply_xpkg_xvm_metadata_batch(
        candidateDb, candidateWorkspace, candidateInstalled, xvmOps, removal, *registration);
    // Asked to select nothing: the registration is recorded, and the scope's selections are the ones
    // it had (a version used by its path needs none).
    if (selection_kept()) candidateWorkspace = workspaceBefore;
    // Either failure stops the configuration: nothing was applied, and there
    // is no result to read on (a removal's failure was logged and the empty
    // result read on).
    if (!metadata) {
        if (std::holds_alternative<xvm::RemovalError>(metadata.error()))
            return std::unexpected(std::format("{}",
                       xvm::render(xvm::describe(std::get<xvm::RemovalError>(metadata.error()), node.name),
                                   true)));
        return std::unexpected(std::format("{}",
                   xvm::render(xvm::describe(std::get<xvm::RegistrationError>(metadata.error()),
                                             node.name),
                               true)));
    }
    for (const auto& member : metadata->withdrawn)
        log::debug("{}: its recipe no longer registers {}@{}; withdrawn", node.name, member.target,
                   member.version);
    if (!node.sourceHome.empty()) {
        for (const auto& member : metadata->registered) {
            auto target = candidateDb.find(member.target);
            if (target == candidateDb.end())
                return std::unexpected(std::format("{}: the borrowed registration {} vanished before configuration",
                                                   node.name, member.target));
            auto version = target->second.versions.find(member.version);
            if (version == target->second.versions.end())
                return std::unexpected(std::format("{}: the borrowed registration {}@{} vanished before configuration",
                                                   node.name, member.target, member.version));
            version->second.sourceHome = node.sourceHome.string();
            version->second.sourceScope = node.sourceScope;
            version->second.sourceRecord = systemRecord;
            version->second.sourceConfigured = true;
        }
    }
    attach_legacy_header_dir(candidateDb, node.name,
                             xvm::make_ns_version(versionNamespace, node.version_key()),
                             metadata->effects);
    // What this package's own registration restored is not a repair: gcc's
    // reinstall registers `c++@16.1.0` again, and the scope ends where it
    // began. Only what stays dropped is reported.
    std::erase_if(repaired, [&](const ScopeRepair& r) {
        if (r.wasActive) {
            const auto it = candidateWorkspace.find(r.target);
            return it != candidateWorkspace.end() && it->second == r.version;
        }
        const auto it = candidateInstalled.find(r.target);
        return it != candidateInstalled.end() && std::ranges::find(it->second, r.version) != it->second.end();
    });
    xvm::Workspace selectedFiles;
    for (const auto& member : metadata->registered) {
        const auto active = candidateWorkspace.find(member.target);
        if (active != candidateWorkspace.end() && active->second == member.version)
            selectedFiles[member.target] = member.version;
    }
    xvm::reclaim_conflicting_file_bindings(candidateDb, candidateWorkspace, selectedFiles, homeDir);

    for (const auto& member : metadata->registered) {
        if (member.target != "xlings") continue;
        const auto active = candidateWorkspace.find("xlings");
        if (active == candidateWorkspace.end() || active->second != member.version) continue;
        if (const auto* vd = xvm::get_vdata(candidateDb, "xlings", member.version))
            if (auto ready = xself::ready_to_activate(Config::paths().homeDir, *vd, xvm::strip_namespace(member.version));
                !ready)
                return std::unexpected(std::format("{}: {}", node.name, ready.error()));
    }

    // The registered release's assets are placed again (and whatever its
    // registration moved); every other active package stays as it is.
    std::set<std::string> reconfigured;
    for (const auto& member : metadata->registered) reconfigured.insert(member.target);
    auto touched = concerned;
    for (const auto& [target, info] : candidateDb) touched.insert(target);
    // Milliseconds where the disk is quick; where it is not, what is waited for is said.
    const auto placing = [&, since = std::chrono::steady_clock::now()](std::size_t done, std::size_t of) mutable {
        if (const auto now = std::chrono::steady_clock::now(); onStatus && now - since > std::chrono::seconds(1)) {
            since = now;
            onStatus({ node.name, InstallPhase::Registering, 0.9f, std::format("registering {}/{}", done, of) });
        }
    };
    xself::ScopeChange change{ .name = plan_key_(node), .targets = touched, .versions = candidateDb, .active = candidateWorkspace,
                               .installed = candidateInstalled, .placed = std::move(reconfigured), .placing = placing };

    std::vector<std::string> unreadable;
    auto pinning = profile::find_subos_pinning_version(Config::paths().homeDir, node.name,
                                                             node.version_key(), &unreadable, Config::paths().activeSubos);
    for (const auto& name : unreadable)
        log::warn("{}: unreadable workspace; its sysroot was not refreshed; run xlings self doctor --subos {}", name, name);
    for (auto& subos : pinning) {
        if (subos.dir == scope) continue;
        // That subos's own dangling references are its own problem, reported
        // by doctor there; they do not refuse this package's projection.
        auto otherActive = xvm::part_of(subos.workspace.active, touched);
        auto otherInstalled = xvm::part_of(subos.workspace.installed, touched);
        (void)drop_dangling_references_(dbBefore, otherActive, otherInstalled);
        change.others.push_back({ std::move(subos.dir), std::move(otherActive), std::move(otherInstalled) });
    }
    // A project's state that cannot be read is put aside and made again, and said (docs/specs/derived-state.md §8).
    if (&Config::scope_versions() != &Config::global_versions())
        if (const auto readable = read_versions_for_update_(Config::project_state_path()); !readable)
            return std::unexpected(std::format("cannot observe metadata before publishing {}: {}", node.name, readable.error()));
    auto transaction = xself::ScopeTransaction::prepare(std::move(change));
    if (!transaction)
        return std::unexpected(std::format("{}: sysroot update refused before metadata changed: {}", node.name, transaction.error()));
    if (auto declared = apply_subos_env_ops_(xvmOps, node); !declared)
        return std::unexpected(declared.error());

    luban::journal::Timed publishTimed(node.name + " metadata");
    // Rolling back is not succeeding: after it the publish still fails with its own failure, the rollback's appended.
    const auto roll_back = [&](std::string failure) { return transaction->undo(std::move(failure)); };
    if (const auto published = transaction->publish(); !published)
        return std::unexpected(roll_back(std::format("{}: not published: {}", node.name, published.error())));
    const auto& effectDb = Config::versions_view();
    const auto& effectWorkspace = Config::workspace();
    for (const auto& effect : metadata->effects) {
        if (effect.kind != XpkgFilesystemEffectKind::ProgramShim)
            continue;
        const auto resolved =
            resolve_xpkg_filesystem_effect(effectDb, effectWorkspace, effect);
        if (!resolved || !resolved->active || !xvm::is_xlings_binary(resolved->target))
            continue;
        const auto entry = Config::paths().homeDir / "bin" / ("xlings" + std::string(program_suffix()));
        if (xself::entry_supports_loader(entry)) {
            // The door stays in place and moves only forward, to a later release's (D150).
            if (auto moved = xself::advance_entry(Config::paths().homeDir, std::filesystem::path(resolved->path), effect.version);
                !moved)
                // warn-ok: the install succeeded; the entry stays at a release that loads this version
                log::warn("{}; `xlings self doctor --fix` moves it forward", moved.error());
            continue;
        }
        auto sourceName = resolved->sourceName;
        if (!sourceName.ends_with(program_suffix()))
            sourceName += program_suffix();
        const auto source = std::filesystem::path(resolved->path) / sourceName;
        std::error_code entryError;
        const bool first = !std::filesystem::exists(entry, entryError);
        if (std::filesystem::exists(source) &&
            !xself::replace_entry_binary(source, entry, resolved->target + "@" + effect.version,
                                         effect.version,
                                         {registration->batch.provider, node.sourceHome})) {
            return std::unexpected(roll_back(std::format("{}: the entry binary {} was not replaced",
                                                         node.name, entry.string())));
        }
        // A home that had no entry (one of another system) has no names yet: they are made now that there is one.
        if (first) {
            if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty())
                return std::unexpected(roll_back(std::format("{}: {}", node.name, sync.root_error)));
        }
    }
    if (const auto committed = transaction->commit(); !committed)
        return std::unexpected(std::format("{}: derived backup cleanup failed: {}", node.name, committed.error()));
    publish_scope_repairs_(std::move(repaired));
    for (const auto& member : metadata->registered)
        if (member.adoptedLegacy)
            log::warn("[xvm] adopted a pre-ownership registration: {}@{}", member.target,
                      member.version);
    for (const auto& member : metadata->detachedLegacy)
        log::warn("[xvm] detached legacy registration {}; run `xlings self doctor`", member.target);
    return {};
}

// Rule M (design 2026-11-27 §5.4), before the registration is published:
// what the host would run or load from this payload is of its machine. The
// failure is the node's, E_FOREIGN_MACHINE; nothing is registered.
std::optional<std::string> foreign_machine_(const PlanNode& node, const std::filesystem::path& dataDir,
                                            mcpplibs::xpkg::PackageExecutor& executor, bool useAfterInstall) {
    if (!luban::platform::on_linux() || platforms::foreign(node.platform)) return std::nullopt;
    const auto payload = node_payload_path(node, dataDir);
    auto registration = normalize_xpkg_registration_plan(
        node, operations_of_platform(executor.xvm_operations(), node, payload),
        effective_version_namespace_(package_records_(node), node, dataDir), dataDir, useAfterInstall);
    // A registration that cannot be normalized is refused by the publish
    // that follows, with its own reason.
    if (!registration) return std::nullopt;
    const auto foreign = machine_rule::foreign(machine_rule::of_registration(
        payload, registration->batch, node.exports.loader, node.exports.libdirs,
        Config::paths().homeDir.string(), node.exports.libdirs_declared));
    if (foreign.empty()) return std::nullopt;
    return machine_rule::describe(std::format("{}@{}", node.name, node.version_key()), foreign);
}

bool run_config_hook_(const PlanNode& node, const std::filesystem::path& dataDir, mcpplibs::xpkg::PackageExecutor& executor, mcpplibs::xpkg::ExecutionContext& ctx, std::function<void(const InstallStatus&)> onStatus, bool useAfterInstall, std::string* failureMessage,
                      const home::layers::BorrowPlan* borrowed, int* findings,
                      std::vector<HookNoticeLine>* notices, std::vector<std::string>* hookLogs,
                      std::string* failureCode) {
    const auto refuse_foreign = [&]() {
        auto foreign = foreign_machine_(node, dataDir, executor, useAfterInstall);
        if (!foreign) return false;
        if (failureMessage) *failureMessage = std::move(*foreign);
        if (failureCode) *failureCode = "E_FOREIGN_MACHINE";
        return true;
    };
    if (!executor.has_hook(mcpplibs::xpkg::HookType::Config)) {
        if (refuse_foreign()) return false;
        auto processed = process_xvm_operations_(node, dataDir, executor, useAfterInstall, borrowed, onStatus);
        if (!processed && failureMessage) *failureMessage = processed.error();
        return processed.has_value();
    }
    if (onStatus) {
        onStatus({ node.name, InstallPhase::Configuring, 0.8f, "" });
    }
    ScopedCurrentDir_ configCwd(borrowed ? std::filesystem::path{} : ctx.install_dir);
    ctx.hook_log = hook_log_path_(
        node.canonicalName.empty() ? node.name : node.canonicalName,
        node.version_key(), "config");
    mcpplibs::xpkg::HookResult hookResult;
    {
        HookHeartbeat_ heartbeat(onStatus, node.name, plan_key_(node),
                                 "config", ctx.hook_log);
        luban::journal::Timed timed(plan_key_(node) + " config hook");
        (void)lua_boundary::take_refused_command();
        stages::Timed inHook(stages::Stage::Hooks);
        hookResult = executor.run_hook(mcpplibs::xpkg::HookType::Config, ctx);
    }
    Config::reload_changed_state();   // a recipe may ask xlings itself for another package
    // As for install(): a refused program fails the hook, whatever the recipe made of the answer.
    if (auto refused = lua_boundary::take_refused_command()) {
        hookResult.success = false;
        hookResult.error = std::move(*refused);
    }
    const auto hookLog = std::exchange(ctx.hook_log, {});
    if (notices && hookLogs) collect_hook_report_("config", hookResult, hookLog, *notices, *hookLogs);
    // The compatibility layer's calls that failed: findings (design 2026-11-27 §9.6).
    for (const auto& f : hookResult.call_failures) {
        record_finding_(node, "hook-call-failed",
                        std::format("config(): {}({}) failed: {}", f.call, f.what, f.why), ctx.install_dir);
        if (findings) ++*findings;
    }
    if (!hookResult.success) {
        if (failureMessage) {
            *failureMessage = format_hook_failure("config", hookResult, hookLog);
        }
        return false;
    }
    if (refuse_foreign()) return false;
    if (auto processed = process_xvm_operations_(node, dataDir, executor, useAfterInstall, borrowed, onStatus); !processed) {
        if (failureMessage) *failureMessage = processed.error();
        return false;
    }
    return true;
}

// A registered program that is a shell script must be a shell script that
// PARSES. Checked at install time, which is where a bad artifact is still
// cheap to reject (R4: assert on the artifact, not on the intent).
//
// This exists because a shipped payload proved it can be needed. The
// `xim-x-glibc` 2.39 fromsource build carries a `bin/ldd` whose `RTLDLIST="`
// assignment was eaten by a hand-rolled path rewrite; the dangling quote
// swallows the next nine lines and bash dies on line 38. The install reported
// success, the package registered `ldd`, and the first sign of trouble was
// Steam claiming a 32-bit libc was missing (#522, #608).
//
// It is NOT a second copy of `elfpatch.relocate_build_paths`'s assertion, which
// already syntax-checks what it rewrites. That one protects the recipes that
// CALL it; 2.39 is the proof that a recipe can simply not call it. This is the
// acceptance gate: it protects the user from the recipe. Different scope, so
// one does not stand in for the other.
//
// Scope is deliberately narrow -- only files this package registered as
// programs, only when they start with a shell shebang -- so the cost does not
// grow with payload size. It cannot see a build-host path that happens to be
// syntactically valid; only the marker assertion inside the rewrite can, and
// re-deriving that here would be the second answerer this avoids.
std::vector<std::string> unfulfilled_program_promises_(
        const InstallPlan& plan, const std::unordered_set<std::string>& failed) {
    std::vector<std::string> broken;
    // By value, per Config::versions()'s contract -- it merges global and
    // project state into a fresh map, so a reference into the temporary would
    // dangle at the end of the full expression.
    const auto db = Config::versions();

    for (const auto& node : plan.nodes) {
        // Build-only deps are intentionally never registered or shimmed.
        if (node.kind == DepKind::Build) continue;
        if (node.programs.empty()) continue;
        if (failed.contains(plan_key_(node))) continue;

        const bool anyRegistered = std::ranges::any_of(
            node.programs,
            [&](const std::string& prog) { return xvm::has_target(db, prog); });
        if (anyRegistered) continue;

        std::string names;
        for (const auto& prog : node.programs) {
            if (!names.empty()) names += ", ";
            names += prog;
        }
        log::error("{} installed but registered none of the programs it "
                   "declares: {}", node.name, names);
        broken.push_back(node.name);
    }
    return broken;
}

}

namespace {
std::atomic<int>& kept_selection_() {
    static std::atomic<int> depth{0};
    return depth;
}
}  // namespace

int keeping_selection(const std::function<int()>& body) {
    struct Kept {
        Kept() { kept_selection_().fetch_add(1); }
        ~Kept() { kept_selection_().fetch_sub(1); }
    } kept;
    // The scope's selections after the call are the ones before it, whichever step of an install
    // would select (a dependency placed from the store, a registration): what changed is put back,
    // the version records kept, and the scope's routes derived again.
    const auto before = Config::workspace();
    const int rc = body();
    Config::reload_state();
    if (Config::workspace() != before) {
        Config::workspace_mut() = before;
        Config::save_workspace();
        if (const auto sync = xself::sync_shim_tables(); !sync.root_error.empty()) {
            log::error("{}", sync.root_error);
            return rc == 0 ? 1 : rc;
        }
    }
    return rc;
}

bool selection_kept() { return kept_selection_().load() > 0; }

namespace {
std::optional<std::set<std::string>>& served_before_() {
    static std::optional<std::set<std::string>> commands;
    return commands;
}
}  // namespace

ServedBefore::ServedBefore(const xvm::Workspace& workspace) : outermost_(!served_before_()) {
    if (!outermost_) return;
    auto& commands = served_before_().emplace();
    for (const auto& [command, version] : workspace)
        if (!version.empty()) commands.insert(command);
}
ServedBefore::~ServedBefore() { if (outermost_) served_before_().reset(); }
const std::optional<std::set<std::string>>& ServedBefore::commands() { return served_before_(); }

}  // namespace xlings::xim
