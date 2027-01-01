module xlings.core.xself.doctor;

import xlings.home.format;
import xlings.store;
import xlings.core.xself.upgrade;
import std;
import xlings.core.xself.init;
import xlings.compat.xself;
import xlings.core.config;
import xlings.core.system;
import mcpplibs.cliui.glyph;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import luban.subos.door;
import xlings.core.utils;
import xlings.runtime;
import xlings.core.elf_same_source;
import xlings.core.entry_binary;
import xlings.core.home;
import xlings.core.platforms;
import xlings.core.version_order;
import xlings.core.xvm.types;
import xlings.core.xvm.bindings;
import xlings.core.xvm.db;
import xlings.core.xvm.shim;
import xlings.core.xvm.shim_table;   // shim_filename
import xlings.core.xvm.inspect;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.lock;
import xlings.core.xvm.owner;
import xlings.core.xvm.relocation;
// prune_empty_asset_dirs: `--fix` deletes the same links the removal path
// deletes and must leave the same shape behind.
import xlings.core.xvm.commands;
import xlings.core.xvm.materialize;
import xlings.core.xself.repair;
import xlings.core.xim.catalog;
import xlings.core.xim.payload;
import xlings.core.xim.install_state;
import xlings.core.xim.commands;
import xlings.core.xim.logical_home;
import xlings.core.profile;
import luban.subos.manifest;
import xlings.core.xim.repo;
import xlings.core.destructive_log;
import xlings.core.home_config;
import xlings.core.state.release;
import xlings.core.state.store;
import xlings.core.home_health;
import luban.platform.target;
import xlings.core.home_identity;
import xlings.core.admin_steps;
import xlings.core.abi;
import luban.subos.home_view;

namespace xlings::xself {

namespace glyph = mcpplibs::cliui::glyph;

// First `limit` names, comma-joined, with a count for the rest.
//
// A drift finding can carry dozens of names on a home that has not been
// repaired in a while; the reader is going to run `--fix`, not shop the list,
// and a long row pushes the action off the screen.
std::string join_names_(const std::vector<std::string>& names,
                        std::size_t limit) {
    std::string out;
    std::size_t shown = 0;
    for (const auto& n : names) {
        if (shown == limit) break;
        if (!out.empty()) out += ", ";
        out += n;
        ++shown;
    }
    if (names.size() > shown) {
        out += std::format(", +{} more", names.size() - shown);
    }
    return out;
}

DependentsProvider dependents_in_(xim::PackageCatalog& catalog) {
    // xim::Dependent and xself::Dependent are two distinct types with the same two fields, not one
    // type reused: repair.cppm documents why it keeps its own rather than importing xim's (no catalog
    // access by design). std::function's target type is xself::Dependent, so the conversion is
    // explicit here rather than relying on one aggregate silently standing in for the other.
    return [&catalog](const std::string& depTarget) {
        auto xd = xim::direct_dependents_of(catalog, depTarget);
        std::vector<Dependent> out;
        out.reserve(xd.size());
        for (auto& d : xd) out.push_back({d.name, d.version});
        return out;
    };
}

DoctorState load_state_() {
    auto& p = Config::paths();
    DoctorState st;
    st.db          = Config::versions();
    st.ws          = Config::own_workspace();
    st.running     = Config::effective_workspace();
    st.wsInstalled = Config::workspace_installed();
    st.homeStr     = p.homeDir.string();

    // The other subos of this home.
    //
    // Everything doctor checks above the DB layer is scoped to the subos it
    // runs in -- its binDir, its sysroot, its workspace. The versions DB and
    // the payload store below are shared by every subos. Identified by
    // directory, not by name: a project subos may be named the same as one
    // under the home, and excluding the wrong one would make this subos audit
    // itself as a foreigner.
    std::error_code cec;
    const auto here = fs::weakly_canonical(p.subosDir, cec);
    for (auto& snapshot : profile::load_subos_snapshots(p.homeDir, &st.unreadableSubos)) {
        std::error_code sec;
        if (fs::weakly_canonical(snapshot.dir, sec) == here) continue;
        st.otherSubos.push_back(xvm::SubosRef{
            .subos     = snapshot.name,
            .active    = snapshot.workspace.active,
            .installed = snapshot.workspace.installed,
        });
        st.otherSnapshots.push_back(std::move(snapshot));
    }

    st.xlingsBin = p.homeDir / "bin" / xvm::shim_filename("xlings");
    if (!fs::exists(st.xlingsBin)) st.xlingsBin = p.homeDir / "xlings";

    // Was this database written for another root?
    //
    // Asked ONCE, here, and carried on the state every consumer already
    // receives. The two destructive repairs -- the prune and the dangling-link
    // deletion -- each used to answer "is the payload gone" for themselves, in
    // terms of the recorded path alone, and a moved home makes that answer yes
    // for everything while every payload is present under the new root.
    // Asked of the records as written: read as identities they are this home's already, and the links
    // the home placed still name the root they were written for.
    const auto written = [&] {
        const auto text = luban::platform::read_file(p.homeDir / ".xlings.json");
        const auto j = text ? nlohmann::json::parse(*text, nullptr, false) : nlohmann::json();
        return j.is_object() && j.contains("versions") ? xvm::versions_from_json(j["versions"]) : st.db;
    }();
    st.relocation = xvm::detect_relocation(
        written, st.homeStr,
        [](const std::string& path) {
            std::error_code ec;
            return fs::exists(path, ec);
        },
        [](const std::string& a, const std::string& b) {
            // `equivalent` compares what the two paths RESOLVE to, which is
            // the question here: a compensating symlink at the old path is
            // this home, a project's own `.xlings` is not.
            std::error_code ec;
            const bool same = fs::equivalent(a, b, ec);
            return !ec && same;
        });
    // A home made for another place names that place in its records: it lies there in its system, and has
    // not moved.
    if (st.relocation && Config::logical_home() != p.homeDir
        && xvm::same_path_text(st.relocation->oldRoot, Config::logical_home().generic_string()))
        st.relocation.reset();
    return st;
}

// The payload this record names, as it exists HERE.
//
// Empty unless the home was moved AND the counterpart is really on disk, so a
// caller can treat non-empty as "recoverable, do not destroy".
std::string recoverable_here_(const DoctorState& st, std::string_view recorded) {
    if (!st.relocation) return {};
    auto here = xvm::relocated_path(*st.relocation, recorded);
    if (here.empty()) return {};
    std::error_code ec;
    return fs::exists(here, ec) ? here : std::string{};
}

// Does this payload ship ANY executable?
//
// The discriminator between "a library-only package that xvm typed as a
// program" and "a program whose binary went missing". `is_binding_root` was
// doing that job and cannot: it skips the entry itself, so a package that is
// the sole member of its own release comes back false and gets reported as
// broken. Reinstalling it can never help, because nothing is wrong.
//
// Scanning is confined to the failure path, and shallow: the payload root and
// bin/, which is where a recipe puts programs.
bool payload_has_any_executable_(const fs::path& dir) {
    auto scan = [](const fs::path& d) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) return false;
        for (auto& e : luban::platform::dir_entries(d)) {
            std::error_code fec;
            if (!e.is_regular_file(fec) && !e.is_symlink(fec)) continue;
            if (current_system().os == "windows") {
                auto ext = e.path().extension().string();
                if (ext == ".exe" || ext == ".bat" || ext == ".cmd") return true;
            } else {
                auto st = fs::status(e.path(), fec);
                if (!fec && (st.permissions() & (fs::perms::owner_exec
                                                 | fs::perms::group_exec
                                                 | fs::perms::others_exec))
                            != fs::perms::none) {
                    return true;
                }
            }
        }
        return false;
    };
    return scan(dir) || scan(dir / "bin");
}

// A registration of the package's own name at its payload's root
// (`data/xpkgs/<ns>-x-<name>/<version>`): what `xvm.add(package.name)`
// writes. The recipe's programs are registered separately under their own
// names; this one only names the package.
bool umbrella_registration_(std::string_view name, const fs::path& payload) {
    const auto store = payload.parent_path().filename().string();
    const auto separator = store.find("-x-");
    return separator != std::string::npos && std::string_view(store).substr(separator + 3) == name;
}

// An alias as the runtime would actually read it.
//
// Two things had to be stripped before the "is this an absolute path outside
// the payload" question could be answered, and neither was:
//   - surrounding quotes. A recipe that quotes a path containing spaces stores
//     `"/home/…/claude.exe"`, whose first character is `"`, so is_absolute()
//     said no and every such entry was reported as an unresolvable alias. Five
//     of the nine warnings on the measured home were this.
//   - ${XLINGS_HOME} / @xlings placeholders, which expand to an absolute path
//     and until then look relative.
std::string alias_program_(const std::string& aliasCmd,
                           const std::string& homeStr) {
    auto sp = aliasCmd.find(' ');
    std::string prog = (sp == std::string::npos)
        ? aliasCmd : aliasCmd.substr(0, sp);
    if (prog.size() >= 2
        && ((prog.front() == '"'  && prog.back() == '"')
         || (prog.front() == '\'' && prog.back() == '\''))) {
        prog = prog.substr(1, prog.size() - 2);
    }
    return xvm::expand_path(prog, homeStr);
}

