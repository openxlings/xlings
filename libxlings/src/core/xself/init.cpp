module xlings.core.xself.init;


import std;
import mcpplibs.os;
import xlings.core.view.present;
import xlings.core.view.late;
import luban.subos.rootfs;
import xlings.core.view.envs;
import xlings.core.view.content;
import luban.subos.roles;
import luban.subos.service.generation;
import luban.journal;
import xlings.core.config;
import xlings.core.platforms;
import xlings.core.system;
import xlings.core.view.scope;
import xlings.core.home_config;
import xlings.core.state.store;
import xlings.core.home_health;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import luban.subos.door;
import xlings.compat.xself;
import xlings.core.xself.profile_resources;
import xlings.core.xself.theme_resources;
import xlings.core.xself.scope_change;
import luban.subos.manifest;
import xlings.core.xim.commands;
import xlings.core.xim.retention;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import xlings.core.xvm.shim;
import xlings.core.xvm.shim_table;
import xlings.core.xvm.registration;
import xlings.core.xvm.slice;
import xlings.entry.record;
import xlings.core.xvm.runner;
import xlings.core.xvm.shim_identity;
import xlings.core.xvm.lock;
import xlings.core.entry_binary;
import xlings.core.home_identity;
import xlings.core.home;
import xlings.core.subos.root;
import xlings.core.subos.environment;
import xlings.core.utils;
import xlings.core.version_order;
import xlings.core.xim.extract;
import xlings.core.state.selection;
import xlings.entry.resolve;
import luban.subos.home_view;

