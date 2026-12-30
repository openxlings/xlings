module;

module xlings.core.xvm.shim_table;

import std;
import xlings.core.state.release;
import xlings.core.state.store;
import xlings.core.xvm.slice;
import luban.subos.home_view;

import xlings.core.log;
import xlings.core.system;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.shim_identity;
import xlings.core.xvm.db;
import xlings.core.xvm.runner;
import xlings.core.xvm.bound_view;
import xlings.core.xself.init;
import xlings.entry.record;
import xlings.entry.resolve;
import luban.platform;
import nlohmann.json;

namespace xlings::xvm {

// A shim is a file of the home: its name takes the suffix of the home's system.
std::string shim_filename(std::string_view name) {
    return program_name_of(name) + std::string(program_suffix());
}

std::set<std::string> compute_desired(
    const VersionDB& db,
    const Workspace& active,
    const std::vector<ProjectContribution>& projects)
{
    std::set<std::string> desired;

    for (const auto& [target, version] : active) {
        if (version.empty()) continue;
        if (effective_kind_of(db, target, version) != "program") continue;

        if (get_vdata(db, target, version) == nullptr) continue;
        desired.insert(shim_filename(target));
    }

    for (const auto& project : projects) {
        if (!project.readable) continue;
        for (const auto& cmd : project.commands) {
            if (cmd.empty()) continue;
            desired.insert(shim_filename(cmd));
        }
    }

    return desired;
}

ActualScan scan_actual(const std::filesystem::path& binDir,
                       const std::filesystem::path& entryBinary,
                       std::vector<std::filesystem::path> formerEntries) {
    ShimClassifier classifier(entryBinary, std::move(formerEntries));
    return scan_actual(binDir, classifier);
}

ActualScan scan_actual(const std::filesystem::path& binDir,
                       ShimClassifier& classifier) {
    ActualScan scan;
    std::error_code ec;
    if (!std::filesystem::exists(binDir, ec)) return scan;

    for (const auto& entry : luban::platform::dir_entries(binDir)) {
        std::error_code fec;
        if (!entry.is_regular_file(fec) && !entry.is_symlink(fec)) continue;
        auto fname = entry.path().filename().string();

        // Displacement debris, not a routing entry.
        //
        // When a shim cannot be unlinked because it is running,
        // `displace_locked_file` renames it to `<name>.xlings.old[N]` on
        // Windows and schedules the OS to drop it at reboot. That leftover is
        // still a link to the entry binary, so without this it would scan as
        // ours, fail to match any desired name, be queued for removal, and be
        // renamed aside AGAIN -- `slang.exe.xlings.old.xlings.old`, growing a
        // suffix per rebuild. The platform layer owns these files; the table
        // does not see them.
        if (fname.find(".xlings.old") != std::string::npos) continue;

        const auto id = classifier.classify(entry.path());
        switch (id.state) {
            case ShimState::Current: scan.ours.insert(std::move(fname)); break;
            case ShimState::Stale:
                scan.stale.emplace(std::move(fname), id.hands_off());
                break;
            case ShimState::Foreign: scan.foreign.push_back(std::move(fname)); break;
            case ShimState::Unknown: scan.unknown.push_back(std::move(fname)); break;
        }
    }
    std::ranges::sort(scan.foreign);
    std::ranges::sort(scan.unknown);
    return scan;
}

TableDiff plan_table(const std::set<std::string>& desired,
                     const ActualScan& actual,
                     const std::vector<std::string>& reserved) {
    std::set<std::string> protectedNames;
    for (const auto& name : reserved) {
        protectedNames.insert(shim_filename(name));
    }

    TableDiff diff;
    // Protection is one-directional: never REMOVE a reserved name, but do add
    // it when the workspace actually has it active. `xlings` is a real package
    // -- installing it into a subos should give that subos its shim -- while
    // the file `ensure_subos_shims` places in a subos that never installed it
    // must survive a rebuild that has no workspace entry to justify it.
    for (const auto& want : desired) {
        if (!actual.ours.contains(want) && !actual.stale.contains(want)) {
            diff.toAdd.push_back(want);
        }
    }
    for (const auto& have : actual.ours) {
        if (protectedNames.contains(have)) continue;
        if (!desired.contains(have)) diff.toRemove.push_back(have);
    }
    // Stale is ours: the same keep/remove rule, with "keep" meaning relink.
    for (const auto& [have, handoff] : actual.stale) {
        if (desired.contains(have) || protectedNames.contains(have)) {
            diff.toRepoint.push_back(have);
        } else {
            diff.toRemove.push_back(have);
        }
    }
    // A foreign file whose name we also want is NOT ours to replace: the user
    // put a real binary there. Reported, never overwritten — so drop it from
    // toAdd rather than clobbering it.
    for (const auto& name : actual.foreign) {
        std::erase(diff.toAdd, name);
    }
    for (const auto& name : actual.unknown) {
        std::erase(diff.toAdd, name);
    }
    diff.foreign = actual.foreign;
    diff.unknown = actual.unknown;
    return diff;
}

TableReport apply_table(const TableDiff& diff,
                        const std::filesystem::path& binDir,
                        const std::filesystem::path& entryBinary) {
    TableReport report;
    report.foreign = diff.foreign;

    std::error_code ec;
    if (!diff.toAdd.empty()) {
        std::filesystem::create_directories(binDir, ec);
    }

    for (const auto& name : diff.toAdd) {
        auto dst = binDir / name;
        if (xself::create_shim(entryBinary, dst) == xself::LinkResult::Failed) {
            report.failed.emplace_back(name, "could not create");
            log::debug("[shim-table] create failed: {}", dst.string());
            continue;
        }
        report.added.push_back(name);
    }

    // Relink in place. `create_shim` frees the path first (renaming a running
    // image aside on Windows), so a stale shim that is executing right now is
    // replaced without disturbing the process running it.
    for (const auto& name : diff.toRepoint) {
        auto dst = binDir / name;
        if (xself::create_shim(entryBinary, dst) == xself::LinkResult::Failed) {
            report.failed.emplace_back(name, "could not relink");
            log::debug("[shim-table] relink failed: {}", dst.string());
            continue;
        }
        report.repointed.push_back(name);
    }

    for (const auto& name : diff.toRemove) {
        auto path = binDir / name;
        // Not a bare `fs::remove`. On Windows a shim that is currently
        // running cannot be unlinked, and the shim being removed is very
        // often `xlings.exe`'s own hard link. `free_shim_path` renames
        // the occupant aside there and is a plain unlink on POSIX.
        if (!xself::free_shim_path(path)) {
            report.failed.emplace_back(name, "in use");
            log::debug("[shim-table] remove failed (in use): {}", path.string());
            continue;
        }
        report.removed.push_back(name);
    }

    return report;
}

namespace {

// The payload root of a registration's path: `.../data/xpkgs/<package>/<version>`.
std::filesystem::path payload_root_of(const std::filesystem::path& path) {
    const auto normal = path.lexically_normal();
    // Start from the volume and its root directory: `root_path()` and element-wise rebuilding
    // both drop a Windows volume under an openkal runtime (design 2026-12-16, Windows
    // single-file home).
    std::filesystem::path root = normal.root_name().string() + normal.root_directory().string();
    int after = -1;
    for (const auto& part : normal.relative_path()) {
        if (after >= 2) break;
        root /= part;
        if (after >= 0) ++after;
        else if (part == "xpkgs" && root.parent_path().filename() == "data") after = 0;
    }
    return after == 2 ? root : path;
}

std::filesystem::path program_file_of(const VData& vdata, const std::string& home,
                                      const std::string& name) {
    if (vdata.file.empty()) {
        std::error_code ec;
        const auto base = std::filesystem::path(expand_path(vdata.path, home));
        if (std::filesystem::exists(base / name, ec)) return base / name;
        if (std::filesystem::exists(base / "bin" / name, ec)) return base / "bin" / name;
        if (current_system().os == "windows") {
            for (auto ext : {".exe", ".bat", ".cmd"}) {
                if (std::filesystem::exists(base / (name + ext), ec)) return base / (name + ext);
                if (std::filesystem::exists(base / "bin" / (name + ext), ec)) return base / "bin" / (name + ext);
            }
        }
        return {};
    }
    auto relative = vdata.file;
    const auto host = runner::host_format();
    const auto arch = host.substr(host.find('-') + 1);
    for (auto at = relative.find("${arch}"); at != std::string::npos; at = relative.find("${arch}", at + arch.size()))
        relative.replace(at, 7, arch);
    return payload_root_of(expand_path(vdata.path, home)) / relative;
}

const VData* find_vdata(const VersionDB& db, const std::string& target, const std::string& version) {
    if (auto* d = get_vdata(db, target, version)) return d;
    auto it = db.find(target);
    if (it == db.end()) return nullptr;
    for (const auto& [key, data] : it->second.versions)
        if (key == version || strip_namespace(key) == strip_namespace(version)) return &data;
    return nullptr;
}

}  // namespace

namespace {
// One record as the runner's launch record: `image` or `program`, then `prepend PATH=` for each
// directory put in front of PATH, and the record's `set` / `prepend` values in order. Empty: the
// record falls back to the xlings program, which a runner cannot express.
std::string launch_record_text(const xlings::entry::record::Record& record) {
    if (record.fallback || record.file.empty() || (record.format != "native" && record.format != "ok")) return {};
    std::string text = std::format("# {}: the xlings shim record of this name, for the runner\n", record.name);
    text += std::format("{} {}\n", record.format == "ok" ? "image" : "program", record.file);
    // PATH gets each directory in front, the first written foremost.
    for (auto it = record.path_prefix.rbegin(); it != record.path_prefix.rend(); ++it)
        text += std::format("prepend PATH={}\n", *it);
    for (const auto& e : record.envs)
        text += std::format("{} {}={}\n", e.op == "set" ? "set" : "prepend", e.name, e.value);
    return text;
}
}  // namespace

namespace {

// Whether the scope whose state this is states a policy, read again when the file changed. One that cannot be read does.
bool isolated_(const std::filesystem::path& manifest) {
    static struct { std::filesystem::path file; std::string stat; bool isolated; } kept;
    const auto stat = state::stat_of(manifest);
    if (stat.empty()) return false;
    if (kept.file == manifest && kept.stat == stat) return kept.isolated;
    std::ifstream in(manifest, std::ios::binary);
    const auto doc = in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json();
    const auto policy = doc.is_object() ? doc.find("policy") : doc.end();
    kept = { manifest, stat, !doc.is_object() || (policy != doc.end() && !policy->is_null()) };
    return kept.isolated;
}

}  // namespace

void write_shim_records(const std::filesystem::path& subos_dir,
                        const Workspace& active,
                        const VersionDB& db,
                        const std::vector<ProjectContribution>& projects,
                        const ShimRecordContext& ctx,
                        bool part) {
    namespace fs = std::filesystem;
    namespace rec = xlings::entry::record;
    if (subos_dir.empty() || ctx.home_dir.empty()) return;
    const auto dir = rec::record_dir(subos_dir);
    std::error_code ec;
    const auto home = ctx.home_dir.string();

    // The files a record's answer depends on: changed (size or mtime) -> the entry hands the call
    // to the full xlings image, which resolves again and rewrites the records.
    // The settings of the home and of the scope, and, for what a release starts, that release's record (added below): a
    // release that is registered again, or gone, takes its routes with it, and no other's (design 2026-12-29 D272).
    std::vector<rec::Basis> basis;
    for (const auto& file : {ctx.home_dir / ".xlings.json", subos_dir / ".xlings.json"})
        basis.push_back(rec::basis_of(file));
    const auto releases = state::place_of_home(ctx.home_dir).records;

    // A scope whose state carries an isolation policy runs its programs through the image's
    // confinement, which a native record cannot express: every record of that scope falls back.
    const bool scope_isolated = isolated_(subos_dir / ".xlings.json");

    // The home's xlings selection serves a scope without its own (design 2026-12-17 D143, D145):
    // every scope gets an `xlings` record, and the home's selection is in its basis.
    Workspace effective = active;
    if (const auto homeScope = luban::subos::HomeView{ctx.home_dir}.instance("default");
        !part && !effective.contains("xlings") && subos_dir.lexically_normal() != homeScope.lexically_normal()) {
        if (auto selected = xlings::entry::resolve::home_selection(ctx.home_dir); !selected.empty()) {
            effective["xlings"] = std::move(selected);
            basis.push_back(rec::basis_of(homeScope / ".xlings.json"));
        }
    }

    auto desired = compute_desired(db, effective, projects);
    std::set<std::string> written;

    const auto write_record = [&](const rec::Record& r) -> bool {
        const auto path = rec::record_file(subos_dir, r.name);
        if (auto done = rec::write(path, r); !done) {
            log::debug("[shim-record] {}: {}", path.string(), done.error());
            return false;
        }
        written.insert(path.filename().string());
        return true;
    };

    for (const auto& name : desired) {
        if (name.empty()) continue;
        const auto program = program_name_of(name);
        rec::Record r;
        r.name = program;
        r.format = "native";
        r.basis = basis;
        r.fallback = true;   // until this name's target is resolved below

        const VData* data = nullptr;
        std::string version;
        if (const auto it = effective.find(program); it != effective.end() && !it->second.empty()) {
            version = it->second;
            data = find_vdata(db, program, version);
        } else {
            for (const auto& [target, v] : effective) {
                if (v.empty()) continue;
                if (program_name_of(shim_filename(target)) != program) continue;
                if (const auto* found = find_vdata(db, target, v)) {
                    data = found;
                    version = v;
                    break;
                }
            }
        }
        if (data)
            if (const auto of = releases_of(*data); !of.empty())
                if (const auto record = releases / state::file_name({of.front().package, of.front().version}); fs::exists(record, ec))
                    r.basis.push_back(rec::basis_of(record));
        if (!data || !data->alias.empty()) {
            write_record(r);
            continue;
        }
        // `ldd` answers through its argument's own loader (shim_dispatch's PT_INTERP
        // delegation), which the image has and a direct record start does not.
        if (scope_isolated || (program == "ldd" && luban::platform::on_linux())) {
            write_record(r);
            continue;
        }
        const std::string fmt = data->format.empty() ? "native" : data->format;
        const bool native = runner::native(fmt, ctx.runners);
        std::string record_format;
        bool resolvable = false;
        if (native) {
            record_format = "native";
            resolvable = true;
        } else if (fmt == "ok") {
            // The entry starts it: xlings' image through any loader entry, another program's
            // image where the entry starts programs with their own arguments (a runner entry,
            // a door with the V2 marker); else the image starts it through the entry's okrun role.
            const bool starts = program == "xlings" || ctx.entry_starts_programs || !ctx.runner_entry.empty();
            if (starts && runner::entry_runs_ok(ctx.runners, data->runner, ctx.entry_okrun)) {
                record_format = "ok";
                resolvable = true;
            }
        }
        if (!resolvable) {
            write_record(r);
            continue;
        }
        const auto file = program_file_of(*data, home, program);
        if (file.empty() || !fs::exists(file, ec)) {
            write_record(r);
            continue;
        }
        if (record_format == "native" && luban::platform::on_windows()) {
            auto ext = file.extension().string();
            for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (ext == ".bat" || ext == ".cmd") {   // cmd.exe's own quoting: the image runs it
                write_record(r);
                continue;
            }
        }
        // A door registered as a program is no client: started, it would only ask for the selection again. The entry
        // knows it in the registrations (entry.resolve), and is left to read them.
        if (record_format == "native" && program == "xlings" && !xlings::entry::resolve::door_build_of(file).empty()) {
            write_record(r);
            continue;
        }
        r.fallback = false;
        r.format = record_format;
        r.file = file.string();
        r.run = record_format == "ok" ? std::vector<std::string>{"@loader"} : std::vector<std::string>{};

        bool vanishing = false;
        for (const auto& [key, raw] : data->envs) {
            auto value = expand_subos_placeholder(
                normalize_subos_paths(expand_path(raw, home), home, subos_dir.string()),
                subos_dir.string());
            if (vanishing_xlings_reference(value)) { vanishing = true; break; }
            r.envs.push_back({key, std::move(value), "prepend", "program"});
        }
        if (vanishing) {
            r.fallback = true;
            r.file.clear();
            r.run.clear();
            r.envs.clear();
            write_record(r);
            continue;
        }
        r.envs.push_back({"XLINGS_SUBOS_LIB", (subos_dir / "lib").string(), "set", "program"});
        for (const auto& e : ctx.envs)
            r.envs.push_back({e.name, e.value, e.op, e.source});

        if (const auto view = bound_view(ctx.home_dir, payload_root_of(expand_path(data->path, home)),
                                         ctx.bindings))
            r.path_prefix.push_back(view->string());
        r.path_prefix.push_back(file.parent_path().string());
        r.path_prefix.push_back((subos_dir / "bin").string());
        write_record(r);
    }

    // Names a project brings into this table are not this scope's own: a record that falls back
    // keeps dispatch's project and ambient rules intact.
    for (const auto& name : desired) {
        const auto program = program_name_of(name);
        if (!written.contains(program + ".json")) {
            rec::Record r;
            r.name = program;
            r.basis = basis;
            r.fallback = true;
            write_record(r);
        }
    }

    // A home whose entry is a runner (design 2026-12-18 X7): each record is a launch record beside
    // the name, written whole each time; a name only the xlings program can start goes. That is the
    // state of such a home and not a finding: its program starts payloads by their paths, so the
    // names are in the detailed output only.
    if (!ctx.runner_entry.empty()) {
        const auto bin = subos_dir / "bin";
        std::vector<std::string> unserved;
        std::set<std::string> launched;
        ShimClassifier runner(ctx.runner_entry);
        for (const auto& file : written) {
            const auto name = fs::path(file).stem().string();
            const auto record = rec::read(rec::record_file(subos_dir, name));
            const auto text = record ? launch_record_text(*record) : std::string{};
            const auto launch = bin / (name + ".okrun");
            if (text.empty()) {
                const auto link = bin / (name + std::string(program_suffix()));
                if (fs::exists(fs::symlink_status(link, ec)) && runner.classify(link).state == ShimState::Current)
                    fs::remove(link, ec);
                fs::remove(launch, ec);
                if (name != "xlings") unserved.push_back(name);
                continue;
            }
            luban::platform::write_file_atomic(launch.string(), text);
            launched.insert(launch.filename().string());
        }
        for (fs::directory_iterator it(bin, ec), end; !part && !ec && it != end; it.increment(ec)) {
            const auto file = it->path().filename().string();
            if (file.ends_with(".okrun") && !launched.contains(file)) fs::remove(it->path(), ec);
        }
        if (!unserved.empty()) {
            std::string names;
            for (const auto& n : unserved) names += (names.empty() ? "" : ", ") + n;
            log::debug("{}: {} need the xlings program to start, which this home's runner entry is not; "
                       "they are not in {}", subos_dir.string(), names, bin.string());
        }
    }

    // Records of names no longer in the table are derived state: the table's writer removes them.
    if (!part && fs::is_directory(dir, ec)) {
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto file = it->path().filename().string();
            if (!file.ends_with(".json") || written.contains(file)) continue;
            std::error_code rec;
            fs::remove(it->path(), rec);
        }
    }
}

} // namespace xlings::xvm