fs::path audit_payload_dir_(const xim::PackageMatch& match) {
    return match.storeRoot
        / xim::package_store_name(match.namespaceName, match.name)
        / match.version_key();
}

// The command that repairs a broken entry, or nothing.
//
// A finding names an xvm TARGET; every remedy is a PACKAGE. `xlings install
// nm@20.1.7` cannot succeed, because no package is called `nm` -- it is a
// program the llvm package registers. The same goes for `xim-musl-gnu-gcc`
// (package: `musl-gcc`) and `VBoxHeadless` (package: `virtualbox`). Printing
// twenty such commands is worse than printing none, because they get run.
//
// Candidates come from xvm/owner.cppm in descending order of confidence and
// each is confirmed against the index before use. Nothing is offered on a
// guess, and when nothing confirms, the finding says so instead of inventing
// a command.
std::optional<xvm::InstallCoordinate>
owning_coordinate_(const xvm::VersionDB& db,
                   const std::string& target,
                   const std::string& version,
                   const CoordinateProbe& probe) {
    for (const auto& candidate : xvm::owner_candidates(db, target, version)) {
        if (probe(candidate)) return candidate;
    }
    return std::nullopt;
}

// Would activating this release be undone by the repair that runs next?
//
// `--fix` is a sequence of repairs, and two of them want opposite things. The
// activation repair makes an unreachable release reachable; the deactivation
// repair (repair_state_ → plan_incoherent_deactivation) takes down releases
// whose members disagree about which release they are. Activating a release
// that shares program names with an ACTIVE one produces exactly that
// disagreement, so the second repair tears down what the first just built --
// and the wreckage reads as a fresh crop of "installed but inactive" entries,
// which the next run tries to activate again. Measured on 2026.8.1.1: `--fix`
// ended with more issues than it started with and left `gcc` and `ld` with no
// active version at all.
//
// The answer does not need new machinery. Both halves already exist and are
// exported: `plan_use_switch` computes the member map activation would write,
// and `plan_incoherent_deactivation` IS the teardown. So the question is
// answered by asking the second repair about the first repair's result --
// simulate, then consult. Detection calls the function the repair calls, the
// same rule the baked-subos-path check follows, so the two cannot drift.
//
// Returns the reason to refuse, or empty when the activation is safe.
std::string activation_conflict_(const DoctorState& st,
                                 const std::string& rootTarget,
                                 const std::string& rootVersion) {
    auto plan = xvm::plan_use_switch(st.db, st.ws, rootTarget, rootVersion,
                                     st.homeStr);
    if (!plan) {
        // Unresolvable release: `use` would fail too. Refusing here means the
        // user gets the finding and the command, rather than `--fix` running
        // something that cannot work.
        return "the release does not resolve";
    }

    auto simulated = st.ws;
    for (const auto& [target, version] : plan->members) {
        simulated[target] = version;
    }

    const auto teardown = xvm::plan_incoherent_deactivation(st.db, simulated);
    if (teardown.targets.empty()) return {};

    // Name the releases that would come down and a few of the programs they
    // would take with them -- "there is a conflict" is not actionable, "this
    // takes `ar` away from llvm" is.
    std::map<std::string, std::vector<std::string>> byRelease;
    for (const auto& [target, label] : teardown.targets) {
        byRelease[label].push_back(target);
    }
    std::string reason;
    for (auto& [label, targets] : byRelease) {
        std::ranges::sort(targets);
        std::string names;
        constexpr std::size_t kShown = 4;
        for (std::size_t i = 0; i < targets.size() && i < kShown; ++i) {
            if (!names.empty()) names += ", ";
            names += targets[i];
        }
        if (targets.size() > kShown) {
            names += std::format(", … (+{})", targets.size() - kShown);
        }
        if (!reason.empty()) reason += "; ";
        reason += std::format("it would take {} from the active {}", names,
                              label);
    }
    return reason;
}