namespace xlings::xself {

bool is_builtin_shim(std::string_view name) {
    for (auto n : SHIM_NAMES_BASE)
        if (n == name) return true;
    for (auto n : SHIM_NAMES_OPTIONAL)
        if (n == name) return true;
    return false;
}

std::vector<std::string> command_names_in(const fs::path& bin_dir) {
    std::vector<std::string> names;
    std::error_code ec;
    if (!fs::exists(bin_dir, ec)) return names;
    for (auto& entry : luban::platform::dir_entries(bin_dir)) {
        const auto file = entry.path().filename().string();
        if (file.ends_with(".okrun")) continue;
        auto name = program_name_of(file);
        if (!is_builtin_shim(name) && name != "xvm-alias") names.push_back(std::move(name));
    }
    std::ranges::sort(names);
    return names;
}

bool is_bootstrap_home_root(const fs::path& root) {
    std::error_code ec;
    if (root.empty() || !fs::exists(root / ".xlings.json", ec)) return false;
    if (!fs::exists(root / "bin", ec) || !fs::is_directory(root / "bin", ec)) return false;
    return fs::exists(root / "bin" / ("xlings" + std::string(program_suffix())), ec);
}

fs::path xlings_binary_in_home(const fs::path& home_dir) {
    const auto name = "xlings" + std::string(program_suffix());
    auto bin = home_dir / "bin" / name;
    if (fs::exists(bin)) return bin;

    // Bootstrap layout. Before `self init` runs, the binary sits directly at
    // `<home>/xlings`; a package can be installed into such a home, and its
    // shims have to point at something. All three of the shim-writing call
    // sites this replaced carried this fallback inline
    // (xvm/commands.cpp, xim/installer.cpp, libxpkg/types/script.cpp) --
    // dropping it left an installed package with an active version and no
    // file at all, which `self_doctor_anchor_shim_test.sh` caught on its very
    // first assertion.
    auto bootstrap = home_dir / std::string(name);
    if (fs::exists(bootstrap)) return bootstrap;

    return {};
}

bool ensure_system_entry_link(const fs::path& home_dir) {
    if (home_dir.empty()) return false;
    if (!xlings_binary_in_home(home_dir).empty()) return true;
    if (!luban::platform::on_posix()) return false;
    const auto exe = luban::platform::get_executable_path();
    if (!home::describe_entry(exe, home_dir).system) return false;
    std::error_code ec;
    const auto link = home_dir / "bin" / "xlings";
    fs::create_directories(link.parent_path(), ec);
    fs::create_symlink(exe, link, ec);
    if (ec) {
        log::debug("[xlings:self]: cannot link {} to {}: {}", link.string(), exe.string(),
                   ec.message());
        return false;
    }
    log::info("this home's xlings is the system's: {} -> {}", Config::display_path(link),
              exe.string());
    return true;
}

LinkResult create_shim(const fs::path& source, const fs::path& target) {
    std::error_code ec;

    if (!fs::exists(source, ec)) return LinkResult::Failed;

    // Free the target path. `fs::remove` alone is not enough on Windows: it
    // cannot delete a running executable, and the shim being rewritten here is
    // frequently `xlings.exe` itself during `self update`. The failure was
    // discarded, so the code went on to hard-link and copy over a path that
    // was still occupied and reported "failed to create shim ... the process
    // cannot access the file because it is being used by another process"
    // (issue #473) -- with the update half-applied.
    //
    // displace_locked_file renames the occupant aside on Windows, which works
    // on a running image, and is a plain unlink on POSIX.
    if (!free_shim_path(target)) {
        log::error("[xlings:self]: cannot free shim path {} "
                   "(a process is holding it open)", target.string());
        return LinkResult::Failed;
    }
    ec.clear();

    // The kind of link is the home's system's, as its name is.
    if (current_system().os != "windows") {
        // Unix: prefer relative symlink
        auto rel = fs::relative(source, target.parent_path(), ec);
        if (!ec && !rel.empty()) {
            // Spelled with `/`, which that system reads wherever the link was made.
            fs::create_symlink(fs::path(rel.generic_string()), target, ec);
            if (!ec) return LinkResult::Symlink;
        }
        ec.clear();
        // Fallback: absolute symlink
        fs::create_symlink(source, target, ec);
        if (!ec) return LinkResult::Symlink;
        ec.clear();
    }

    // Hardlink (Unix fallback / Windows primary)
    fs::create_hard_link(source, target, ec);
    if (!ec) return LinkResult::Hardlink;
    ec.clear();

    // Final fallback: copy
    const auto copied = mcpplibs::os::fs::copy_file(source, target);
    if (copied) {
        // Carry the entry's timestamp. The startup handoff tells "a copy of
        // the entry" from "an older build" by size and time without reading
        // either file, and a copy that looked newer would hand off on every
        // run of every tool.
        std::error_code tec;
        const auto when = fs::last_write_time(source, tec);
        if (!tec) fs::last_write_time(target, when, tec);
        return LinkResult::Copy;
    }

    log::error("[xlings:self]: the shim {} could not be made: {}",
        target.string(), copied.error().message());
    return LinkResult::Failed;
}

std::size_t ensure_subos_shims(const fs::path& target_bin_dir,
                               const fs::path& shim_src,
                               const fs::path& pkg_root) {
    if (!fs::exists(shim_src)) return 0;

    std::string ext = shim_src.extension().string();
    std::size_t failures = 0;

    for (auto name : SHIM_NAMES_BASE) {
        auto dst = target_bin_dir / (std::string(name) + ext);
        if (create_shim(shim_src, dst) == LinkResult::Failed) ++failures;
    }

    if (!pkg_root.empty()) {
        auto bin_dir = pkg_root / "bin";
        for (auto name : SHIM_NAMES_OPTIONAL) {
            auto opt_bin = bin_dir / (std::string(name) + ext);
            if (fs::exists(opt_bin)) {
                auto dst = target_bin_dir / (std::string(name) + ext);
                if (create_shim(shim_src, dst) == LinkResult::Failed) ++failures;
            }
        }
    }

    // COMPAT(0.4.8 → drop in 0.6.0): one-shot migration cleanup.
    compat::xself::v0_4_8::cleanup_legacy_alias_shims(target_bin_dir, shim_src);

    luban::platform::make_files_executable(target_bin_dir);
    return failures;
}

void ensure_parent_dirs_(const fs::path& file) {
    std::error_code ec;
    if (!file.parent_path().empty()) fs::create_directories(file.parent_path(), ec);
}

void write_if_missing_(const fs::path& path, std::string_view content) {
    if (fs::exists(path)) return;
    ensure_parent_dirs_(path);
    luban::platform::write_string_to_file(path.string(), std::string(content));
}

// Give a subos directory a valid `subos_info`, preserving everything else in
// the file. Idempotent: a block that already validates is left alone, so the
// envs packages declared into it survive.
void ensure_subos_manifest_(const fs::path& subos_dir) {
    namespace mf = luban::subos::manifest;
    auto path = subos_dir / ".xlings.json";

    // Which of the two things this run is doing, decided by the one fact that
    // distinguishes them.
    //
    // `ensure_home_layout` calls this on install AND on update, so it is a
    // CREATION on a fresh home and a DESCRIPTION on every home after that.
    // Getting it wrong in either direction is a defect with a name:
    //
    //   always Describe  a brand-new home's `default` records no runtime at
    //                    all, even though this run is the one making it and
    //                    the default is exactly what "nobody said otherwise"
    //                    means. Caught by E2E-67/S1.
    //   always Create    an upgraded home gets re-declared against whatever
    //                    the default is today, which is #547.
    //
    // Same test `subos.cpp` applies at its own fork: the config file's
    // existence, sampled BEFORE anything below writes one.
    const bool creating = !fs::exists(path);

    nlohmann::json json = nlohmann::json::object();
    if (!creating) {
        try {
            auto parsed = nlohmann::json::parse(
                luban::platform::read_file_to_string(path.string()), nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object()) {
                // Unreadable, not absent. Overwriting would throw away a
                // workspace we cannot see; leave it for doctor to report.
                log::warn("[xlings:self]: {} is not readable JSON; leaving it "
                          "alone (run `xlings self doctor`)",
                          Config::display_path(path));
                return;
            }
            json = std::move(parsed);
        } catch (...) { return; }
    }
    if (!json.contains("workspace")) json["workspace"] = nlohmann::json::object();
    if (mf::validate_block(json).empty()) return;

    const auto by = std::format("xlings {}", Info::VERSION);
    // The default runtime comes from the index, not from a constant compiled
    // into this binary. THIS path matters more than it looks: `self init` is
    // what lays down `subos/default`, and that is the manifest mcpp reads on a
    // first build in a fresh home -- the exact block that said `glibc@2.44`
    // while the only payload on disk was 2.44.2 (xim-pkgindex#692).
    //
    // Resolved here rather than through subos::resolve_default_runtime because
    // this file cannot import xlings.core.subos: subos imports xself, so that
    // edge would close a cycle. The index query lives one layer down, where
    // both callers can reach it.
    if (creating) {
        // Only on the creating side. describe_block never consults a default,
        // and resolving one anyway would rebuild the catalog on every repair
        // for an answer that is then discarded.
        struct DefaultRuntime { std::string binding; bool resolved; };
        const DefaultRuntime def = [] -> DefaultRuntime {
            // Queried by coordinate, recorded by name -- see the two
            // constants in manifest.cppm.
            const std::string pkg{mf::DEFAULT_RUNTIME_PACKAGE};

            // InstallReady, not LocalOnly, and this is the whole point of
            // the change: `self init` is where a subos gets its runtime
            // binding, and that binding is a CREATION-TIME property nothing
            // later rewrites. On a fresh home the index has never been
            // materialized, so a LocalOnly query cannot answer -- and the
            // fallback constant became, in practice, the value every new user
            // got. Measured on a first `mcpp build` in a fresh MCPP_HOME with
            // xlings 2026.8.27.3: `runtime_source` was `fallback`, and it
            // worked only because the constant happened to equal what the
            // index offered that day.
            //
            // "Answer from disk" is the wrong question when the answer is
            // about to be written down permanently. InstallReady makes the
            // index usable first -- and it degrades exactly the way this call
            // needs: a home that already has an index answers WITHOUT
            // touching the network, and a sync that cannot happen still ends
            // in nullopt, so the fallback below is unchanged for anyone
            // offline.
            //
            // Not writing anything is not an alternative. Downstream, an
            // absent runtime means "no declared runtime to bind to", and the
            // link falls back to the HOST -- loud, but not hermetic. Create
            // must produce a value; the choice is only between looking it up
            // and guessing it.
            if (auto v = xlings::xim::index_version_of(
                    mf::DEFAULT_RUNTIME_QUERY,
                    xlings::xim::CatalogAccess::InstallReady))
                return {pkg + "@" + *v, true};
            return {std::string(mf::DEFAULT_RUNTIME_FALLBACK), false};
        }();

        // Said out loud, matching what `subos new` already does on the same
        // fallback (subos.cpp). Both spellings of the remedy, because they
        // answer different situations -- the index has never been synced on
        // this machine, or the user knew the binding all along. Without this,
        // the only trace is `runtime_source` in a file nobody opens, and the
        // failure that eventually follows names a payload DIRECTORY rather
        // than a decision anyone remembers making.
        //
        // `log::` rather than an event: init runs before the stream exists.
        // A system whose programs take no C library of a package (macOS,
        // Windows, one that starts images itself) has nothing to bind.
        if (!def.resolved && Config::system().os == "linux") {
            log::warn("index could not answer which {} to bind to; using the "
                      "built-in {}. Run `xlings update`, or create the subos "
                      "explicitly with `--runtime <package>@<version>`.",
                      mf::DEFAULT_RUNTIME_PACKAGE, def.binding);
        }

        // Provenance is recorded HERE, unlike the rebuild paths in subos.cpp,
        // because this call can tell: the block is being written from nothing,
        // so `def` is what step 5 answered with -- and if some earlier step
        // outranked it, the values differ and nothing is claimed.
        auto runtime = mf::runtime_for(subos_dir, json, mf::Intent::Create,
                                       {}, def.binding);
        // Asked of the index, not derived from the name -- and only when the
        // index could answer at all. On the fallback path the query already
        // failed once; asking again would be a second round trip for the same
        // silence, and an ABI invented from the name is exactly the second
        // derivation this field exists to remove.
        std::string runtimeAbi;
        if (def.resolved && !mf::runtime_is_hosted(runtime)) {
            if (auto abi = xlings::xim::index_runtime_abi_of(
                    mf::runtime_query_for(runtime)))
                runtimeAbi = *abi;
        }

        json[std::string(mf::BLOCK)] = mf::make_block({
            .runtime   = runtime,
            .by        = by,
            .hostGlibc = luban::platform::host_glibc_version(),
            .intent    = mf::Intent::Create,
            .runtimeSource = runtime == def.binding
                ? std::string(def.resolved ? mf::RUNTIME_SOURCE_INDEX
                                           : mf::RUNTIME_SOURCE_FALLBACK)
                : std::string{},
            .runtimeAbi = std::move(runtimeAbi),
        });
    } else {
        json[std::string(mf::BLOCK)] =
            mf::describe_block(subos_dir, json, by,
                               luban::platform::host_glibc_version());
    }
    ensure_parent_dirs_(path);
    luban::platform::write_string_to_file(path.string(), json.dump(2));
}

// Profiles are written by profile_resources::write_profile, the one writer
// (a missing one is written; one of another version is replaced, what it
// held kept in <home>/logs/profile-upgrades/; one of this version is left as
// it is, edits included).
void write_or_upgrade_profile_(const fs::path& home_dir, const fs::path& path, std::string_view content) {
    (void)profile_resources::write_profile(home_dir, path, content);
}

// What every home's config states. Its callers, all through `ensure_home_layout`, hold the state lock for the
// whole of what they rewrite; the lock is re-entrant within a process.
std::expected<bool, std::string> ensure_home_config_defaults_(const fs::path& home_dir) {
    ensure_parent_dirs_(home_dir / ".xlings.json");
    return update_home_config(home_dir, [](nlohmann::json& json) {
        if (json.value("activeSubos", std::string()).empty()) json["activeSubos"] = "default";
        if (!json.contains("subos")) json["subos"] = nlohmann::json::object();
        if (!json["subos"].contains("default") || !json["subos"]["default"].is_object())
            json["subos"]["default"] = {{"dir", ""}};
        return true;
    });
}

namespace {
bool ensure_home_layout_(const fs::path& home_dir, bool sync_routes) {
    std::error_code ec;
    if (home_dir.empty()) return false;
    // Before anything is laid out: what the layout reads and writes is whole.
    if (const auto whole = home_health::make_whole(home_dir); !whole) {
        log::error("[xlings:self]: {}", whole.error());
        return false;
    }

    auto default_subos = luban::subos::HomeView{home_dir}.instance("default");
    auto dirs = {
        home_dir,
        home_dir / "bin",
        home_dir / "config" / "shell",
        home_dir / "data" / "xpkgs",
        home_dir / "data" / "runtimedir",
        home_dir / "data" / "xim-index-repos",
        home_dir / "data" / "local-indexrepo",
        default_subos / "bin",
        default_subos / "lib",
        default_subos / "usr",
        default_subos / "generations",
    };

    for (auto& dir : dirs) {
        fs::create_directories(dir, ec);
        if (ec) {
            log::error("[xlings:self]: failed to create {} - {}",
                       Config::display_path(dir), ec.message());
            return false;
        }
    }

    // What a home is made of needs symbolic links (its programs' shims, a
    // SubOS's links): a filesystem without them (FAT, exFAT) is named with
    // what to do, before anything half-works there. Windows' homes use
    // junctions and copies instead.
    if (!luban::platform::on_windows()) {
        if (const auto caps = luban::platform::fs_caps(home_dir); caps.measured && !caps.symlinks) {
            log::error("[xlings:self]: {} is on a filesystem without symbolic links ({}); a home needs them -- "
                       "set XLINGS_HOME to a directory on another filesystem",
                       home_dir.string(), caps.type.empty() ? "unknown" : caps.type);
            return false;
        }
    }

    auto current_link = luban::subos::HomeView{home_dir}.instance("current");
    luban::platform::create_directory_link(current_link, default_subos);

    // The home's identity (home_identity): written once, by the layout that
    // makes the directory a home, and never into a SubOS. A failure here is
    // reported and not fatal -- the legacy layout still answers for the home,
    // exactly as it does for one on read-only storage.
    if (!home_identity::has_marker(home_dir)) {
        if (auto w = home_identity::write_marker(home_dir); !w)
            log::warn("[xlings:self]: {} -- the home is recognised by its layout "
                      "until the marker can be written", w.error());
    }
    // Declared at creation (xlings.core.home): the deployment mode this home
    // was set up in, and the layout it is at. Inference is for markers that
    // predate modes; a home created now says what it is.
    {
        const auto source = home_dir == Config::paths().homeDir
            ? Config::paths().homeSource : home::Source::Default;
        const auto ctx = home::describe(home_dir, source);
        if (ctx.writable() && home_identity::has_marker(home_dir)) {
            (void)home::declare(home_dir,
                                ctx.modeDeclared ? std::nullopt : std::optional(ctx.mode),
                                home::kLayout);
        }
    }

    // Not write_if_missing_: every home that predates `subos_info` already has
    // this file, so "missing" is exactly the case that never fires on the
    // subos that matters most. `default` is where an ordinary user installs
    // everything, and a default without the block would make the whole
    // configuration layer inert on upgrade while looking installed.
    //
    // This is also the migration: `self init` runs on install and update, so an
    // old home repairs its default subos on the next either. Other subos in
    // that home are `subos doctor --fix`'s job -- init does not enumerate them.
    ensure_subos_manifest_(default_subos);
    write_if_missing_(home_dir / "data" / "xim-index-repos" / "xim-indexrepos.json", "{}");
    // Profile content lives in xlings.core.xself.profile_resources. We use
    // the version-aware writer so users who installed an older xlings get
    // their profile auto-upgraded on the next `self init` / `self update`,
    // while users on the current version preserve any local edits.
    write_or_upgrade_profile_(home_dir, home_dir / "config" / "shell" / "xlings-profile.sh",
                              profile_resources::bash_sh);
    write_or_upgrade_profile_(home_dir, home_dir / "config" / "shell" / "xlings-profile.fish",
                              profile_resources::fish);
    write_or_upgrade_profile_(home_dir, home_dir / "config" / "shell" / "xlings-profile.ps1",
                              profile_resources::pwsh);


    if (const auto written = ensure_home_config_defaults_(home_dir); !written) {
        log::error("[xlings:self]: {}", written.error());
        return false;
    }
    // The shipped example themes are xlings-owned files: self init and install refresh them from
    // the image (an okb payload carries images only; design 2026-12-16 D136/§5.5).
    (void)theme_resources::sync(home_dir, true);

    // A home whose entry is a runner has no xlings program among its names: the table alone, with
    // its launch records (design 2026-12-18 X7).
    const bool runnerHome = home_dir == Config::paths().homeDir && !Config::runner_entry().empty();
    // A home of another system is given no program of this one.
    if (!runnerHome && !Config::foreign_system()) ensure_system_entry_link(home_dir);
    auto xlings_bin = runnerHome ? Config::runner_entry() : xlings_binary_in_home(home_dir);
    if (runnerHome && sync_routes) {
        const auto sync = sync_shim_tables();
        if (!sync.root_error.empty()) return false;
    } else if (!xlings_bin.empty()) {
        // A home whose shims could not be written is not a laid-out home. It
        // used to report success anyway, which is how a failed Windows update
        // produced "healed" alongside the state that made it fail.
        if (auto failures = ensure_subos_shims(default_subos / "bin",
                                               xlings_bin, home_dir);
            failures != 0) {
            log::error("[xlings:self]: {} shim(s) could not be written into {}",
                       failures, (default_subos / "bin").string());
            return false;
        }

        // Rebuild the routing table here too, not only on install / use / remove.
        //
        // `ensure_subos_shims` places the entry binary's OWN names. Everything
        // else in the table is derived from the workspace, and a home that lost
        // entries to the scope defect (#582) has no way back without running
        // `self doctor --fix` by hand -- 172 names on a measured home, every one
        // of them an active program the user cannot invoke.
        //
        // Explicit self init and the install path both rebuild the table.
        // On a healthy home the diff is empty and costs one directory scan.
        //
        // Not fatal on failure: the table is derived and converges on the next
        // install / use, and a home whose shims are laid out IS laid out.
        if (sync_routes) {
            const auto sync = sync_shim_tables();
            if (!sync.root_error.empty()) return false;
            if (sync.changed()) {
                log::debug("routing table: +{} -{} ~{} shim(s)",
                           sync.added, sync.removed, sync.repointed);
            }

            // Every other bin directory too. The table sync above covers the
            // scope and the global subos; a home an older client upgraded has
            // stale shims in every subos and every project (#615), and this is
            // the path `self init` / `self install` give it back through.
            const auto repoint = repoint_stale_shims(home_dir);
            if (repoint.repointed != 0) {
                log::info("re-pointed {} shim(s) to the entry binary",
                          repoint.repointed);
            }
            for (const auto& [path, why] : repoint.failed) {
                log::warn("could not re-point {}: {}", Config::display_path(path),
                          why);
            }
        }
    }

    return true;
}
}  // namespace

bool ensure_home_layout(const fs::path& home_dir) {
    return ensure_home_layout_(home_dir, true);
}

int cmd_init(const InitOptions& opts) {
    auto& p = Config::paths();
    fs::path home = p.homeDir;
    if (opts.home) {
        std::error_code ec;
        home = fs::absolute(*opts.home, ec).lexically_normal();
        const auto raw = fs::absolute(p.rawHomeDir, ec).lexically_normal();
        const auto inside = [](const fs::path& a, const fs::path& b) {
            const auto rel = a.lexically_relative(b);
            return !rel.empty() && *rel.begin() != ".." && rel != ".";
        };
        if (home != raw && (inside(home, raw) || inside(raw, home))) {
            log::error("{} and the raw home {} contain one another; choose a directory outside it",
                       home.string(), raw.string());
            return 2;
        }
        // A different home already selected is replaced only on request.
        if (home != p.homeDir && p.homeDir != raw && !opts.force
            && home_identity::has_marker(p.homeDir)) {
            log::error("{} is already selected as this user's home; run `xlings self init --force "
                       "--home {}` to select {} instead (nothing is moved or deleted)",
                       p.homeDir.string(), home.string(), home.string());
            return 1;
        }
        fs::create_directories(home, ec);
        if (ec) {
            log::error("cannot create {}: {}", home.string(), ec.message());
            return 1;
        }
    }
    // Under the state lock: this rewrites shims in every subos, and a
    // concurrent install in another shell is writing the same directories.
    auto lock = xvm::acquire_state_lock(home);
    if (!lock) {
        log::error("{}", lock.error());
        return 1;
    }
    if (!ensure_home_layout(home)) return 1;
    if (opts.home) {
        // Published after the home initialized, so a failed init leaves the
        // previous selection in force (SPEC-010 §3).
        const auto locator = Config::home_locator_path(p.rawHomeDir);
        std::error_code ec;
        if (home == fs::absolute(p.rawHomeDir, ec).lexically_normal()) {
            fs::remove(locator, ec);
            log::info("home: {} (the raw home; locator removed)", home.string());
        } else {
            fs::create_directories(p.rawHomeDir, ec);
            nlohmann::json doc{{"home", home.string()}};
            if (p.homeDir != home) doc["previous_home"] = p.homeDir.string();
            luban::platform::write_file_atomic(locator.string(), doc.dump(2) + "\n");
            log::info("home: {} (selected by {})", home.string(), locator.string());
        }
    }
    // A home has the program that runs what is installed in it: this one, where it has none.
    if (home == p.homeDir)
        if (const auto placed = ensure_home_entry(); !placed) {
            log::error("{} is made, and has no xlings program: {}", home.string(), placed.error());
            return 1;
        }
    log::result("the home is ready: {}", home.string());
    return 0;
}

// ─── The routing table's single writer ──────────────────────────────

namespace {

std::vector<std::string> reserved_shim_names_() {
    std::vector<std::string> names;
    for (auto n : SHIM_NAMES_BASE) names.emplace_back(n);
    for (auto n : SHIM_NAMES_OPTIONAL) names.emplace_back(n);
    return names;
}

} // namespace

std::vector<xvm::ProjectContribution> project_contributions() {
    std::vector<xvm::ProjectContribution> out;

    for (const auto& root : Config::known_projects()) {
        xvm::ProjectContribution contribution{ .root = root };

        auto statePath = Config::place_of(root).state_file();
        std::error_code ec;
        if (!fs::is_regular_file(statePath, ec)) {
            contribution.readable = false;
            out.push_back(std::move(contribution));
            continue;
        }

        nlohmann::json state;
        try {
            auto content = luban::platform::read_file_to_string(statePath.string());
            state = nlohmann::json::parse(content, nullptr, false);
        } catch (...) { state = nlohmann::json{}; }

        if (state.is_discarded() || !state.is_object()) {
            contribution.readable = false;
            out.push_back(std::move(contribution));
            continue;
        }

        xvm::VersionDB db;
        if (auto it = state.find("versions");
            it != state.end() && it->is_object()) {
            db = xvm::versions_from_record(*it, Config::paths().homeDir.string());
        }
        xvm::Workspace active;
        if (auto it = state.find("workspace");
            it != state.end() && it->is_object()) {
            active = xvm::subos_workspace_from_json(*it).active;
        }

        // Same rule as a subos's own names, applied to the project's own
        // state -- one predicate, two callers, so a project cannot contribute
        // a name a subos would have rejected.
        auto names = xvm::compute_desired(db, active, {});
        // What the home registers already is not written into a project's state a second time, so its own
        // records are not all of what it uses: a command the shell had first is the home's record.
        std::erase_if(active, [&](const auto& one) { return xvm::get_vdata(db, one.first, one.second) != nullptr; });
        names.merge(xvm::compute_desired(Config::global_versions(), active, {}));

        // A project never contributes the entry binary's own names. They are
        // this home's, placed by `ensure_subos_shims` and protected from
        // removal by the plan; a project that happens to have `xlings`
        // installed must not push that name into every subos's table --
        // including a project subos, whose bin nothing dispatches through.
        contribution.commands.reserve(names.size());
        for (const auto& n : names) {
            if (is_builtin_shim(program_name_of(n))) continue;
            contribution.commands.push_back(n);
        }
        log::debug("[shim-table] project {}: db={} active={} -> {} command(s)",
                   root.string(), db.size(), active.size(), names.size());

        out.push_back(std::move(contribution));
    }
    return out;
}

// The same program in the other versions of its package this home holds, `<store>/<package>/
// <version>/<within>` for every version but the program's own; none where the program is not in the
// home's store.
std::vector<fs::path> other_versions_of_(const fs::path& program) {
    std::vector<fs::path> out;
    const auto store = Config::paths().dataDir / "xpkgs";
    const auto rel = program.lexically_relative(store);
    const std::vector<fs::path> parts(rel.begin(), rel.end());
    if (parts.size() < 3 || parts.front() == "..") return out;
    fs::path within;
    for (std::size_t i = 2; i < parts.size(); ++i) within /= parts[i];
    for (const auto& version : luban::platform::dir_entries(store / parts[0])) {
        std::error_code ec;
        if (version.path().filename() == parts[1] || !version.is_directory(ec)) continue;
        if (auto there = version.path() / within; fs::is_regular_file(there, ec)) out.push_back(std::move(there));
    }
    return out;
}

// What a shim runs: the home's xlings, or -- a user's view in a system, which
// has none of its own -- the system's (part 2 J48: a user's own versions had
// no shims, so what they chose was never what ran).
fs::path shim_entry_() {
    // A home whose entry is a runner: its names are links to the runner (design 2026-12-18 X7).
    if (const auto& runner = Config::runner_entry(); !runner.empty()) return runner;
    auto entry = xlings_binary_in_home(Config::paths().homeDir);
    if (entry.empty() && !Config::paths().systemLayer.empty())
        entry = xlings_binary_in_home(Config::paths().systemLayer);
    return entry;
}

xvm::TableDiff plan_shim_table(
        const fs::path& subos_dir,
        const xvm::Workspace& active,
        const xvm::VersionDB& db,
        const std::vector<xvm::ProjectContribution>& projects) {
    // The same entry the table is applied with: a view's shims are ours too.
    auto entry = shim_entry_();

    auto desired = xvm::compute_desired(db, active, projects);
    // A home whose entry became a runner (design 2026-12-18 X7): the links its xlings program had
    // are pointed at the runner, and the program's own names are no longer kept. So are the links
    // to the runner's other versions the home holds: a home that takes a newer runner has its
    // names start it (mcpp-community/mcpp design 2026-12-21 D17), where they went on starting the
    // version they were made with.
    const bool runnerHome = !Config::runner_entry().empty();
    std::vector<fs::path> formers;
    if (runnerHome) {
        formers.push_back(Config::paths().homeDir / "bin" / ("xlings" + std::string(program_suffix())));
        for (auto& other : other_versions_of_(Config::runner_entry())) formers.push_back(std::move(other));
    }
    auto actual = xvm::scan_actual(subos_dir / "bin", entry, std::move(formers));
    return xvm::plan_table(desired, actual, runnerHome ? std::vector<std::string>{} : reserved_shim_names_());
}


xvm::TableReport apply_shim_table(const fs::path& subos_dir,
                                  const xvm::TableDiff& diff) {
    auto entry = shim_entry_();
    return xvm::apply_table(diff, subos_dir / "bin", entry);
}

namespace {

std::string host_arch_() {
    const auto host = xvm::runner::host_format();
    return host.substr(host.find('-') + 1);
}

std::string payload_entry_name_() {
    return "xlings" + std::string(luban::platform::exe_suffix());
}

bool same_path_(const fs::path& a, const fs::path& b) {
    if (a.empty() || b.empty()) return false;
    std::error_code ec;
    if (fs::equivalent(a, b, ec) && !ec) return true;
    return fs::absolute(a, ec).lexically_normal() == fs::absolute(b, ec).lexically_normal();
}

void copy_file_binary_(const fs::path& from, const fs::path& to, std::error_code& ec) {
    std::ifstream in(from, std::ios::binary);
    if (!in) { ec = std::make_error_code(std::errc::io_error); return; }
    fs::create_directories(to.parent_path(), ec);
    if (ec) return;
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) { ec = std::make_error_code(std::errc::io_error); return; }
    out << in.rdbuf();
    if (!out) ec = std::make_error_code(std::errc::io_error);
}

// Copies the files a bundle owns under config/ (themes), leaving config/shell to the profile
// writer and any other user file alone.
void copy_seed_config_(const fs::path& seed, const fs::path& home) {
    const auto src_root = seed / "config";
    std::error_code ec;
    if (!fs::is_directory(src_root, ec)) return;
    for (const auto& entry : fs::recursive_directory_iterator(src_root, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        auto rel = fs::relative(entry.path(), src_root, ec);
        if (ec || rel.empty() || *rel.begin() == "shell") continue;
        std::error_code cec;
        copy_file_binary_(entry.path(), home / "config" / rel, cec);
        if (cec)
            log::warn("[xlings:self] could not copy {}: {}", entry.path().string(), cec.message());
    }
}

void copy_seed_data_(const fs::path& seed, const fs::path& home) {
    std::error_code ec;
    const auto src = seed / "data";
    if (!fs::is_directory(src, ec)) return;
    // Existing homes keep their data/ and subos/ (design 2026-12-16 §5.3).
    if (fs::exists(home / "data", ec)) return;
    if (auto copied = mcpplibs::os::fs::copy_tree(src, home / "data", {.follow_links = true}); !copied)
        log::warn("[xlings:self] could not seed data/: {}", copied.error().message());
}

std::expected<void, std::string> write_versions_db_(const fs::path& home,
                                                    const nlohmann::json& doc,
                                                    const xvm::VersionDB& db) {
    const auto cfg = home / ".xlings.json";
    try {
        write_home_config(home, doc);
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{}: {}", cfg.string(), e.what()));
    }
    // A home that keeps its records release by release takes these in as it takes an earlier client's.
    if (std::error_code rec; fs::is_directory(state::place_of_home(home).records, rec)) return {};
    std::error_code sec, tec;
    const auto size = fs::file_size(cfg, sec);
    const auto mtime = fs::last_write_time(cfg, tec);
    const auto dbPath = versions_db_path(home);
    if (sec || tec) return {};
    try {
        nlohmann::json wrapper = nlohmann::json::object();
        wrapper["format"] = 1;
        wrapper["stamp"] = versions_db_stamp(size, mtime);
        wrapper["versions"] = xvm::versions_to_record(db, home.string());
        fs::create_directories(dbPath.parent_path(), sec);
        luban::platform::write_file_atomic(dbPath.string(), wrapper.dump(2));
    } catch (const std::exception& e) {
        // The home config stays the authoritative copy when the derived DB cannot be written.
        log::debug("[xlings:self] could not write {}: {}", dbPath.string(), e.what());
        std::error_code rec;
        fs::remove(dbPath, rec);
    }
    return {};
}

}  // namespace

bool is_bundle_source(const fs::path& root) {
    std::error_code ec;
    if (root.empty() || !fs::is_regular_file(root / "mcpp-package.json", ec)) return false;
    if (fs::is_directory(root / "libexec" / "xlings", ec)) return true;
    return fs::is_regular_file(root / "lib" / host_arch_() / "xlings.oke", ec);
}

fs::path bundle_host_entry(const fs::path& bundle) {
    return bundle / "bin" / payload_entry_name_();
}

fs::path bundle_host_door(const fs::path& bundle) {
    return xlings::entry::resolve::door_of(bundle, xvm::runner::host_format());
}

fs::path bundle_host_image(const fs::path& bundle) {
    return bundle / "lib" / host_arch_() / "xlings.oke";
}

std::string entry_reinstall_command() {
    if (luban::platform::on_windows())
        return "irm https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.ps1 | iex";
    return "curl -fsSL https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.sh | bash";
}

namespace {
// Whether an entry binary carries a protocol marker of the door (the string itself is in its data).
bool entry_carries_(const fs::path& entry, std::string_view needle) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (entry.empty() || !fs::is_regular_file(entry, ec)) return false;
    std::ifstream in(entry, std::ios::binary);
    if (!in) return false;
    bool found = false;
    std::string carry;
    std::vector<char> chunk(1u << 20);
    while (in) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) break;
        std::string buf;
        buf.reserve(carry.size() + got);
        buf += carry;
        buf.append(chunk.data(), got);
        if (std::string_view(buf).find(needle) != std::string_view::npos) { found = true; break; }
        const std::size_t keep = std::min<std::size_t>(needle.size() - 1, buf.size());
        carry.assign(buf.end() - static_cast<std::ptrdiff_t>(keep), buf.end());
    }
    return found;
}
}  // namespace