// D1–D5 over the active subos's `subos_info`.
//
// One function, called by detection and again by the repair pass. The repair
// acts on what this returns rather than on its own reading of the rules --
// a reporter and a repairer that each describe the criteria end up describing
// them differently, and then fight.
//
// Nothing here needs XVM state except D2 and D5, which take the database and
// already-parsed active workspace as arguments, so the manifest leaf itself
// stays independent of VersionDB.
std::vector<Finding> detect_subos_manifest_(const xvm::VersionDB& db,
                                            const xvm::Workspace& workspace,
                                            const fs::path& subosDir,
                                            const std::string& subosName) {
    namespace mf = luban::subos::manifest;
    std::vector<Finding> out;

    // D1 — structure. Anything wrong here makes the rest unreadable, so it is
    // the only finding produced when it fires.
    if (auto structural = mf::validate(subosDir); !structural.empty()) {
        std::string detail;
        for (const auto& f : structural) {
            if (!detail.empty()) detail += "; ";
            detail += std::string(mf::describe(f.kind));
            if (!f.detail.empty()) detail += " (" + f.detail + ")";
        }
        const bool unreadable = std::ranges::any_of(
            structural, [](const auto& f) {
                return f.kind == mf::Defect::ConfigUnreadable;
            });
        out.push_back({
            .kind    = FindingKind::SubosManifest,
            .level   = FindingLevel::Error,
            .target  = subosName,
            .detail  = detail,
            // An unreadable file is not repaired: rewriting it would discard a
            // workspace no one has managed to parse. Everything else is a
            // missing or unusable block, which `--fix` can add.
            .remedy  = unreadable
                ? std::format("inspect {}",
                              Config::display_path(mf::config_path(subosDir)))
                : "xlings self doctor --fix",
        });
        return out;
    }

    auto doc = mf::read_document(subosDir);
    if (!doc) return out;                      // D1 already covered this
    const auto info = mf::parse(*doc);

    const auto installed = [&](std::string_view binding) {
        const auto at = binding.find('@');
        if (at == std::string_view::npos) return false;
        const std::string name(binding.substr(0, at));
        const std::string version(binding.substr(at + 1));
        const auto* vi = xvm::get_vinfo(db, name);
        if (!vi) return false;
        // Namespaced installs record `<ns>:<version>`, so a bare match is not
        // enough -- compare the version tail.
        return std::ranges::any_of(vi->versions, [&](const auto& entry) {
            const auto& key = entry.first;
            if (key == version) return true;
            const auto colon = key.find(':');
            return colon != std::string::npos && key.substr(colon + 1) == version;
        });
    };

    // D2 — an envs section whose owner is not installed here. A user's view
    // made before part 2 copied the system's (its packages export them from
    // the layer below): not an orphan of the view's.
    const bool view = !Config::paths().systemLayer.empty();
    for (const auto& provider : info.envs) {
        if (installed(provider.binding) || view) continue;
        out.push_back({
            .kind    = FindingKind::SubosEnvOrphan,
            .level   = FindingLevel::Error,
            .target  = subosName,
            .version = provider.binding,
            .detail  = std::format(
                "subos '{}' exports {} variable(s) for '{}', which is not "
                "installed here", subosName, provider.decls.size(),
                provider.binding),
            .remedy  = "xlings self doctor --fix",
        });
    }

    // D3/D4 — over the resolved set, so both see exactly what activation will.
    //
    // select_effective first, for the same reason: a dormant provider (a second
    // version whose sibling is the active one) contributes nothing, so
    // reporting that it "would export an unexpanded path" describes an export
    // that will not happen. D2 above deliberately stays over the FULL set --
    // "recorded here but not installed here" is true of a dormant section too.
    const auto effective = mf::select_effective(info, active_in(Config::paths().homeDir, subosDir));
    const auto resolved = mf::resolve(effective, mf::Placeholders{
        .subosdir    = subosDir,
        .home        = luban::platform::get_home_dir(),
        .xlings_home = Config::paths().homeDir,
        .pkgdir_of   = [](std::string_view binding) -> fs::path {
            const auto at = binding.find('@');
            if (at == std::string_view::npos) return {};
            const std::string name(binding.substr(0, at));
            const std::string version(binding.substr(at + 1));
            const auto store = Config::paths().dataDir / "xpkgs";
            std::error_code ec;
            if (auto direct = store / name / version;
                fs::is_directory(direct, ec)) {
                return direct;
            }
            if (!fs::is_directory(store, ec)) return {};
            const auto suffix = "-x-" + name;
            for (const auto& entry : luban::platform::dir_entries(store)) {
                if (!entry.is_directory(ec)) continue;
                if (!entry.path().filename().string().ends_with(suffix)) continue;
                if (auto candidate = entry.path() / version;
                    fs::is_directory(candidate, ec)) {
                    return candidate;
                }
            }
            return {};
        },
    });

    for (const auto& v : resolved) {
        if (v.unresolved) {
            out.push_back({
                .kind    = FindingKind::SubosEnvUnresolved,
                .level   = FindingLevel::Error,
                .target  = subosName,
                .version = v.var,
                .detail  = std::format(
                    "{} would export an unexpanded path; its provider's "
                    "payload is missing", v.var),
                // Reinstalling the provider is what puts the payload back.
                // Only one is named even when several declared the variable:
                // a remedy the user can paste beats an exhaustive one.
                .remedy  = v.providers.empty() ? std::string{}
                    : std::format("xlings install {}", v.providers.front()),
            });
        }
        if (v.conflicted) {
            std::string names;
            for (const auto& b : v.providers) {
                if (!names.empty()) names += ", ";
                names += b;
            }
            out.push_back({
                .kind    = FindingKind::SubosEnvConflict,
                // A warning, not an error: resolution is deterministic and the
                // subos works. What is wrong is that one of these packages is
                // silently not getting what it asked for.
                .level   = FindingLevel::Warning,
                .target  = subosName,
                .version = v.var,
                .detail  = std::format("{} is claimed by {}", v.var, names),
            });
        }
    }

    // D6 — a package bound at several versions with nothing able to say which.
    //
    // Not every duplicate: two versions where one is active is ordinary, and
    // the dormant section is exactly what lets `xlings use pkg@<older>` restore
    // an environment without reinstalling. Activation already drops it
    // (manifest::select_effective).
    //
    // What is reportable is the subset with NO active version -- `xvm.add(name)`
    // with no version registers a root without one, which is what mesa,
    // libglvnd and nvidia-gl-host-link do. For those every provider
    // contributes, so a second version really does export every variable twice.
    // That is the state that enumerated one GPU as two.
    //
    // The predicate is mf::contested_bindings, and --fix calls that same
    // function rather than an equivalent one written here. Three report/repair
    // pairs in this repo have drifted, each showing up as a finding that
    // repairing does not clear.
    const auto activeInSubos = active_in(Config::paths().homeDir, subosDir);
    for (const auto& dup : mf::contested_bindings(info, activeInSubos)) {
        std::string names;
        for (const auto& b : dup.bindings) {
            if (!names.empty()) names += ", ";
            names += b;
        }
        out.push_back({
            .kind    = FindingKind::SubosDoubleBinding,
            // Error: the observable effect -- a device enumerated twice, a
            // search path with two of everything -- is a wrong result, not a
            // cosmetic one.
            .level   = FindingLevel::Error,
            .target  = subosName,
            .version = dup.name,
            .detail  = std::format(
                "'{}' is bound {} times in subos '{}' ({}) and has no active "
                "version, so every one of them contributes",
                dup.name, dup.bindings.size(), subosName, names),
            // The command names ONE version -- the highest -- so it runs as
            // printed; the placeholder `<one of: ...>` it used to carry could
            // not. The alternatives go in the note: the user is otherwise left
            // choosing between two strings with nothing to tell them apart.
            .remedy  = [&] {
                std::vector<std::string> vs;
                for (const auto& b : dup.bindings) {
                    vs.emplace_back(mf::binding_version(b));
                }
                version_order::sort_desc(vs);
                // `name@version`, the spelling every other doctor remedy
                // uses for `use`, and the one E2E-64 reads as "a decision".
                return std::format("xlings use {}@{}", dup.name,
                                   vs.empty() ? std::string{} : vs.front());
            }(),
            .remedyNote = [&] {
                std::string vs;
                for (const auto& b : dup.bindings) {
                    if (!vs.empty()) vs += ", ";
                    vs += std::string(mf::binding_version(b));
                }
                return "bound versions: " + vs;
            }(),
        });
    }

    // D5 — the manifest and this SubOS's active XVM runtime must agree
    // exactly. Finding the declared version elsewhere in the global DB is not
    // enough: many payload versions coexist globally by design, while one
    // SubOS has one active core runtime.
    const auto runtimePayloadExists = [&](std::string_view binding) {
        if (!mf::is_binding(binding)) return false;
        const std::string name(mf::binding_name(binding));
        const auto wanted = mf::binding_version(binding);
        const auto* vi = xvm::get_vinfo(db, name);
        if (!vi) return false;
        for (const auto& [version, data] : vi->versions) {
            if (!mf::version_is_active(wanted, version) || data.path.empty()) {
                continue;
            }
            std::error_code ec;
            const auto expanded = xvm::expand_path(
                data.path, Config::paths().homeDir.string());
            if (fs::exists(expanded, ec) && !ec) return true;
        }
        return false;
    };

    if (mf::is_binding(info.runtime)) {
        const auto runtimeName = std::string(mf::binding_name(info.runtime));
        const auto activeIt = workspace.find(runtimeName);
        const std::string activeVersion = activeIt == workspace.end()
            ? std::string{} : activeIt->second;
        const auto mismatch = mf::check_runtime_activation(
            info, activeVersion, runtimePayloadExists(info.runtime));
        if (!mismatch) return out;

        // A cold default SubOS records its runtime authority before that
        // payload is materialized, while `self install` intentionally stays
        // lightweight and does not download it. There is no split state until an
        // active runtime exists. Keep the declaration visible as a warning;
        // an active mismatch or an active runtime whose payload disappeared
        // remains an error.
        // Nothing active is the same answer whether or not another SubOS has
        // brought the payload into the store (a Luban root's glibc): nothing
        // HERE links it yet.
        const bool unmaterializedDeclaration = activeVersion.empty();

        const auto active = mismatch->active.empty()
            ? std::string("<none>") : mismatch->active;
        std::string detail = std::format(
            "subos '{}' declares runtime {}, but its active XVM runtime is {}",
            subosName, mismatch->declared, active);
        if (mismatch->payloadMissing) {
            detail += std::format("; declared runtime payload {} is missing",
                                  mismatch->declared);
        }

        // Two ways out, and "create a new SubOS" is neither of them.
        //
        //   adopt   -- record what this subos is actually running. `--fix`
        //              does this, and it is what a home upgraded from before
        //              `subos_info` existed needs: the declaration was written
        //              by the upgrade, not chosen by anyone.
        //   migrate -- install the declared runtime and activate it. That path
        //              already works, because activating the DECLARED version
        //              is exactly what the use guard permits.
        //
        // Naming only "create a new SubOS" made this a dead end it never was.
        const bool differentActive = !mismatch->active.empty()
            && mismatch->active != mismatch->declared;
        // Declared and not installed: nothing here links it -- a package
        // that does pulls it in when it is installed -- so it is installed
        // with the first package that needs it. A fact, not a warning; it was
        // one, on every fresh home after its first install, and the first
        // thing an upgrade reported.
        const bool nothingNeedsIt = unmaterializedDeclaration;
        if (nothingNeedsIt) {
            out.push_back({
                .kind    = FindingKind::SubosRuntimeMissing,
                .level   = FindingLevel::Notice,
                .target  = subosName,
                .version = mismatch->declared,
                .detail  = std::format("subos '{}' declares runtime {}; it is installed with the "
                                       "first package that needs it", subosName, mismatch->declared),
            });
        } else {
            if (differentActive) {
                detail += std::format(
                    "; nothing here was ever activated against {}",
                    mismatch->declared);
            }
            out.push_back({
                .kind    = FindingKind::SubosRuntimeMissing,
                .level   = unmaterializedDeclaration
                    ? FindingLevel::Warning : FindingLevel::Error,
                .target  = subosName,
                .version = mismatch->declared,
                .detail  = std::move(detail),
                .remedy  = differentActive
                    ? std::string("xlings self doctor --fix")
                    : std::format("xlings install {}", mismatch->declared),
                .remedyNote = differentActive
                    ? std::format(
                        "adopts {}; to migrate instead: `xlings install {}` then "
                        "`xlings use {} {}`",
                        mismatch->active, mismatch->declared,
                        mf::binding_name(mismatch->declared),
                        mf::binding_version(mismatch->declared))
                    : std::string{},
            });
        }
    }

    // D6 — the declaration and the SYSROOT disagree.
    //
    // Every check above compares a record against another record. Both are
    // written by us, so both can be wrong in the same direction and agree --
    // which is exactly what happened: two subos on a measured home declared
    // glibc@2.44 while `lib/libc.so.6` pointed into the glibc 2.39 payload,
    // their workspace named no runtime at all, and D5 therefore said nothing.
    // The symlink was sitting there the whole time and no code read it.
    //
    // Reported, never repaired. Which of the two is right is not decidable
    // here -- the declaration may be the intent and the sysroot the accident,
    // or the reverse -- and silently rewriting a declaration changes what the
    // subos claims to BE. That is a decision with a person on the other end.
    fs::path servedVia;
    if (const auto served = mf::sysroot_runtime(subosDir, &servedVia);
        !served.empty() && mf::is_binding(info.runtime)
        && served != info.runtime) {
        // Relative to the subos, so the reader can go and look at it.
        const auto shown = servedVia.lexically_relative(subosDir).empty()
            ? servedVia : servedVia.lexically_relative(subosDir);
        out.push_back({
            .kind    = FindingKind::SubosRuntimeDrift,
            .level   = FindingLevel::Warning,
            .target  = subosName,
            .version = info.runtime,
            // Names the SERVED binding, not its family. The two sides are
            // usually the same package at different versions, and "links
            // against glibc, not what the declaration promises" is a sentence
            // about nothing.
            .detail  = std::format(
                "subos '{}' declares runtime {}, but {} points into {} -- a "
                "binary built here links against {}, not against {}",
                subosName, info.runtime, shown.string(), served, served,
                info.runtime),
            .remedy  = std::format("xlings use {} {}",
                                   mf::binding_name(served),
                                   mf::binding_version(served)),
            .remedyNote = std::format(
                "adopts what is serving; or `xlings install {}` to make the "
                "declaration true", info.runtime),
        });
    }

    // D7 — the subos describes itself but cannot say what it runs.
    //
    // A Notice, and deliberately not an error: it is the HONEST outcome of a
    // backfill with no evidence, and it is strictly better than the constant
    // that used to be written here. It must be visible (something downstream
    // will degrade) without making `self doctor` exit non-zero on a home that
    // has nothing wrong with it -- see UnverifiedPayload for the same call.
    if (info.schema_version != 0 && info.runtime.empty()) {
        out.push_back({
            .kind    = FindingKind::SubosRuntimeUnknown,
            .level   = FindingLevel::Notice,
            .target  = subosName,
            .detail  = std::format(
                "subos '{}' does not record a runtime -- nothing here "
                "declares, activates or serves one, so tools that need to "
                "know which libc this is will fall back", subosName),
            // `--reconfig`: glibc's config is what records the runtime, and
            // an install that finds glibc already configured in this subos
            // no longer runs it (#632) -- without the flag this printed
            // command would do nothing.
            .remedy  = "xlings install glibc --reconfig",
            .remedyNote = "then the runtime will be recorded",
        });
    }
    return out;
}