bool entry_supports_loader(const fs::path& entry) { return entry_carries_(entry, xvm::door_statement()); }

// Put together here, as `door_statement` is: this library is no door and does not carry a door's words.
bool entry_starts_programs(const fs::path& entry) { return entry_carries_(entry, std::format("XLINGS_DOOR_{}", "LOADER_V2")); }

std::string entry_okrun_of(const fs::path& entry) {
    if (entry.empty()) return {};
    // A runner's payload: `.../xpkgs/xim-x-okrun/<version>/...`.
    const std::vector<fs::path> parts(entry.begin(), entry.end());
    if (const auto at = std::ranges::find(parts, fs::path("xim-x-okrun")); std::distance(at, parts.end()) > 2) return std::next(at)->string();
    if (auto stated = xlings::entry::resolve::door_okrun_of(entry); !stated.empty()) return stated;
    return entry_supports_loader(entry) ? "0.8.0" : "";
}

std::string entry_okrun() { return entry_okrun_of(shim_entry_()); }

std::string door_build_of(const fs::path& file) { return xlings::entry::resolve::door_build_of(file); }

// A placed door may be started. A door placed without the property (a copy made before
// 2026.12.18.1 kept the archive member's 0644) is a payload file no shim can start, so a door
// found in place is given it too, not only one placed now (xlings#780).
fs::path payload_door(const fs::path& payload) {
    std::error_code ec;
    // On Windows a payload's `bin/xlings.exe` is the x86_64 door (one launcher per package); an
    // ARM64 machine's door is the payload's own `libexec/xlings/windows-aarch64/xlings-door.exe`,
    // which the home's entry and its shims are then (mcpp design 2026-12-18 §11.1).
    if (luban::platform::on_windows()) {
        const auto own = xlings::entry::resolve::door_of(payload, xvm::runner::host_format());
        if (fs::is_regular_file(own, ec)) return own;
    }
    const auto exe = std::string("xlings") + std::string(program_suffix());
    const auto placed = payload / "bin" / exe;
    if (fs::is_regular_file(placed, ec)) {
        if ((fs::status(placed, ec).permissions() & fs::perms::owner_exec) == fs::perms::none)
            (void)mcpplibs::os::fs::set_executable(placed, true);
        return placed;
    }
    const auto okb = payload / "xlings.okb";
    if (!fs::is_regular_file(okb, ec)) return {};
    const auto member = xlings::entry::resolve::door_of({}, xvm::runner::host_format());
    const auto unpack = payload / ".door-unpack";
    fs::remove_all(unpack, ec);
    if (auto done = xim::extract_archive(okb, unpack); !done) {
        log::debug("[entry] {}: {}", okb.string(), done.error());
        fs::remove_all(unpack, ec);
        return {};
    }
    fs::path found;
    if (fs::is_regular_file(unpack / member, ec)) {
        fs::create_directories(placed.parent_path(), ec);
        // Marked where it was unpacked, so that the copy takes the door's name able to start.
        (void)mcpplibs::os::fs::set_executable(unpack / member, true);
        if (mcpplibs::os::fs::copy_file(unpack / member, placed)) found = placed;
    }
    fs::remove_all(unpack, ec);
    return found;
}

bool door_moves_forward(const fs::path& entry, const fs::path& door) {
    const auto next = door_build_of(door);
    if (next.empty()) return false;
    const auto current = door_build_of(entry);
    return current.empty() || version_order::compare(next, current) == std::strong_ordering::greater;
}

std::expected<void, std::string> probe_ok_image(const fs::path& home,
                                                const fs::path& image,
                                                std::string_view expected_version,
                                                const fs::path& through) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto entry = through.empty() ? xlings_binary_in_home(home) : through;
    if (entry.empty() || !fs::is_regular_file(entry, ec))
        return {};  // no entry yet: nothing to probe through
    // An entry from before the door's loader role cannot load an okb itself; those homes run the
    // old client's alias branch. Only an entry that carries the hidden loader command is probed.
    if (!entry_supports_loader(entry)) return {};
    // Nothing of a home made to be run elsewhere is run here.
    if (Config::made_for_elsewhere() && same_path_(Config::paths().homeDir, home)) return {};
    if (!fs::is_regular_file(image, ec))
        return std::unexpected(std::format("the candidate image is missing: {}", image.string()));
    const auto tmp_root = fs::temp_directory_path(ec);
    if (ec) return std::unexpected(std::format("cannot create a temporary probe home: {}", ec.message()));
    const auto probe_home = tmp_root / std::format("xlings-entry-probe-{}-{}",
        luban::platform::get_pid(),
        static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(probe_home, ec);
    if (ec) return std::unexpected(std::format("cannot create {}: {}", probe_home.string(), ec.message()));
    const auto cleanup = [&] {
        std::error_code rec;
        fs::remove_all(probe_home, rec);
    };
    const auto command = luban::platform::shell_quote(entry.string()) + " __entry-loader " +
        luban::platform::shell_quote(probe_home.string()) + " xlings " +
        luban::platform::shell_quote(image.string()) + " --version 2>&1";
    auto [rc, out] = luban::platform::run_command_capture(command);
    cleanup();
    if (rc == 0 && (expected_version.empty() || out.find(expected_version) != std::string::npos))
        return {};
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && (out.front() == ' ' || out.front() == '\n' || out.front() == '\r')) out.erase(out.begin());
    std::string why = out;
    if (why.size() > 300) why = why.substr(0, 300) + "...";
    if (why.empty()) why = std::format("exit {}", rc);
    return std::unexpected(std::format(
        "the installed xlings entry cannot load the candidate image{}: {}\n"
        "  the active version was not changed; reinstall the entry with: {}",
        expected_version.empty() ? std::string{} : std::format(" {}", expected_version),
        why, entry_reinstall_command()));
}

std::expected<void, std::string> ready_to_activate(const fs::path& home, const xvm::VData& version,
                                                   std::string_view name) {
    if (version.format != "ok" || version.file.empty()) return {};
    auto file = version.file;
    const auto host = xvm::runner::host_format();
    const auto arch = host.substr(host.find('-') + 1);
    for (auto at = file.find("${arch}"); at != std::string::npos; at = file.find("${arch}", at + arch.size()))
        file.replace(at, 7, arch);
    const auto payload = fs::path(xvm::expand_path(version.path, home.string()));
    const auto launcher = payload_door(payload);
    const bool moves = !launcher.empty() && door_moves_forward(xlings_binary_in_home(home), launcher);
    // An image reports its release; the platform is the record's (`2027.1.2.2+openkal`).
    return probe_ok_image(home, payload / file, platforms::bare(name), moves ? launcher : fs::path{});
}