// Which payload a dangling sysroot link was pointing at, as `<store>/<ver>`.
//
// The grouping key for the report: a release that leaked left its whole
// footprint behind -- 274 links for one glib, 98 for one musl -- and the user
// needs to read "these 98 belong to the musl you removed", not 98 paths. A
// target outside the payload store gets its parent directory instead, which
// is the most specific thing that is still true about it.
// String arithmetic rather than `fs::path` iteration, deliberately. libc++
// gives the path iterators only the comparisons C++20 requires, and a
// range-for over a path does not compile in this translation unit at all --
// the same shape as `it != fs::directory_iterator{}`, which is Linux-only for
// the same reason. Two path components is all this needs, and taking them by
// separator is portable everywhere.
std::string dangling_payload_key_(const fs::path& target,
                                  const fs::path& payloadRoot) {
    const auto rootStr = payloadRoot.string();
    const auto targetStr = target.string();
    if (!rootStr.empty() && targetStr.starts_with(rootStr)) {
        constexpr std::string_view separators = "/\\";
        std::string_view rest{targetStr};
        rest.remove_prefix(rootStr.size());
        if (const auto begin = rest.find_first_not_of(separators);
            begin != std::string_view::npos) {
            rest.remove_prefix(begin);
            // <package>/<version> identifies the payload; everything below it
            // is one file of that payload.
            const auto first = rest.find_first_of(separators);
            if (first == std::string_view::npos) return std::string(rest);
            const auto second = rest.find_first_of(separators, first + 1);
            return std::string(second == std::string_view::npos
                                   ? rest
                                   : rest.substr(0, second));
        }
    }
    return target.parent_path().string();
}


// The versions DB file (<home>/data/versions.json) and the home config's
// `versions` field disagree.
//
// save_versions writes both in one dump, so a current xlings cannot produce
// this; an older client's write or a hand edit can. Readers trust the file
// only while its stamp names the config's current stat (load_versions_json),
// so such an edit is NOT hidden -- readers fall back to the config -- but
// the derived copy is stale until the next save_versions rewrites it.
// Compared by exact dump, not by entry count: "same count, different
// content" is precisely the divergence that matters. Unreadable on either
// side is NO finding -- readers fall back to the other source, and a
// corrupt file has its own reporting.
std::vector<Finding> detect_versions_sources_() {
    std::vector<Finding> out;
    auto& p = Config::paths();
    // A home that keeps a record per release (design 2026-12-29): one that cannot be read, and one edited by hand.
    const auto place = state::place_of_home(p.homeDir);
    const auto unreadable = unreadable_releases(p.homeDir);
    for (const auto& [file, why] : unreadable) {
        const auto release = state::release_named(file);
        const auto coordinate = std::format("{}@{}", release.package, release.version);
        out.push_back({
            .kind    = FindingKind::VersionsDbDivergence,
            .level   = FindingLevel::Error,
            .target  = coordinate,
            .detail  = std::format("{}: its record {} cannot be read: {}", coordinate, Config::display_path(place.records / file), why),
            .remedy  = std::format("xlings install {} --reconfig -y", coordinate),
        });
    }
    for (const auto& file : state::edited(place)) {
        if (unreadable.contains(file)) continue;
        out.push_back({
            .kind    = FindingKind::VersionsDbDivergence,
            .level   = FindingLevel::Warning,
            .target  = "versions",
            .detail  = std::format("{} was edited, and {} has it as it was", Config::display_path(place.records / file),
                                   Config::display_path(place.index)),
            .remedy  = "xlings self doctor --fix",
            .remedyNote = "removes the index, which is made again of the records",
        });
    }
    const auto dbPath = versions_db_path(p.homeDir);
    std::error_code ec;
    if (!fs::is_regular_file(dbPath, ec) || ec) return out;

    nlohmann::json dbRoot = nlohmann::json::value_t::discarded;
    try {
        dbRoot = nlohmann::json::parse(
            luban::platform::read_file_to_string(dbPath.string()), nullptr, false);
    } catch (...) {
        return out;
    }
    if (!dbRoot.is_object()) return out;

    // The home config's OWN field -- not load_versions_json's answer, which
    // prefers the file and could never disagree with itself.
    auto doc = read_home_config(p.homeDir);
    if (!doc.is_object()) return out;
    auto field = doc.find("versions");
    if (field == doc.end() || !field->is_object()) return out;

    // The DB file is the WRAPPER save_versions writes ({format, stamp,
    // versions}); its `versions` member is what the home config's field
    // must equal. Comparing the wrapper against the bare field reported a
    // divergence on every healthy home -- measured locally, immediately
    // after the wrapper format landed: same bytes, wrong tree.
    auto wrapped = dbRoot.find("versions");
    if (wrapped == dbRoot.end() || !wrapped->is_object()) return out;
    if (wrapped->dump() == field->dump()) return out;
    out.push_back({
        .kind    = FindingKind::VersionsDbDivergence,
        .level   = FindingLevel::Warning,
        .target  = "versions",
        .detail  = std::format(
            "{} and the `versions` field in {} disagree; dispatch reads the "
            "file when its stamp matches the config, and falls back to the "
            "config while it does not -- the two copies are not the same",
            Config::display_path(dbPath),
            Config::display_path(p.homeDir / ".xlings.json")),
        .remedy  = "xlings self doctor --fix",
        .remedyNote = "removes the derived file; the home config stays authoritative",
    });
    return out;
}

// Is the file every shim dispatches through the xlings this home says it runs?
//
// TWO SHAPES, ONE FINDING. Reported separately because the user's next move
// differs, and because each is evidence the other cannot supply:
//
//   * the active binding names a version, the FILE reports another. Provable
//     divergence -- the writer is `use`/`install` of the xlings package, so
//     the only ways to reach this state are a hand-copied binary or a failed
//     replacement. Live on a real home while this was written: the binding
//     said `local:0.4.51` and the file was 2026.8.11.1.
//   * the file is behind a version this home already has on disk. Directional
//     on purpose -- "not equal" would fire on every deliberately pinned entry,
//     and the half that bites is only ever "the entry is older".
//
// The version comes from RUNNING the binary (entry_binary::version_of), not
// from a record. Checking a record against another record is what let the
// original divergence stand: `.xlings.json` and the versions DB agreed with
// each other and neither described the file. ~60ms, measured, once per run.
//
// An unreadable entry produces NOTHING. No observation is not a verdict --
// the same rule `registered`/`kRegisteredUnrecorded` follows one module over.
// Whether the payload of the selection `bound` (`xim:2026.12.18.1`, or a bare version) holds a door:
// one placed, or an image a door is taken from (xself::payload_door).
bool selected_payload_has_door_(std::string_view bound) {
    const auto colon = bound.rfind(':');
    const auto ns = colon == std::string_view::npos ? std::string_view{"xim"} : bound.substr(0, colon);
    const auto version = colon == std::string_view::npos ? bound : bound.substr(colon + 1);
    const auto payload = Config::global_data_dir() / "xpkgs" / std::format("{}-x-xlings", ns) / version;
    std::error_code ec;
    return fs::is_regular_file(payload / "bin" / xvm::shim_filename("xlings"), ec)
        || fs::is_regular_file(payload / "xlings.okb", ec);
}