std::expected<void, std::string> bootstrap_ok_home(const fs::path& home,
                                                   const std::string& version,
                                                   const fs::path& image_source,
                                                   const fs::path& entry_source,
                                                   std::string_view payload_file,
                                                   const fs::path& seed_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto entry_name = payload_entry_name_();
    const auto set_error = [](std::string message) { return std::unexpected(std::move(message)); };
    if (home.empty()) return set_error("no home directory to bootstrap into");
    if (version.empty()) return set_error("no xlings version to bootstrap");
    if (!fs::is_regular_file(image_source, ec))
        return set_error(std::format("host image is missing: {}", image_source.string()));
    if (!fs::is_regular_file(entry_source, ec))
        return set_error(std::format("host door entry is missing: {}", entry_source.string()));
    // Before anything is placed: a home whose config stays unknown is left as it is.
    auto config = home_health::for_change(home);
    if (!config) return set_error(config.error());

    const auto payload = home / "data" / "xpkgs" / "xim-x-xlings" / version;
    const auto image = payload / "lib" / host_arch_() / "xlings.oke";
    const auto payload_entry = payload / "bin" / entry_name;
    const auto home_entry = home / "bin" / entry_name;

    // 1. Seed the home's initial files before the layout reads its configuration.
    const bool had_data = fs::exists(home / "data", ec);
    if (!seed_dir.empty()) {
        copy_seed_data_(seed_dir, home);
        copy_seed_config_(seed_dir, home);
    }
    // The layout asks the index once for the runtime (ensure_subos_manifest_); on a fresh home with
    // a bundled snapshot an empty sub-index list keeps that first look local. A bundle's seed
    // carries that marker for the same reason when its own root runs as the process home; the
    // target home's copy is removed after the bootstrap, as the carried first run does, so the
    // first package install fetches them.
    const auto seed_marker = seed_dir.empty()
        ? fs::path{} : seed_dir / "data" / "xim-index-repos" / "xim-indexrepos.json";
    const bool seed_has_marker = !seed_marker.empty() && fs::exists(seed_marker, ec);
    const auto sub_indexes_marker = home / "data" / "xim-index-repos" / "xim-indexrepos.json";
    bool seeded_sub_indexes = false;
    if (!fs::exists(sub_indexes_marker, ec)) {
        fs::create_directories(sub_indexes_marker.parent_path(), ec);
        luban::platform::write_file_atomic(sub_indexes_marker.string(), "{}\n");
        seeded_sub_indexes = true;
    } else if (!had_data && seed_has_marker) {
        seeded_sub_indexes = true;
    }
    struct MarkerCleanup {
        fs::path path;
        bool active;
        ~MarkerCleanup() {
            if (!active) return;
            std::error_code rec;
            fs::remove(path, rec);
        }
    } marker_guard{sub_indexes_marker, seeded_sub_indexes};
    fs::create_directories(payload / "lib" / host_arch_(), ec);
    fs::create_directories(payload / "bin", ec);
    if (ec) return set_error(std::format("cannot create {}: {}", payload.string(), ec.message()));
    if (!same_path_(image_source, image)) {
        copy_file_binary_(image_source, image, ec);
        if (ec) return set_error(std::format("cannot write {}: {}", image.string(), ec.message()));
    }
    if (!same_path_(entry_source, payload_entry) &&
        !luban::platform::atomic_replace_executable(entry_source, payload_entry))
        return set_error(std::format("cannot place the payload entry {}", payload_entry.string()));

    // 2. Home config: merge the seed's defaults into an existing document (keeping user fields),
    //    update the release version, and read the versions database it carries.
    const auto cfg_path = home / ".xlings.json";
    nlohmann::json doc = std::move(*config);
    if (!seed_dir.empty()) {
        const auto seed_cfg = seed_dir / ".xlings.json";
        if (fs::exists(seed_cfg, ec)) {
            auto parsed = nlohmann::json::parse(luban::platform::read_file_to_string(seed_cfg.string()),
                                                nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object())
                return set_error(std::format("{}: unreadable bundle home seed", seed_cfg.string()));
            for (auto it = parsed.begin(); it != parsed.end(); ++it)
                if (!doc.contains(it.key())) doc[it.key()] = it.value();
        }
    }
    doc["version"] = "v" + version;
    try {
        fs::create_directories(home, ec);
        luban::platform::write_file_atomic(cfg_path.string(), doc.dump(2));
    } catch (const std::exception& e) {
        return set_error(std::format("{}: {}", cfg_path.string(), e.what()));
    }

    // 3. Home entry: the contentless host door atomically replaces a previous native entry; the
    //    system package's link is kept when this is a system-managed deployment.
    const bool system_entry = luban::platform::on_posix() &&
        home::describe_entry(luban::platform::get_executable_path(), home).system;
    if (system_entry) {
        ensure_system_entry_link(home);
    } else {
        fs::create_directories(home / "bin", ec);
        if (!luban::platform::atomic_replace_executable(entry_source, home_entry))
            return set_error(std::format("cannot place the home entry {}", home_entry.string()));
    }

    // 4. Layout first: its defaults and subos manifest exist before the registration is written.
    //    When the process home is a release package root rather than the install target (the
    //    install script runs `bin/xlings self install` from the unpacked bundle), the routing
    //    table belongs to the target and is written below; do not sync the source home's.
    if (!ensure_home_layout_(home, same_path_(Config::paths().homeDir, home)))
        return set_error(std::format("cannot lay out the home {}", home.string()));

    // 5. Register xim:xlings <version> as an ok-form program and make it active in the home's
    //    active subos, migrating any previous native registration of this home in place.
    auto refreshed = home::read_json_for_update(cfg_path);
    if (!refreshed) return set_error(refreshed.error());
    auto& latest = *refreshed;
    latest["version"] = "v" + version;
    xvm::VersionDB db;
    if (latest.contains("versions"))
        db = xvm::versions_from_record(latest["versions"], home.string());

    const std::string active_name = [&] {
        if (latest.contains("activeSubos") && latest["activeSubos"].is_string()) {
            const auto n = latest["activeSubos"].get<std::string>();
            if (!n.empty()) return n;
        }
        return std::string("default");
    }();
    const auto subos_dir = luban::subos::HomeView{home}.instance(active_name);
    auto held = subos_selection(home, subos_dir);
    if (!held) return set_error(std::format("unreadable subos state; fix or remove it before installing: {}", held.error()));
    auto sws = std::move(*held).value_or(xvm::SubosWorkspace{});

    const std::string version_key = "xim:" + version;
    if (auto it = db.find("xlings"); it != db.end()) {
        for (auto vi = it->second.versions.begin(); vi != it->second.versions.end();) {
            if (xvm::strip_namespace(vi->first) != version) { ++vi; continue; }
            const bool same_key = vi->first == version_key;
            const bool owned = vi->second.bindingGroup &&
                vi->second.bindingGroup->provider == "xim:xlings" &&
                vi->second.bindingGroup->providerVersion == version;
            if (same_key && owned) { ++vi; continue; }
            const auto old_key = vi->first;
            vi = it->second.versions.erase(vi);
            if (auto act = sws.active.find("xlings");
                act != sws.active.end() && act->second == old_key)
                act->second = version_key;
            if (auto inst = sws.installed.find("xlings"); inst != sws.installed.end())
                std::erase(inst->second, old_key);
        }
    }

    xvm::RegistrationBatch batch;
    batch.provider = "xim:xlings";
    batch.providerVersion = version;
    batch.primaryTarget = "xlings";
    batch.useAfterInstall = true;
    xvm::RegistrationNode node;
    node.target = "xlings";
    node.version = version_key;
    node.path = payload.string();
    node.kind = "program";
    node.sourceName = "xlings";
    node.destinationName = "xlings";
    node.file = std::string(payload_file);
    node.format = "ok";
    node.runnable = true;
    batch.nodes.push_back(std::move(node));
    auto registered = xvm::apply_registration_batch(db, sws.active, sws.installed, batch);
    if (!registered)
        return set_error(std::format("cannot register xim:xlings@{}: {}", version, registered.error().message));

    latest["versions"] = xvm::versions_to_record(db, home.string());
    latest["dbIndex"] = xvm::program_index_to_json(db);
    if (auto written = write_versions_db_(home, latest, db); !written)
        return set_error(written.error());
    try {
        fs::create_directories(subos_dir, ec);
        write_subos_selection(home, subos_dir, sws);
        settle_state(home);   // no command ends here that would do it
    } catch (const std::exception& e) {
        return set_error(std::format("{}: {}", subos_dir.string(), e.what()));
    }

    // 6. Routing records and shim tables for the home that was bootstrapped.
    if (same_path_(Config::paths().homeDir, home)) {
        Config::reload_state();
        const auto sync = sync_shim_tables();
        if (!sync.root_error.empty()) return set_error(sync.root_error);
    } else {
        const auto entry = xlings_binary_in_home(home);
        if (!entry.empty()) {
            if (auto failures = ensure_subos_shims(subos_dir / "bin", entry, home); failures != 0)
                log::warn("[xlings:self] {} shim(s) could not be written into {}",
                          failures, (subos_dir / "bin").string());
            std::vector<xvm::ProjectContribution> none;
            const auto desired = xvm::compute_desired(db, sws.active, none);
            auto actual = xvm::scan_actual(subos_dir / "bin", entry);
            const std::vector<std::string> reserved(SHIM_NAMES_BASE.begin(), SHIM_NAMES_BASE.end());
            auto diff = xvm::plan_table(desired, actual, reserved);
            if (!diff.empty()) (void)xvm::apply_table(diff, subos_dir / "bin", entry);
            xvm::ShimRecordContext rctx;
            rctx.home_dir = home;
            rctx.entry_starts_programs = entry_starts_programs(entry);
            rctx.entry_okrun = entry_okrun_of(entry);
            xvm::write_shim_records(subos_dir, sws.active, db, none, rctx);
        }
    }
    return {};
}

void bootstrap_carried_home(const fs::path& staging, const std::string& version) {
    const fs::path home = Config::paths().homeDir;
    std::error_code ec;
    // A fresh home has the bundled index snapshot but no sub-index list yet; the marker keeps
    // the layout's runtime lookup reading that snapshot instead of fetching sub-indexes.
    const auto subIndexesFile = home / "data" / "xim-index-repos" / "xim-indexrepos.json";
    const bool seededSubIndexes = !fs::exists(subIndexesFile, ec);
    if (seededSubIndexes) {
        fs::create_directories(subIndexesFile.parent_path(), ec);
        luban::platform::write_file_atomic(subIndexesFile.string(), "{}\n");
    }
    const auto arch = host_arch_();
    auto bootstrapped = bootstrap_ok_home(home, version,
                                          staging / "xlings.oke",
                                          staging / "entry",
                                          std::format("lib/${{arch}}/xlings.oke"),
                                          {});
    if (!bootstrapped) {
        log::warn("[xlings:entry] cannot bootstrap {}: {}", home.string(), bootstrapped.error());
    }
    // A home that received no sub-index snapshot fetches them on its first install, not here.
    if (seededSubIndexes) fs::remove(subIndexesFile, ec);
    fs::remove_all(staging, ec);
    (void)arch;
}

void refresh_shim_record_if_stale(const std::string& program_name, const fs::path& invoked) {
    if (program_name.empty() || Config::has_project_config()) return;
    const auto home = Config::paths().homeDir;
    fs::path subos;
    const auto bin = invoked.parent_path();
    if (bin.filename() == "bin") {
        const auto candidate = bin.parent_path();
        if (candidate.parent_path() == luban::subos::HomeView{home}.subos_root()) subos = candidate;
    }
    if (subos.empty()) subos = Config::xvm_artifact_subos_dir();
    if (subos.empty()) return;
    const auto file = xlings::entry::record::record_file(subos, program_name);
    bool needs = true;
    if (auto loaded = xlings::entry::record::read(file); loaded) {
        needs = !xlings::entry::record::fresh(*loaded);
    } else {
        // A missing record is expected for a shim placed outside the workspace (an ambient
        // command); rebuilding the table for it would remove the shim it just dispatched.
        const bool scope = subos == Config::xvm_artifact_subos_dir();
        const auto& active = scope ? Config::workspace() : Config::global_workspace();
        const auto desired = xvm::compute_desired(
            Config::versions(), active, project_contributions());
        needs = desired.contains(xvm::shim_filename(program_name));
    }
    if (needs) (void)sync_shim_tables();
}

std::vector<std::pair<std::string, std::string>> rebuild_routes_all() {
    std::vector<std::pair<std::string, std::string>> failed;
    const auto home = Config::paths().homeDir;
    const auto prevEnv = utils::get_env_or_default("XLINGS_ACTIVE_SUBOS");
    for (const auto& name : Config::list_subos_names()) {
        if (auto kind = subos_root::read_kind(home, name); kind && *kind == luban::subos::roles::Kind::Rootfs) continue;
        if (auto presenter = view::present::presenter_of(home, name); !presenter || *presenter != view::present::kOverlay)
            continue;
        xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", name);
        const auto prevOverride = Config::set_active_subos_override(name);
        try {
            Config::reload_state();
            if (const auto synced = sync_shim_tables(); !synced.root_error.empty())
                failed.emplace_back(name, synced.root_error);
        } catch (const std::exception& e) {
            failed.emplace_back(name, e.what());
        }
        (void)Config::set_active_subos_override(prevOverride);
    }
    xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", prevEnv);
    Config::reload_state();
    return failed;
}

namespace {

// The scopes whose changes under way end together, and the home of which another xlings, whose hook started this one,
// has such changes under way.
std::multiset<fs::path>& deferred_() {
    static std::multiset<fs::path> scopes;
    return scopes;
}
constexpr std::string_view routes_together_env_() { return state::kWithinAnother; }
bool within_another_() {
    static const auto home = utils::get_env_or_default(std::string(routes_together_env_()));
    return !home.empty() && home == Config::paths().homeDir.string();
}

// What the entry in place can do, read from the program itself: once for the installs made together, and again after it
// was replaced.
struct EntryFacts {
    std::optional<fs::file_time_type> time;
    bool starts_programs { false };
    std::string okrun;
};
const EntryFacts& entry_facts_() {
    static std::optional<EntryFacts> kept;
    const auto entry = xlings_binary_in_home(Config::paths().homeDir);
    std::error_code ec;
    const auto time = fs::last_write_time(entry, ec);
    const auto now = ec ? std::nullopt : std::optional(time);
    if (!kept || !now || kept->time != now) kept = EntryFacts{ now, entry_starts_programs(entry), entry_okrun() };
    return *kept;
}

xvm::ShimRecordContext record_context_(const fs::path& subosDir) {
    xvm::ShimRecordContext context;
    context.home_dir = Config::paths().homeDir;
    context.entry_starts_programs = entry_facts_().starts_programs;
    context.entry_okrun = entry_facts_().okrun;
    context.runner_entry = Config::runner_entry();
    context.runners = Config::runners();
    context.bindings = Config::bindings();
    const auto table = subosDir == Config::xvm_artifact_subos_dir() && Config::has_project_config()
        ? xlings::view::envs::table() : xlings::view::envs::table_of_env(subosDir);
    for (const auto& e : table)
        if (!e.unresolved) context.envs.push_back({e.name, e.value, e.op, e.source});
    return context;
}

}  // namespace

void defer_routes(const fs::path& scope, bool on) {
    (void)within_another_();   // asked before this process says it of its own
    auto& scopes = deferred_();
    if (on) scopes.insert(scope);
    else if (const auto it = scopes.find(scope); it != scopes.end()) scopes.erase(it);
    if (!within_another_())
        utils::set_env(std::string(routes_together_env_()), scopes.empty() ? std::string{} : Config::paths().homeDir.string());
}
bool routes_deferred() { return within_another_() || deferred_().contains(Config::xvm_artifact_subos_dir()); }

ShimSyncSummary sync_routes_of(const std::set<std::string>& targets) {
    const auto subosDir = Config::xvm_artifact_subos_dir();
    const auto entry = shim_entry_();
    std::error_code ec;
    if (!deferred_().contains(subosDir) || subosDir.empty() || entry.empty() || !fs::exists(entry, ec)) return sync_shim_tables();
    luban::journal::Timed timed("routes");
    ShimSyncSummary summary;
    const auto active = xvm::part_of(Config::workspace(), targets);
    const auto db = xvm::part_of(Config::versions_view(), targets);
    const auto desired = xvm::compute_desired(db, active, {});
    if (desired.empty()) return summary;
    xvm::ShimClassifier classifier(entry);
    xvm::ActualScan there;
    for (const auto& name : desired) {
        const auto file = subosDir / "bin" / name;
        if (!fs::exists(fs::symlink_status(file, ec))) continue;
        const auto id = classifier.classify(file);
        if (id.state == xvm::ShimState::Current) there.ours.insert(name);
        else if (id.state == xvm::ShimState::Stale) there.stale.emplace(name, id.hands_off());
        else (id.state == xvm::ShimState::Foreign ? there.foreign : there.unknown).push_back(name);
    }
    if (const auto diff = xvm::plan_table(desired, there, reserved_shim_names_()); !diff.empty()) {
        const auto report = apply_shim_table(subosDir, diff);
        summary.added = report.added.size();
        summary.repointed = report.repointed.size();
        for (const auto& [name, why] : report.failed)
            log::warn("could not update shim '{}' in {}: {}", name, Config::display_path(subosDir / "bin"), why);
    }
    xvm::write_shim_records(subosDir, active, db, {}, record_context_(subosDir), /*part=*/true);
    return summary;
}