std::vector<Finding> detect_entry_binary_(const DoctorState& st) {
    std::vector<Finding> out;
    auto& p = Config::paths();
    const auto entry = entry_binary::path_of(p.homeDir);
    const auto actual = entry_binary::version_of(entry);
    if (actual.empty()) return out;   // absent, or would not answer

    // The selected version, when the finding below already says the entry is behind it.
    std::string behindSelection;
    // What the home says is active for the `xlings` program, in this subos.
    if (auto it = st.running.find("xlings");
        it != st.running.end() && !it->second.empty()) {
        // The binding may be namespace-qualified (`local:0.4.51`); compare on
        // the version alone, since the file cannot report a namespace.
        std::string boundVersion = it->second;
        if (auto colon = boundVersion.rfind(':'); colon != std::string::npos) {
            boundVersion = boundVersion.substr(colon + 1);
        }
        // Nor the platform the release was taken from (`2027.1.2.2+openkal`).
        boundVersion = std::string(platforms::bare(boundVersion));
        // A binding that is not a version at all -- a sentinel like `latest`,
        // or anything a future client writes -- is NO OBSERVATION, not a
        // mismatch. Comparing it against the file would report drift on every
        // home that spells its binding that way. Same first-digit rule
        // entry_binary::version_of applies to the binary's own answer, so the
        // two sides of the comparison are qualified identically.
        const bool boundIsAVersion =
            !boundVersion.empty()
            && std::isdigit(static_cast<unsigned char>(boundVersion[0]));
        if (boundIsAVersion && boundVersion != actual) {
            // Reconcile toward the NEWER of the two, whichever side it is on.
            //
            // The obvious remedy -- "make the file match the binding" -- is
            // actively harmful in the case that produced this check: the
            // binding was a June `local:` build and the file was current, so
            // that command would have recreated the outage it is meant to
            // report. `use` rewrites the entry either way, so choosing the
            // newer side re-aligns the binding at no cost when the file is
            // ahead, and upgrades the file when the binding is ahead.
            const bool bindingIsNewer =
                version_order::compare(boundVersion, actual) > 0;
            const auto toward = bindingIsNewer ? it->second : actual;
            // A selected payload that holds a door (xlings#780): `use` is what already ran and
            // left the entry here -- a client before 2026.12.18.1 places no door from an image --
            // so naming it again names a command that does nothing. The install script places the
            // door over the home and keeps the rest (measured on a 2026.12.17.1 home).
            const bool doorUnplaced = bindingIsNewer && selected_payload_has_door_(it->second);
            if (bindingIsNewer) behindSelection = boundVersion;
            out.push_back({
                .kind    = FindingKind::EntryBinaryDrift,
                .level   = FindingLevel::Notice,
                .target  = "xlings",
                .version = actual,
                .detail  = std::format(
                    "bin/xlings reports {}, but this subos has {} active -- "
                    "every shim in the home dispatches through the file, not "
                    "the binding{}",
                    actual, it->second,
                    doorUnplaced ? "; the selected version's door is not in place" : ""),
                .remedy  = doorUnplaced ? entry_reinstall_command()
                                        : std::format("xlings use xlings {}", toward),
            });
        }
    }

    // Something newer sitting in the store. Payload dirs, not the versions DB:
    // the question is what this home COULD dispatch through, and a payload
    // with a binary in it is the direct evidence of that.
    std::string newest;
    std::string newestCoordinate;
    const auto xpkgs = Config::global_data_dir() / "xpkgs";
    std::error_code ec;
    if (fs::is_directory(xpkgs, ec)) {
        for (const auto& pkgDir : luban::platform::dir_entries(xpkgs)) {
            if (!pkgDir.is_directory()) continue;
            const auto storeName = pkgDir.path().filename().string();
            const auto sep = storeName.find("-x-");
            const auto name = sep == std::string::npos
                ? storeName : storeName.substr(sep + 3);
            if (name != "xlings") continue;
            const auto ns = sep == std::string::npos
                ? std::string{} : storeName.substr(0, sep);
            for (const auto& verDir : luban::platform::dir_entries(pkgDir.path())) {
                if (!verDir.is_directory()) continue;
                const auto version = verDir.path().filename().string();
                // Positive evidence only: a payload that failed to install is
                // not something this home can dispatch through.
                if (xim::stamped_incomplete(verDir.path())) continue;
                if (!fs::exists(verDir.path() / "bin"
                                / xvm::shim_filename("xlings"), ec)) continue;
                // A payload built for another platform cannot become this
                // home's entry, and the remedy this finding prints would fail
                // against it. Only a PROVABLE mismatch is excluded -- Unknown
                // stays eligible, the same rule PackageMatch::payloadForeign
                // follows.
                if (xim::classify_payload_platform(verDir.path())
                        == xim::PayloadPlatform::Foreign) continue;
                if (version_order::compare(version, actual) <= 0) continue;
                if (!newest.empty()
                    && version_order::compare(version, newest) <= 0) continue;
                newest = version;
                newestCoordinate = ns.empty()
                    ? std::format("xlings@{}", version)
                    : std::format("{}:xlings@{}", ns, version);
            }
        }
    }
    // The newest installed version being the selection is the finding above, said once.
    if (!newest.empty() && newest != behindSelection) {
        out.push_back({
            .kind    = FindingKind::EntryBinaryDrift,
            .level   = FindingLevel::Notice,
            .target  = "xlings",
            .version = actual,
            .detail  = std::format(
                "bin/xlings is {}, and {} is already installed here -- an "
                "older entry may not expand records a newer index wrote",
                actual, newestCoordinate),
            .remedy  = std::format("xlings use xlings {}", newest),
        });
    }
    return out;
}

namespace {
int cmd_doctor_(EventStream& stream, bool fix, bool resetMetadata, bool dryRun, bool showOk, bool deep, std::optional<std::string> scope, std::optional<std::string> subos);
}  // namespace

int cmd_doctor(EventStream& stream, bool fix, bool resetMetadata, bool dryRun, bool showOk, bool deep, std::optional<std::string> scope, std::optional<std::string> subos) {
    const int rc = cmd_doctor_(stream, fix, resetMetadata, dryRun, showOk, deep, std::move(scope), std::move(subos));
    // A home made for another place states that place in what a repair wrote (design 2026-12-25 §12.2).
    if (fix && !dryRun)
        if (const auto restated = xim::relocate_home(Config::paths().homeDir, Config::logical_home()); !restated) {
            log::error("{}", restated.error());
            return 1;
        }
    return rc;
}