ShimSyncSummary sync_shim_tables() {
    luban::journal::Timed timed("routes and root");
    ShimSyncSummary summary;
    // The routes and a root's generation are of the state as it is written, the form earlier clients read included.
    Config::settle();
    // The first write command of a home whose xlings is a system package's:
    // the package manager installed a binary, not a home, and no `self init`
    // ever ran for it. Lay the home out now (that rebuilds this table too),
    // and read the state it wrote -- the workspace this command loaded at
    // startup did not exist yet, so it is "not observed", and the table
    // would refuse to rebuild from it.
    if (const auto home = Config::paths().homeDir;
        xlings_binary_in_home(home).empty() && ensure_system_entry_link(home)) {
        ensure_home_layout(home);
        Config::reload_state();
    }
    // The same for the default SubOS of a home this command made: there was nothing to read at the start, which is
    // no workspace that could not be read.
    if (!Config::global_workspace_observed() && !state::unreadable_file(Config::global_subos_dir())) Config::reload_state();
    // An instance of the home gets each change as a numbered generation of its content table. A
    // root's is presented in process by the subsystem's presenter (opensubos §6.2; design
    // 2026-12-14 D94); an instance whose owner names a presenter (interface B, the extension point)
    // by the command an installed package declares for that name. A presenter that fails leaves the
    // previous generation in effect, and the change fails. A project's scope is always overlay (its
    // directory is not an instance of the home), and so is a view's.
    if (const auto dir = Config::xvm_artifact_subos_dir();
        !routes_deferred()   // presented once, when the changes under way are done
        && (dir != Config::global_subos_dir() || Config::global_workspace_observed())
        && dir.parent_path() == luban::subos::HomeView{Config::paths().homeDir}.subos_root()) {
        const auto home = Config::paths().homeDir;
        const auto name = dir.filename().string();
        auto presenter = view::present::presenter_of(home, name);
        if (!presenter) {
            summary.root_error = std::format("subos '{}' was not presented: {}", name, presenter.error());
            log::error("{}", summary.root_error);
            return summary;
        }
        auto kind = subos_root::read_kind(home, name);
        if (!kind) {
            summary.root_error = std::format("subos '{}' was not presented: {}", name, kind.error());
            log::error("{}", summary.root_error);
            return summary;
        }
        const bool inProcess = *presenter == view::present::kOverlay && *kind == luban::subos::roles::Kind::Rootfs;
        if (inProcess || *presenter != view::present::kOverlay) {
            luban::journal::Timed presentTimed("present " + name, std::format("presenting '{}'", name));
            std::optional<view::present::Command> command;
            bool due = !(inProcess && view::present::asked().as_it_is);
            if (!inProcess) {
                auto named = view::present::command_of(home, *presenter, dir);
                if (!named && view::present::current(dir) == 0) {
                    // Never presented, and its presenter not installed yet: an instance that brings its
                    // presenter among its packages is presented once that package is in (the making's
                    // last step presents it, and says so when it still cannot).
                    log::debug("subos '{}': not presented yet ({})", name, named.error());
                    due = false;
                } else if (!named) {
                    summary.root_error = std::format("subos '{}' was not presented by '{}': {}", name, *presenter,
                                                     named.error());
                    log::error("{}", summary.root_error);
                    return summary;
                } else {
                    command = std::move(*named);
                }
            }
            std::optional<nlohmann::json> table;
            if (due) {
                auto made = view::content::table(home, name, dir, inProcess ? std::string("rootfs") : *presenter);
                if (!made) {
                    summary.root_error = std::format("subos '{}' was not presented: {}", name, made.error());
                    log::error("{}", summary.root_error);
                    return summary;
                }
                table = std::move(*made);
                // What goes into the store and is selected by nobody changes nothing a program here sees, but where
                // xlings enters the root and shows it the payloads one by one: no generation is made of it (design
                // 2026-12-30 D323).
                due = !(xim::selection_kept()
                        && view::present::shows_the_same(dir, *table, !subos::environment::left_to_owner(home, name).value_or(false)));
            }
            if (due) {
                auto generation = inProcess ? view::present::present_root(dir, *table).transform([](const auto& shown) { return shown.number; })
                                            : view::present::present(dir, *table, *command);
                if (!generation) {
                    summary.root_error = generation.error();
                    log::error("{}", summary.root_error);
                    return summary;
                }
                log::debug("subos '{}': generation {} presented by {}", name, *generation,
                           command ? command->package : std::string("the subsystem"));
                // A run of it that goes on finds the new programs, and not by the list they were given.
                if (const auto& made = view::present::shown(); inProcess && made && made->changed && made->base > 0 && !view::present::asked().prepare_alone)
                    if (const auto late = view::late::programs(home, luban::subos::rootfs::view_dir(dir, made->base) / "usr", made->usr); !late.empty())
                        log::info("{}", view::late::said(late, name));
                // Which generations go is said by whoever enters the system; elsewhere the newest are kept, and what
                // only the others held is released now (design part 3 §7.1).
                if (inProcess && !subos::environment::left_to_owner(home, name).value_or(false)) (void)luban::subos::service::collect(dir);
                (void)xim::retention::release();
            } else if (inProcess) {
                if (auto ended = luban::subos::service::end_change(dir); !ended) log::warn("{}", ended.error());
                state::changing(dir, false);
            }
        }
    }
    auto entry = shim_entry_();
    std::error_code ec;
    // A user's view made before it had `subos/current` (part 2 J48): what
    // their PATH names, made by the first change since.
    if (const auto& p = Config::paths(); !p.systemLayer.empty())
        if (const auto current = luban::subos::HomeView{p.homeDir}.instance("current");
            !fs::exists(fs::symlink_status(current, ec)) && fs::is_directory(luban::subos::HomeView{p.homeDir}.instance("default"), ec))
            luban::platform::create_directory_link(current, luban::subos::HomeView{p.homeDir}.instance("default"));
    if (entry.empty() || !fs::exists(entry, ec)) {
        // Pre-`self init` bootstrap: there is nothing to link to yet, and
        // ensure_home_layout will build the table when it lands.
        log::debug("[shim-table] no entry binary yet; skipping sync");
        if (!routes_deferred()) nothing_pending(Config::paths().homeDir);
        return summary;
    }

    (void)sweep_displaced_shims(Config::paths().homeDir);

    // Register the project BEFORE gathering contributions, so the very first
    // install into a project already reaches the global table. Done here
    // rather than at the install call sites because this is the one function
    // every workspace change goes through -- a registration hung off one of
    // the three call sites would be missed by the other two, which is how the
    // thing it replaces went wrong in the first place.
    if (Config::has_project_config() && !Config::project_dir().empty()) {
        Config::register_known_project(Config::project_dir());
    }

    auto projects = project_contributions();
    luban::journal::Timed routesTimed(std::format("routes ({} projects)", projects.size()),
                               std::format("rebuilding command routes for {} project(s)", projects.size()));

    const auto sync_one = [&](const fs::path& subosDir,
                              const xvm::Workspace& active,
                              const xvm::VersionDB& db,
                              std::string_view label,
                              bool observed) {
        if (subosDir.empty()) return;
        // An unobserved workspace is not an empty one.
        //
        // This table is DERIVED: it is rebuilt from the workspace rather than
        // audited against it, which is right -- and which means an input of
        // "nothing" derives "remove everything". A workspace we could not read
        // is exactly that input, and acting on it deleted 172 routing entries
        // on a real home (#582), then reported them missing (#604).
        //
        // Binary, not a threshold. "Did we observe it" is a fact the loader
        // already knows; "did we remove suspiciously many" would be a new
        // heuristic, and a second answerer to the same question.
        //
        // `compute_desired` already applies this rule to its OTHER input
        // (ProjectContribution::readable, xvm/shim_table.cpp:76). This brings
        // the subos input in line.
        if (!observed) {
            log::warn("shim table for {} not rebuilt: its workspace could not "
                      "be read ({})", label,
                      Config::display_path(state::unreadable_file(subosDir).value_or(subosDir / ".xlings.json")));
            ++summary.refused;
            return;
        }
        auto diff = plan_shim_table(subosDir, active, db, projects);
        if (!diff.empty()) {
            auto report = apply_shim_table(subosDir, diff);
            summary.added     += report.added.size();
            summary.removed   += report.removed.size();
            summary.repointed += report.repointed.size();
            log::debug("[shim-table] {}: +{} -{} (failed {})", label,
                       report.added.size(), report.removed.size(),
                       report.failed.size());
            for (const auto& [name, why] : report.failed) {
                log::warn("could not update shim '{}' in {}: {}", name,
                          Config::display_path(subosDir / "bin"), why);
            }
        }
        // The shim records (N1): derived beside the shim directory, for the native entry.
        xvm::write_shim_records(subosDir, active, db, projects, record_context_(subosDir));
    };

    // The scope that was just written.
    //
    // Observed, with one exception that has to be stated rather than assumed:
    // when the effective scope IS the global subos (no project, or `-g`),
    // `Config::workspace()` returns the very map `load_global_workspace_`
    // filled, so its observation status is that map's. Passing a flat `true`
    // here would have left the whole non-project path -- the common one --
    // rebuilding from an unreadable workspace, which is the defect this guard
    // exists for wearing the other scope's clothes.
    //
    // In project scope the value is the project's own workspace, which this
    // command mutated in memory and `save_workspace` has just written; there
    // is no read to have failed.
    const bool scopeObserved =
        (Config::xvm_artifact_subos_dir() == Config::global_subos_dir())
            ? Config::global_workspace_observed()
            : true;
    sync_one(Config::xvm_artifact_subos_dir(), Config::workspace(), Config::versions(), "scope",
             scopeObserved);


    // In project scope, the global active subos too: the project's bin is
    // never on PATH, so its command names must also exist in the directory
    // that is. `project_contributions()` is what carries them there.
    //
    // And this is the one that must not be trusted blindly -- it is a
    // DIFFERENT scope than the one this command wrote, read separately. Its
    // versions are the home's: a project's registration of the same version
    // is of the project's copy, and the shell's command does not start that.
    if (Config::has_project_config()) {
        auto globalDir = Config::global_subos_dir();
        if (globalDir != Config::xvm_artifact_subos_dir()) {
            sync_one(globalDir, Config::global_workspace(), Config::global_versions(), "global",
                     Config::global_workspace_observed());
        }
    }
    if (!routes_deferred()) nothing_pending(Config::paths().homeDir);
    return summary;
}


// ─── Shims that run an older build than the entry (#615) ────────────

namespace {

// Every directory whose files are this home's shims, each once.
//
// Real subos directories, deduplicated by canonical path so `subos/current`
// (a link to one of them) is not visited twice, plus each known project's
// subos: those are links to THIS entry too, and nothing on PATH would ever
// report them.
std::vector<fs::path> shim_bin_dirs_(const fs::path& home) {
    std::vector<fs::path> out;
    std::set<fs::path> seen;
    const auto add_subos_root = [&](const fs::path& root) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return;
        for (fs::directory_iterator it(root, ec); !ec && it != std::default_sentinel;
             it.increment(ec)) {
            std::error_code dec;
            if (!it->is_directory(dec)) continue;
            auto bin = it->path() / "bin";
            if (!fs::is_directory(bin, dec)) continue;
            auto canon = fs::weakly_canonical(bin, dec);
            if (dec) canon = bin;
            if (seen.insert(canon).second) out.push_back(bin);
        }
    };
    add_subos_root(luban::subos::HomeView{home}.subos_root());

    std::error_code ec;
    const bool thisHome = fs::weakly_canonical(home, ec)
                          == fs::weakly_canonical(Config::paths().homeDir, ec);
    if (thisHome) {
        for (const auto& project : Config::known_projects()) {
            add_subos_root(Config::place_of(project).environments());
        }
    }
    return out;
}

bool is_displacement_debris_(const std::string& name) {
    return name.find(".xlings.old") != std::string::npos;
}

// Listed up front, never iterated while the directory changes underneath: a
// relink renames and creates entries in the directory being walked. An
// unreadable directory lists as empty here -- it has nothing this pass can
// act on, and `find_stale_shims` is what reports.
std::vector<fs::path> list_files_(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec); !ec && it != std::default_sentinel;
         it.increment(ec)) {
        std::error_code fec;
        if (it->is_regular_file(fec) || it->is_symlink(fec)) {
            out.push_back(it->path());
        }
    }
    return out;
}

// In a home's `bin/`: something put aside in one of its other bin directories may still be there. A change lists
// `bin/` once, and only this file or a name put aside there makes it read the others (#802).
constexpr std::string_view kPutAsideNote = ".xlings-put-aside";

struct Swept {
    std::size_t removed {};
    bool left { false };   // one of ours is still held by a running program
};

// Leftovers of a displaced running image. `MOVEFILE_DELAY_UNTIL_REBOOT`
// needs administrator rights, so for an ordinary user nothing ever
// deletes them; they are deleted here once nothing maps them. Only files
// that are provably xlings builds -- a name is not proof.
void sweep_displaced_in_(const fs::path& dir, xvm::ShimClassifier& classifier, Swept& swept) {
    for (const auto& path : list_files_(dir)) {
        if (!is_displacement_debris_(path.filename().string())) continue;
        const auto id = classifier.classify(path);
        if (id.state != xvm::ShimState::Stale && id.state != xvm::ShimState::Current) continue;
        std::error_code ec;
        if (fs::remove(path, ec) && !ec) ++swept.removed;
        else swept.left = true;
    }
}

void note_put_aside_(const fs::path& home, bool left) {
    const auto note = home / "bin" / kPutAsideNote;
    std::error_code ec;
    if (!left) fs::remove(note, ec);
    else if (!fs::exists(note, ec)) std::ofstream{note};
}

// Every bin directory of the home: its own, each SubOS's and each known project's.
std::size_t sweep_every_bin_(const fs::path& home, xvm::ShimClassifier& classifier) {
    Swept swept;
    sweep_displaced_in_(home / "bin", classifier, swept);
    for (const auto& bin : shim_bin_dirs_(home)) sweep_displaced_in_(bin, classifier, swept);
    note_put_aside_(home, swept.left);
    return swept.removed;
}

} // namespace

std::vector<StaleShims> find_stale_shims(const fs::path& home) {
    std::vector<StaleShims> out;
    const auto entry = xlings_binary_in_home(home);
    std::error_code ec;
    if (entry.empty() || !fs::exists(entry, ec)) return out;

    xvm::ShimClassifier classifier(entry);
    for (const auto& bin : shim_bin_dirs_(home)) {
        StaleShims group{ .binDir = bin };
        for (const auto& path : list_files_(bin)) {
            auto name = path.filename().string();
            if (is_displacement_debris_(name)) continue;
            const auto id = classifier.classify(path);
            if (id.state == xvm::ShimState::Stale) {
                (id.hands_off() ? group.handoff : group.legacy)
                    .push_back(std::move(name));
            } else if (id.state == xvm::ShimState::Unknown) {
                group.unknown.push_back(std::move(name));
            }
        }
        if (!group.empty() || !group.unknown.empty()) {
            std::ranges::sort(group.legacy);
            std::ranges::sort(group.handoff);
            std::ranges::sort(group.unknown);
            out.push_back(std::move(group));
        }
    }
    return out;
}

bool free_shim_path(const fs::path& target) {
    if (!luban::platform::displace_locked_file(target)) return false;
    if (luban::platform::on_windows()) {
        auto aside = target;
        aside += ".xlings.old";
        std::error_code ec;
        if (fs::exists(aside, ec)) note_put_aside_(Config::paths().homeDir, true);
    }
    return true;
}

namespace {
bool gThisProgramIsXlings = false;
}

void this_program_is_xlings() { gThisProgramIsXlings = true; }

namespace {
// A single file is entry and image in one, and what a home holds is the two apart: they come out of the file as its
// first run in an empty home writes them (apps/door).
std::expected<void, std::string> place_carried_(const fs::path& home, const fs::path& file) {
    const auto staging = home / ".xlings-bootstrap";
    std::error_code ec;
    fs::remove_all(staging, ec);
    const int rc = luban::platform::run_argv({file.string(), "__carried-files", staging.string()});
    auto placed = rc == 0
        ? bootstrap_ok_home(home, std::string(Info::VERSION), staging / "xlings.oke", staging / "entry",
                            "lib/${arch}/xlings.oke", {})
        : std::unexpected(std::format("{} did not write the files it carries into {}", Config::display_path(file),
                                      Config::display_path(staging)));
    fs::remove_all(staging, ec);
    return placed;
}
}  // namespace

std::expected<bool, std::string> ensure_home_entry() {
    const auto home = Config::paths().homeDir;
    // A runner home's names are its runner's, and a view's are made with the system's entry. A home of another
    // system takes its entry from its own `xlings` package: this program does not run there.
    if (home.empty() || !Config::runner_entry().empty() || Config::foreign_system()) return false;
    if (const auto entry = shim_entry_(); !entry.empty() || !gThisProgramIsXlings) return false;
    const auto place = home / "bin" / ("xlings" + std::string(luban::platform::exe_suffix()));
    if (!ensure_system_entry_link(home)) {
        const auto image = mcpplibs::os::env::image();
        if (image && std::ranges::contains(formats_started_here(), "ok")) {
            // The system starts images itself: this one is the entry, and the commands are links to it.
            if (!luban::platform::atomic_replace_executable(*image, place))
                return std::unexpected(std::format("cannot write {}", Config::display_path(place)));
        } else if constexpr (mcpplibs::os::is_image) {
            const auto door = luban::subos::door::program();
            std::error_code ec;
            if (!image || door.empty() || !fs::is_regular_file(door, ec))
                return std::unexpected(std::string("this image runs without xlings' native entry beside it"));
            if (auto placed = same_path_(*image, door)
                    ? place_carried_(home, door)
                    : bootstrap_ok_home(home, std::string(Info::VERSION), *image, door, "lib/${arch}/xlings.oke", {});
                !placed)
                return std::unexpected(placed.error());
        } else if (!luban::platform::atomic_replace_executable(luban::platform::get_executable_path(), place)) {
            return std::unexpected(std::format("cannot write {}", Config::display_path(place)));
        }
    }
    if (!ensure_home_layout(home))
        return std::unexpected(std::format("the directories of {} could not be made", Config::display_path(home)));
    Config::reload_state();
    return true;
}

std::size_t sweep_displaced_shims(const fs::path& home) {
    const auto entry = xlings_binary_in_home(home);
    if (entry.empty()) return 0;
    const auto own = list_files_(home / "bin");
    if (std::ranges::none_of(own, [](const fs::path& path) {
            const auto name = path.filename().string();
            return name == kPutAsideNote || is_displacement_debris_(name);
        }))
        return 0;
    xvm::ShimClassifier classifier(entry);
    return sweep_every_bin_(home, classifier);
}

RepointSummary repoint_stale_shims(const fs::path& home) {
    RepointSummary summary;
    const auto entry = xlings_binary_in_home(home);
    std::error_code ec;
    if (entry.empty() || !fs::exists(entry, ec)) return summary;

    auto lock = xvm::acquire_state_lock(home);
    if (!lock) {
        log::warn("shims not re-pointed: {}", lock.error());
        summary.refused = true;
        return summary;
    }

    xvm::ShimClassifier classifier(entry);
    for (const auto& bin : shim_bin_dirs_(home)) {
        for (const auto& path : list_files_(bin)) {
            if (is_displacement_debris_(path.filename().string())) continue;
            if (classifier.classify(path).state != xvm::ShimState::Stale) {
                continue;
            }
            if (create_shim(entry, path) == LinkResult::Failed) {
                summary.failed.emplace_back(path, "could not relink");
                continue;
            }
            ++summary.repointed;
        }
    }
    // After the relinking, which puts aside what runs: what is still held is said for a later change.
    summary.swept = sweep_every_bin_(home, classifier);
    return summary;
}


std::expected<bool, std::string> advance_entry(const fs::path& home, const fs::path& payload,
                                               std::string_view version) {
    const auto entry = xlings_binary_in_home(home);
    std::error_code ec;
    if (entry.empty() || !fs::exists(entry, ec) || !entry_supports_loader(entry)) return false;
    const auto door = payload_door(payload);
    if (door.empty() || !door_moves_forward(entry, door)) return false;
    if (!replace_entry_binary(door, entry, std::format("xlings@{}", version), version, {"xim:xlings", {}}))
        return std::unexpected(std::format("the entry {} stays at {}", Config::display_path(entry),
                                           door_build_of(entry).empty() ? std::string("its release") : door_build_of(entry)));
    return true;
}

std::expected<bool, std::string> advance_entry_to_selection(const fs::path& home) {
    const auto selected = xlings::entry::resolve::home_selection(home);
    if (selected.empty()) return false;
    const auto target = xlings::entry::resolve::from_registration(home, selected, host_arch_(), "home");
    if (target.kind != xlings::entry::resolve::Target::Kind::Image) return false;
    // The payload root: `<payload>/xlings.okb`, or `<payload>/lib/<arch>/xlings.oke`.
    auto payload = target.file.parent_path();
    if (target.file.filename() == "xlings.oke") payload = payload.parent_path().parent_path();
    const auto version = selected.substr(selected.find(':') == std::string::npos ? 0 : selected.find(':') + 1);
    return advance_entry(home, payload, version);
}

bool replace_entry_binary(const fs::path& payloadBinary, const fs::path& entry,
                          std::string_view coordinate,
                          std::string_view toVersion,
                          const PackageEntryActivation& activation) {
    const auto home = entry.parent_path().filename() == "bin"
                          ? entry.parent_path().parent_path()
                          : entry.parent_path();
    // The system home of a machine whose root is a SubOS (deployment R,
    // part 2 §5): its /usr/bin/xlings is a link of the current generation
    // into this payload, so the version that runs moves with the generation
    // and a rollback brings the previous one back. The entry is stage-0's
    // and stays the build the machine booted with.
    {
        if (subos_root::running_host(home)) {
            log::info("xlings {}: /usr/bin/xlings follows the root's generation; the entry "
                      "({}) stays as stage-0", toVersion, Config::display_path(entry));
            return true;
        }
    }
    try {
        if (activation.provider != "xim:xlings" && activation.provider != "xlings") {
            log::error("shared entry activation requires the xlings package provider");
            return false;
        }
        const auto root = fs::canonical(home);
        const auto scope = Config::subos_scope();
        std::error_code ec;
        const auto declared = fs::symlink_status(
            luban::subos::HomeView{root}.config_dir(scope.name) / "policy.json", ec);
        if (ec && ec != std::errc::no_such_file_or_directory) {
            log::error("shared entry activation cannot inspect scope policy: {}", ec.message());
            return false;
        }
        const auto entered = xlings::utils::env_cstr("XLINGS_SUBOS_MODE");
        const bool borrowed = !activation.source_home.empty();
        if (Config::workspace_config_path().lexically_normal() !=
                (Config::global_subos_dir() / ".xlings.json").lexically_normal() || borrowed ||
            declared.type() != fs::file_type::not_found || (entered && *entered)) {
            log::info("xlings {} is active in this scope; the home owner's shared entry stays {}",
                      toVersion, Config::display_path(entry));
            return true;
        }
        const auto source = fs::canonical(payloadBinary);
        const auto store = root / "data" / "xpkgs";
        const auto relative = source.lexically_relative(store);
        const auto owner = xvm::coordinate_from_payload_path(source.generic_string());
        if (!owner || owner->package != "xlings" ||
            (!owner->ns.empty() && owner->ns != "xim") || relative.empty() ||
            relative.is_absolute() ||
            (relative.begin()->string() != "xim-x-xlings" && relative.begin()->string() != "xlings")) {
            log::error("shared entry activation requires this home's xlings package payload");
            return false;
        }
        if (!Config::home_context().writable()) {
            log::error("shared entry activation refused: this home's layout is read-only");
            return false;
        }
        if (luban::platform::on_posix()) {
            // Owners and who this runs as are the host's answers: through the host door.
            const auto home_owner = luban::subos::door::owner(root);
            const auto entry_owner = luban::subos::door::owner(entry);
            const auto uid = luban::subos::door::user_ids().uid;
            // A home with no entry yet (one of another system, design 2026-12-25 §12.2) has none to own.
            std::error_code eec;
            const bool absent = fs::symlink_status(entry, eec).type() == fs::file_type::not_found;
            if (!home_owner || (!entry_owner && !absent) ||
                (uid != 0 && (*home_owner != uid || (entry_owner && *entry_owner != uid)))) {
                log::error("shared entry activation requires the home owner's authority");
                return false;
            }
        }
    } catch (const std::exception& error) {
        log::error("shared entry activation refused: {}", error.what());
        return false;
    }
    if (!entry_binary::replace_with(payloadBinary, entry, coordinate,
                                    toVersion)) {
        return false;
    }
    // `<home>/bin/xlings`, or `<home>/xlings` in the bootstrap layout
    // (`xlings_binary_in_home` accepts both, so this must too).
    const auto summary = repoint_stale_shims(home);
    if (summary.repointed != 0) {
        log::info("re-pointed {} shim(s) to the new entry binary",
                  summary.repointed);
    }
    for (const auto& [path, why] : summary.failed) {
        log::warn("could not re-point {}: {} -- run `self doctor --fix`",
                  Config::display_path(path), why);
    }
    return true;
}


std::string entry_command(const fs::path& home, std::string_view args) {
    auto entry = xlings_binary_in_home(home);
    if (entry.empty()) entry = home / "bin" / ("xlings" + std::string(program_suffix()));
    const auto quoted = luban::platform::shell_quote(entry.string());
    if (luban::platform::on_windows()) {
        return std::format("& {} {}", quoted, args);
    } else {
        return std::format("{} {}", quoted, args);
    }
}

}