namespace {
int cmd_doctor_(EventStream& stream, bool fix, bool resetMetadata, bool dryRun, bool showOk, bool deep, std::optional<std::string> scope, std::optional<std::string> subos) {
    // `--subos <name>` anchors this WHOLE process to that subos before
    // anything else reads Config -- `load_state_` below is what derives the
    // workspace, the shim table and the sysroot scope from it, and Config's
    // effective paths are cached, so overriding after that point would leave
    // some readers looking at the old subos. Both the override and the env
    // var are set, and for the same reason subos.cpp's `create`/`rebind` set
    // both: the override recomputes THIS process's cached paths, and
    // XLINGS_ACTIVE_SUBOS is what every subprocess this run spawns
    // (`xlings install`, `xlings use`, and — see the cross-subos walk near
    // the end of this function — a nested `self doctor --fix`) re-reads for
    // itself. Setting only the override would repair the right subos while
    // every command it prints or runs underneath still believed it was in
    // the one this process started in.
    if (subos) {
        const auto names = Config::list_subos_names();
        if (std::ranges::find(names, *subos) == names.end()) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::InvalidInput,
                .message = std::format("subos '{}' not found", *subos),
                .recoverable = false,
            });
            return 2;
        }
        xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", *subos);
        Config::set_active_subos_override(*subos);
    }

    // The home's runtime links (part 3 §4) made what the home has now: a
    // runtime removed by another client, or links never made.
    if (fix && !dryRun) {
        if (auto moved = abi::refresh(Config::paths().homeDir, "self doctor --fix"); moved)
            for (const auto& w : moved->what) log::println("runtime {}", w);
        // The runtime loader's cache (design 2026-12-18, D167), then the
        // generation's link to it.
        const auto cache = abi::host_cache(Config::paths().homeDir, "self doctor --fix");
        for (const auto& w : cache.what) log::println("loader cache {}", w);
        for (const auto& f : cache.findings) log::println("loader cache: {}", f);
    }

    // Administrator steps recipes declared and nobody could answer (part 3
    // §8.2): reported always, taken by --fix where somebody can be asked.
    if (const auto waiting = admin_steps::pending(Config::paths().homeDir); !waiting.empty()) {
        if (fix && !dryRun && !subos) {
            (void)admin_steps::settle(Config::paths().homeDir, {}, false, stream);
        } else {
            log::println("{} step(s) wait for administrator rights:", waiting.size());
            for (const auto& w : waiting) log::detail("{}: {}", w.why, admin_steps::command(w));
            log::next("xlings self doctor --fix", "at a terminal, to take them");
        }
    }

    // `--fix` implies `--deep`. Deliberate and load-bearing: the repair must
    // be able to act on findings only the payload audit produces, and
    // self_doctor_depth_test asserts it ("--fix retains the historical deep
    // detection surface").
    //
    // It is also expensive. Measured on a 124-package / 71 GB home: plain
    // `self doctor` 0.75s, `--fix --dry-run` 148-191s WITHOUT repairing
    // anything, because the audit walks every package at every version. That
    // cost is what makes `--fix` look dead, and the progress below is the
    // answer to THAT -- the user's complaint was silence, not duration.
    //
    // Decoupling the two would trade the wait for a quieter problem: a `--fix`
    // that no longer detects what only a deep scan finds. Getting the speed
    // without that trade means making the audit itself cheap -- payload
    // directories are immutable, so their scan results are cacheable by path
    // and mtime -- which is a separate change with its own risk surface.
    // See .agents/docs/2026-08-10-doctor-fix-hang-and-537.md (D2 vs D3).
    // What a system install contributes (design §4), said once at the top:
    // which binary is answering, and the system files it reads.
    {
        const auto entry = home::describe_entry(luban::platform::get_executable_path(),
                                                Config::paths().homeDir);
        if (entry.system)
            stream.emit(LogEvent{LogLevel::info, std::format(
                "entry: {} (a system package's; its package manager updates it)",
                entry.path.string())});
        // Without `<home>/bin/xlings` every shim is skipped and nothing this
        // home installs is on PATH (design part 2 §2.1). Any write command
        // links it; `--fix` does too.
        if (entry.system && xlings_binary_in_home(Config::paths().homeDir).empty()) {
            if (fix && !dryRun && ensure_system_entry_link(Config::paths().homeDir)) {
                stream.emit(LogEvent{LogLevel::info, "fixed: this home's entry now links to "
                                                     + entry.path.string()});
            } else {
                stream.emit(LogEvent{LogLevel::error, std::format(
                    "this home has no entry: nothing it installs is on PATH until it links to "
                    "{} -- run `xlings self doctor --fix` (or any install)", entry.path.string())});
            }
        }
        std::error_code ec;
        // The home's filesystem, when it is not one that does everything
        // natively: how xlings publishes there (design 2026-10-15-filesystem-capabilities).
        if (const auto caps = luban::platform::fs_caps(Config::paths().homeDir); caps.measured) {
            std::vector<std::string> differs;
            if (!caps.rename_no_replace)
                differs.push_back(caps.hard_links ? "no atomic rename flags: entries are published as hard links"
                                                  : "no atomic rename flags and no hard links: entries are renamed onto free names");
            if (!caps.symlinks && !luban::platform::on_windows()) differs.push_back("no symbolic links");
            if (!caps.case_sensitive && luban::platform::on_linux()) differs.push_back("names are not case-sensitive");
            if (!differs.empty()) {
                std::string what;
                for (const auto& d : differs) what += (what.empty() ? "" : "; ") + d;
                stream.emit(LogEvent{LogLevel::info, std::format("this home's filesystem: {} -- {}",
                                                                  caps.type.empty() ? "unknown" : caps.type, what)});
            }
        }
        if (const auto cfg = home::system_config_path(); fs::is_regular_file(cfg, ec))
            stream.emit(LogEvent{LogLevel::info, std::format(
                "system config: {} (defaults this home's .xlings.json overrides)", cfg.string())});
        if (const auto layer = home::system_layer())
            stream.emit(LogEvent{LogLevel::info, std::format(
                "system layer: {} (its programs follow this home's on PATH; `sudo xlings install --system` adds to it)", layer->string())});
    }

    const bool deepAudit = deep || fix;
    if (scope && !deepAudit) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "`--scope` requires `--deep` (or `--fix`, which implies it)",
            .recoverable = false,
        });
        return 2;
    }

    // Announce the boundary before catalog evaluation or payload walking. A
    // deep audit can legitimately take time on a large store; silence before
    // the first result is indistinguishable from the hang this mode replaces.
    if (deepAudit) {
        // `--scope` narrows the payload/runtime AUDIT. Every other check, and
        // every repair `--fix` performs, still covers the whole home -- so the
        // announce line says which, rather than letting the reader infer that
        // the run is confined to one package.
        stream.emit(LogEvent{
            LogLevel::info,
            scope
                ? std::format("deep audit scope: {} "
                              "(payload/runtime audit only; other checks and "
                              "repairs still cover this home)", *scope)
                : std::string("deep audit scope: all installed payloads"),
            /*passing=*/!scope,
        });
        std::cout.flush();
    }

    std::optional<xim::PackageCatalog> localCatalog;

    // One cache for this command. `--fix` re-detects after every repair phase,
    // and without this each of those re-walks every payload's bytes: measured
    // at 363 payloads / 73 GB, one pass alone was 2m3s before the in-process
    // ELF reader and 14s after it, times up to eight passes.
    //
    // Scoped to the command, not to the process and not to disk -- see
    // PayloadScanCache for why that boundary is the honest one.
    elfcheck::PayloadScanCache payloadCache{std::string(xim::kPayloadStampFile)};

    AuditSelection audit{.deep = deepAudit};
    audit.payloadCache = &payloadCache;

    // Which pass this is, so a repeated count does not read as a loop.
    //
    // A `--fix` legitimately audits several times, and every one of them
    // counts from zero. With only "auditing payloads 37/363" on screen that is
    // indistinguishable from the same scan restarting, and it was reported as
    // exactly that -- "重复 循环问题". The pass number is the whole fix.
    std::size_t auditPass = 0;

    // Both kinds, deliberately: the plain CLI renders LogEvent and ignores
    // ProgressEvent, while the TUI and the agent protocol consume
    // ProgressEvent and would show nothing for a LogEvent. Emitting one leaves
    // the other with the silence this exists to remove.
    audit.onProgress = [&stream, &auditPass](
                           std::size_t done, std::size_t total,
                           std::string_view target, std::string_view version) {
        stream.emit(ProgressEvent{
            .phase = "auditing",
            .percent = total ? static_cast<float>(done) / static_cast<float>(total) : 0.0f,
            .message = std::format("auditing payloads (pass {}) {}/{}",
                                   auditPass, done, total),
        });
        stream.emit(LogEvent{
            LogLevel::info,
            std::format("auditing payloads (pass {}) {}/{} — {}@{}",
                        auditPass, done, total, target, version),
            /*passing=*/true,
        });
        std::cout.flush();
    };

    // What the audit covered, once it has. Closes the "deep audit scope: ..."
    // line that opened it, and is the only channel that distinguishes an audit
    // of this whole home from an audit of one package -- see onAuditDone.
    audit.onAuditDone = [&stream, &auditPass](std::size_t scanned,
                                              std::size_t fromCache) {
        std::string detail = std::format(
            "deep audit (pass {}): {} payload(s) examined", auditPass, scanned);
        if (fromCache > 0) {
            detail += std::format(", {} unchanged since the last pass",
                                  fromCache);
        }
        stream.emit(LogEvent{LogLevel::info, std::move(detail), /*passing=*/true});
        std::cout.flush();
    };
    // The catalog is needed by every plain report now, not only by the deep
    // audit or the repair — it is how a broken payload's owning package is
    // found so a remedy can be printed, or `xlings install` run against it.
    // Gating it on `deepAudit`/`fix` was D1's bug to fix: a plain `self
    // doctor` skipped this and then said "no package in any index provides
    // this entry" for releases the index plainly does provide — measured on
    // a real home, 100 entries (fd@10.4.2, go@1.26.2, …) that `--deep` alone
    // resolved correctly. Building it unconditionally costs one local index
    // read, not a network fetch (PackageCatalog::rebuild loads the synced
    // repo(s) already on disk) — the expense this used to be confused with is
    // the PAYLOAD walk `--deep` gates below, which is untouched.
    //
    // Failure to build is still not fatal outside `--scope` (`--scope`
    // requires `--deep`, checked above, and needs the catalog to resolve its
    // argument) — see Scan::probeAvailable for how the render layer tells
    // "the index could not be consulted" apart from "no package provides
    // this".
    localCatalog.emplace();
    {
        const auto rebuilt = localCatalog->rebuild();
        if (!rebuilt) {
            if (scope) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = std::format(
                        "cannot resolve deep audit scope '{}': {}",
                        *scope, rebuilt.error()),
                    .recoverable = false,
                });
                return 2;
            }
            localCatalog.reset();
        } else if (scope) {
            auto resolved = localCatalog->resolve_target(
                *scope, Config::system().os);
            if (!resolved) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = std::format(
                        "deep audit scope '{}' is missing or ambiguous: {}",
                        *scope, resolved.error()),
                    .recoverable = false,
                });
                return 2;
            }
            const auto payloadDir = audit_payload_dir_(*resolved);
            std::error_code ec;
            if (!fs::is_directory(payloadDir, ec)
                || !xim::payload_has_content(payloadDir)) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::InvalidInput,
                    .message = std::format(
                        "deep audit scope '{}' has no local payload at {}",
                        *scope, Config::display_path(payloadDir)),
                    .recoverable = false,
                });
                return 2;
            }
            audit.scope = std::move(*resolved);
        }
    }
    audit.probeAvailable = localCatalog.has_value();

    // One in-process probe cache for the whole command. The same candidate is
    // asked about once per finding it owns and again after repair passes.
    std::map<std::string, bool> probed;
    const std::string client = running_client();
    const CoordinateProbe probe =
        [&](const xvm::InstallCoordinate& coord) {
            const auto key = coord.canonical();
            if (const auto it = probed.find(key); it != probed.end()) {
                return it->second;
            }
            const bool ok = localCatalog
                && xim::resolve_local_coordinate(*localCatalog, key).has_value();
            probed.emplace(key, ok);
            return ok;
        };

    auto state = load_state_();

    // --reset-metadata runs before detection: an entry whose group is
    // unreadable makes its release unresolvable, which detection would
    // otherwise report as a different problem. It is the one repair that loses
    // information, which is why it has its own flag.
    RepairReport repair;
    if (resetMetadata) {
        if (auto reset = xvm::plan_metadata_reset(state.db); !reset.empty()) {
            auto lock = xvm::acquire_state_lock(Config::paths().homeDir);
            if (!lock) {
                repair.notes.emplace_back(glyph::mark(glyph::failed, "binding state"), std::format(
                    "cannot reset binding metadata: {}", lock.error()));
            } else {
                Config::reload_state();
                auto& mutableDb = Config::versions_mut();
                const auto replanned = xvm::plan_metadata_reset(mutableDb);
                if (xvm::apply_metadata_reset(mutableDb, replanned) > 0) {
                    Config::save_versions();
                    for (const auto& entry : replanned.entries) {
                        std::string codes;
                        for (const auto& code : entry.codes) {
                            if (!codes.empty()) codes += ", ";
                            codes += code;
                        }
                        // Name what was discarded. This is the one repair that
                        // loses information, so a bare count would be the
                        // wrong report.
                        repair.notes.emplace_back(glyph::mark(glyph::bullet, "metadata reset"),
                            std::format(
                                "{} dropped its release metadata ({}) and is "
                                "now switchable on its own — reinstall it to "
                                "restore the release",
                                xvm::display_coordinate(entry.target,
                                                        entry.version),
                                codes));
                    }
                }
            }
        }
        state = load_state_();
    }

    ++auditPass;
    auto scan = detect_(state, probe, audit);

    if (!fix) {
        render_(scan, repair, fix, dryRun, showOk, stream);
            return count_(scan).issues() == 0 ? 0 : 1;
    }

    const int before = count_(scan).issues();

    // What each entry contributed to `before`, snapshotted while the initial
    // scan still exists (`refresh()` overwrites `scan` below).
    //
    // Needed because `healed` is measured in FINDINGS and `pruned` counts
    // REGISTRATIONS, and one dropped registration can take two findings with
    // it -- a broken payload and the inactive-version entry beside it. The
    // subtraction that used `pruned` under-subtracts by exactly that
    // difference, and whatever it leaves behind is reported as healing. Only
    // entry-keyed
    // findings are attributed; the shim table is one problem for the whole
    // table however many names it covers, and a table that is correct
    // afterwards was genuinely repaired.
    std::map<std::pair<std::string, std::string>, int> initialEntryIssues;
    for (const auto& f : scan.findings) {
        if (f.target.empty() || f.version.empty()) continue;
        const bool countsAsIssue =
            f.kind == FindingKind::BrokenPayload
            || f.kind == FindingKind::LegacyAliasShim
            || f.kind == FindingKind::InactiveInstalled
            || (f.kind == FindingKind::BindingState
                && f.level != FindingLevel::Notice)
            || (f.kind == FindingKind::AliasUnresolved
                && f.level == FindingLevel::Error);
        if (!countsAsIssue) continue;
        ++initialEntryIssues[{f.target, f.version}];
    }

    const CommandRunner run = [](const std::string& cmd) { return run_unattended(cmd); };

    // Guarded here, not inside repair_other_subos_walk_: a child invoked
    // WITH --subos is already anchored to one subos and must not walk
    // again, or two subprocesses would race to repair each other's findings
    // (and, unguarded, never terminate).
    const bool alreadyAnchored = subos.has_value();

    if (dryRun) {
        repair_relocation_(state, /*dryRun=*/true, repair);
        repair_home_layout_(scan, /*dryRun=*/true, repair);
        repair_local_(state, scan, repair, /*dryRun=*/true);
        repair_payloads_(state, scan, probe, /*dryRun=*/true, repair);
        repair_incomplete_(scan, client, run, /*dryRun=*/true, repair);
        repair_swept_(scan, client, run, /*dryRun=*/true, repair);
        repair_host_facts_(scan, client, run, /*dryRun=*/true, repair);
        repair_inactive_(scan, client, run, /*dryRun=*/true, repair);
        if (!alreadyAnchored) {
            repair_other_subos_walk_(scan, client, /*dryRun=*/true,
                                     repair);
        }
        render_(scan, repair, fix, dryRun, showOk, stream);
            return count_(scan).issues() == 0 ? 0 : 1;
    }

    // Re-read and re-detect between phases.
    //
    // Not a precaution: the payload repairs run in SUBPROCESSES that write the
    // state file, while this process still holds the copy it read at startup.
    // Without the reload, a cure that is purely a re-registration -- which is
    // what the ladder mostly does -- reads as a failure, and only repairs that
    // happened to restore a directory on disk appear to work.
    const auto refresh = [&] {
        Config::reload_state();
        state = load_state_();
        ++auditPass;
        scan  = detect_(state, probe, audit);
    };

    // Phase 1: the cheap metadata repairs, BEFORE the ladder.
    //
    // A dangling edge is not only a finding of its own -- it makes its
    // release unresolvable, and registration validates the whole release. So
    // an unpruned edge makes `xlings install` refuse, which is the ladder's
    // R2 failing for a reason the ladder cannot see and R3 then reacting to by
    // removing a working package. Clearing them first is what lets the install
    // that follows actually succeed.
    // Phase 0: a home that moved.
    //
    // Before everything, because every later phase reads the paths this one
    // corrects. Left until after the ladder, the ladder would have spent the
    // run reinstalling payloads that are already on disk and pruning the ones
    // it could not reinstall.
    if (state.relocation) {
        repair_relocation_(state, /*dryRun=*/false, repair);
        // The catalog was built before this, from an index cache whose recipe
        // paths named the old root -- so every "is this reinstallable" answer
        // in it, and every memoised answer beside it, is a `no` about a
        // package the index does provide. Left stale, the ladder below cannot
        // reinstall anything and the prune takes what it could not.
        // Measured: 45 registrations dropped where the same home, unmoved,
        // repaired 40 of them by reinstalling.
        if (localCatalog) {
            probed.clear();
            if (!localCatalog->rebuild(true)) localCatalog.reset();
            audit.probeAvailable = localCatalog.has_value();
        }
        refresh();
    }

    repair_home_layout_(scan, /*dryRun=*/false, repair);
    repair_state_(repair);
    repair_other_subos_(state, repair);
    repair_local_(state, scan, repair);
    refresh();

    // Phase 2: the payload ladder.
    const auto announce = [&stream](std::string_view msg) {
        stream.emit(LogEvent{LogLevel::info, std::string(msg)});
        std::cout.flush();
    };
    repair_payloads_(state, scan, probe, /*dryRun=*/false, repair, announce,
                     localCatalog ? &*localCatalog : nullptr);
    refresh();

    // Phase 2.5: subos this run does not own. See repair_other_subos_walk_
    // for why this has to be a subprocess per subos and why `--subos`
    // disarms it (alreadyAnchored, computed before the dry-run branch above).
    if (!alreadyAnchored) {
        repair_other_subos_walk_(scan, client, /*dryRun=*/false, repair,
                                 announce);
    }
    refresh();

    // Phase 2b: payloads whose own stamp records a failed install.
    //
    // After the ladder and after a reload, so a payload the ladder already
    // reinstalled is no longer reported here -- the refresh above re-reads the
    // stamp, and a successful install overwrites the failure marker.
    repair_incomplete_(scan, client, run, /*dryRun=*/false, repair, announce);
    refresh();

    // Phase 2c: payloads swept in from the shared runtime directory
    // (mcpp-community/mcpp#636). Also after a reload, for the same reason -- a
    // payload this repairs removes and reinstalls must be re-read before
    // anything downstream asks whether it is still there.
    repair_swept_(scan, client, run, /*dryRun=*/false, repair, announce,
                 localCatalog ? &*localCatalog : nullptr);
    refresh();

    // Phase 2d: configurations derived from host facts that changed. After
    // the payload repairs, which may have configured some of them already.
    repair_host_facts_(scan, client, run, /*dryRun=*/false, repair);
    refresh();

    // Phase 3: the cheap repairs again, on what the ladder left behind.
    //
    // Re-registering a package creates state: shims for programs that are
    // registered but not active, and a release whose members are not all
    // active because the entry point already was. Both are things phase 1
    // repairs -- they just did not exist yet when phase 1 ran. Measured: one
    // llvm re-registration produced 29 orphan shims and 29 incoherent-release
    // findings that a single-pass repair reported as unfixed.
    repair_state_(repair);
    repair_local_(state, scan, repair);
    refresh();

    // Phase 3.5: activate what is installed and inactive.
    //
    // LAST among the repairs that write the workspace, and that placement is
    // the fix for a real bug rather than a preference. It used to run before
    // the final `repair_state_`, so it activated a release and the
    // deactivation repair immediately afterwards took down whatever that
    // activation had knocked out of step -- the two traded the workspace back
    // and forth and `--fix` ended with more issues than it began with
    // (2026.8.1.1, measured: `gcc` and `ld` left with no active version).
    //
    // Running last means every teardown has already settled, so this acts on a
    // workspace nothing else is about to rewrite. The preflight in detection
    // (activation_conflict_) is what stops it from creating a NEW disagreement
    // for the next run to trip over; the ordering here is what stops it from
    // being undone within this one.
    //
    // Still after the payload ladder for the original reason: a package whose
    // payload was missing is both broken AND inactive, and `use` on a payload
    // that is not there fails for a reason the user cannot act on.
    repair_inactive_(scan, client, run, /*dryRun=*/false, repair);
    refresh();

    // Phase 4: whatever is STILL a broken payload after the ladder had its
    // turn is dead. Prune it, then re-detect once more so the report shows the
    // result rather than the intent.
    prune_dead_registrations_(state, scan, repair);
    if (repair.pruned > 0) {
        refresh();
        // A prune can orphan a shim of its own -- the entry is gone, the file
        // is not.
        repair_local_(state, scan, repair);
        refresh();
    }

    const auto after = count_(scan);
    // Findings that disappeared because their registration was dropped are
    // not healed -- nothing about them was made to work. See
    // `initialEntryIssues` above for why this is not simply `repair.pruned`.
    int prunedIssues = 0;
    for (const auto& victim : repair.prunedEntries) {
        if (const auto it = initialEntryIssues.find(victim);
            it != initialEntryIssues.end()) {
            prunedIssues += it->second;
        }
    }
    repair.healed = std::max(0, before - after.issues() - prunedIssues);

    // Did `--fix` actually leave the home better than it found it?
    //
    // Nothing asked this until 2026.8.1.2, and the release before it shipped a
    // repair that undid another one: activating a release stranded members of
    // a second release, the deactivation repair then took those members down,
    // and the resulting "installed but inactive" entries were reported as new
    // findings. `--fix` ended with MORE issues than it started with, having
    // printed a hundred lines of `deactivated`, and the two repairs would go on
    // trading the workspace back and forth on every subsequent run.
    //
    // This does not fix anything. It is the assertion that makes that class of
    // bug announce itself on its FIRST run instead of hiding inside a long
    // successful-looking report. Repairs that can conflict are prevented from
    // conflicting elsewhere (see the preflight in repair_inactive_); this is
    // the backstop for the next one nobody predicted.
    if (after.issues() > before) {
        repair.regressed = true;
        repair.notes.emplace_back(
            glyph::mark(glyph::failed, "not converging"),
            std::format(
                "--fix started with {} issue(s) and ended with {} — a repair "
                "undid another. This is a bug in doctor, not in the home; "
                "please report it with the output above.",
                before, after.issues()));
    }

    // A ladder failure only still counts if the entry it covered is still a
    // finding somewhere. An entry that was pruned, or that a later phase
    // cured, is not an outstanding failure -- but one that merely moved to
    // another subos's ledger IS, which is why this asks the findings rather
    // than the counters.
    std::set<std::pair<std::string, std::string>> stillFound;
    for (const auto& f : scan.findings) {
        if (f.kind == FindingKind::BrokenPayload
            || f.kind == FindingKind::ForeignPayload
            // An IncompletePayload finding is an Error-level finding
            // `repair_incomplete_` explicitly tried to fix by re-running
            // install() (see its own comment). If the reinstall failed, the
            // marker is still on disk and this finding is re-detected by
            // `refresh()` the same as before the ladder ran -- so it must
            // gate the stamp/exit code exactly like a still-broken payload
            // does. Before this, a home whose ONLY remaining defect was a
            // failed reinstall could stamp `verifiedBy` and exit 0 while
            // install() had never actually succeeded.
            || f.kind == FindingKind::IncompletePayload
            // Same reasoning as IncompletePayload just above, for
            // repair_swept_'s remove-then-reinstall: a failure there
            // leaves the sweep fingerprint on disk, re-detected the same
            // way.
            || f.kind == FindingKind::SweptPayload
            // Its repair configures again; a record that still disagrees
            // with the host afterwards is the configuration still stale.
            || f.kind == FindingKind::HostFactsChanged) {
            stillFound.emplace(f.target, f.version);
        }
    }
    int outstanding = 0;
    for (const auto& entry : repair.failedEntries) {
        if (stillFound.contains(entry)) ++outstanding;
    }
    // A failed cross-subos child (repair_other_subos_walk_) is outstanding
    // work unconditionally -- unlike failedEntries it has no (target,
    // version) to look up in `stillFound`: the child exited already
    // anchored to a subos THIS process never re-detects, so there is
    // nothing here to re-check it against. Its mere presence in the list
    // means that subos was not repaired, full stop, and it must gate the
    // stamp and the exit code exactly like an outstanding failedEntries
    // victim does.
    outstanding += static_cast<int>(repair.failedSubos.size());
    // A `removedNotReinstalled` victim is outstanding the same way, and for
    // the same reason `failedSubos` is unconditional: R3 really did drop the
    // registration, so `stillFound` -- built from RE-DETECTED findings --
    // contains nothing to look this coordinate up against. The package is
    // gone from the home and gone from `scan.findings` in the same instant;
    // treating that as "no finding, therefore healed" is exactly the gap
    // this field exists to close.
    outstanding += static_cast<int>(repair.removedNotReinstalled.size());

    // Stamp the home with the client that just checked it.
    //
    // `.xlings.json:verifiedBy` records which xlings last confirmed this
    // home's registrations are readable in the running format -- distinct
    // from `.xlings.json:version`, which `self install` moves on every
    // upgrade whether or not anything was ever checked. Stamped here it
    // becomes the migration marker: the hint appears while a home is ahead
    // of its last verification and stops once a `--fix` has actually
    // migrated the packages.
    //
    // Gated on the repairs THIS PASS OWNS (`outstanding`), not on a spotless
    // home: doctor also reports things `--fix` is not responsible for --
    // unresolvable aliases, shim anchoring, another subos's broken payload --
    // and requiring zero of those would mean the marker never lands and the
    // hint nags forever about a migration that already happened. A foreign
    // payload is one such finding, so it no longer gates the stamp either.
    //
    // A read-only home is a legitimate environment (a sandbox, a read-only
    // mount), and this used to be the one writer in the run that could not
    // survive one: it threw, reached no handler -- `self` is dispatched
    // before cli.cpp's top-level try -- and aborted the process with SIGABRT
    // *after* the whole report had been printed (issue #583). The
    // subos-manifest writer has caught and reported the identical failure
    // since it was written; the two now share one fate, which includes being
    // stamped BEFORE the report, so a failure to stamp is a line IN it rather
    // than a stray one underneath.
    if (outstanding == 0) {
        if (auto stamped = Config::record_verified_version(
                std::string(Info::VERSION));
            !stamped) {
            repair.notes.emplace_back(
                glyph::mark(glyph::failed, "home stamp"),
                std::format("could not record the verified version in {}: {}",
                            Config::display_path(
                                Config::paths().homeDir / ".xlings.json"),
                            stamped.error()));
        }
    }

    render_(scan, repair, fix, dryRun, showOk, stream);

    return (after.issues() == 0 && outstanding == 0 && !repair.regressed)
        ? 0 : 1;
}
}  // namespace

}
