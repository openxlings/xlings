module;

module xlings.core.xvm.shim_table;

import std;
import luban.subos.home_view;

import xlings.core.log;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.shim_identity;
import xlings.core.xvm.db;
import xlings.core.xvm.runner;
import xlings.core.xvm.bound_view;
import xlings.core.semver;
import xlings.core.xself.init;
import xlings.entry.record;
import xlings.entry.resolve;
import luban.platform;
import nlohmann.json;

namespace xlings::xvm {

// The running system's executable suffix (mcpplibs.os' conventions): an image
// names its shims as the system it was loaded upon does.
std::string shim_filename(std::string_view name) {
    std::string fn(name);
    const auto ext = luban::platform::exe_suffix();
    if (!ext.empty() && !fn.ends_with(ext)) fn += ext;
    return fn;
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
                       const std::filesystem::path& formerEntry) {
    ShimClassifier classifier(entryBinary, formerEntry);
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
                scan.stale.emplace(std::move(fname), id.handoffCapable);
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
        // often `xlings.exe`'s own hard link. `displace_locked_file` renames
        // the occupant aside there and is a plain unlink on POSIX.
        if (!luban::platform::displace_locked_file(path)) {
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
        if (luban::platform::on_windows()) {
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

// Whether the entry's built-in libokrun (`0.8.0`) satisfies a program's runner condition.
bool entry_okrun_meets(const std::string& condition, const std::string& entry_version) {
    const auto parsed = runner::parse_condition(condition);
    if (!parsed) return false;
    const auto& c = *parsed;
    const auto bare = [](std::string_view p) {
        const auto colon = p.find(':');
        return std::string(colon == std::string_view::npos ? p : p.substr(colon + 1));
    };
    if (!c.package.empty() && bare(c.package) != "okrun") return false;
    if (!c.exact.empty()) return c.exact == entry_version;
    if (c.range.empty()) return true;
    const auto version = semver::parse(entry_version);
    const auto range = semver::parse_range(c.range);
    return version && range && semver::satisfies(*version, *range);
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

void write_shim_records(const std::filesystem::path& subos_dir,
                        const Workspace& active,
                        const VersionDB& db,
                        const std::vector<ProjectContribution>& projects,
                        const ShimRecordContext& ctx) {
    namespace fs = std::filesystem;
    namespace rec = xlings::entry::record;
    if (subos_dir.empty() || ctx.home_dir.empty()) return;
    const auto dir = rec::record_dir(subos_dir);
    std::error_code ec;
    const auto home = ctx.home_dir.string();

    // The files a record's answer depends on: changed (size or mtime) -> the entry hands the call
    // to the full xlings image, which resolves again and rewrites the records.
    std::vector<rec::Basis> basis;
    for (const auto& file : {ctx.home_dir / ".xlings.json",
                             ctx.home_dir / "data" / "versions.json",
                             subos_dir / ".xlings.json"})
        basis.push_back(rec::basis_of(file));

    // A scope whose state carries an isolation policy runs its programs through the image's
    // confinement, which a native record cannot express: every record of that scope falls back.
    bool scope_isolated = false;
    {
        const auto manifest = subos_dir / ".xlings.json";
        std::error_code sec;
        if (fs::exists(manifest, sec)) {
            std::ifstream in(manifest, std::ios::binary);
            const auto j = in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json();
            if (!j.is_object()) {
                scope_isolated = true;
            } else {
                const auto it = j.find("policy");
                scope_isolated = it != j.end() && !it->is_null();
            }
        }
    }

    // The home's xlings selection serves a scope without its own (design 2026-12-17 D143, D145):
    // every scope gets an `xlings` record, and the home's selection is in its basis.
    Workspace effective = active;
    if (const auto homeScope = luban::subos::HomeView{ctx.home_dir}.instance("default");
        !effective.contains("xlings") && subos_dir.lexically_normal() != homeScope.lexically_normal()) {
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
        const auto program = fs::path(name).stem().string();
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
                if (fs::path(shim_filename(target)).stem().string() != program) continue;
                if (const auto* found = find_vdata(db, target, v)) {
                    data = found;
                    version = v;
                    break;
                }
            }
        }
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
            const auto configured = ctx.runners.find("ok");
            const bool configured_ok = configured == ctx.runners.end()
                || entry_okrun_meets(configured->second, ctx.entry_okrun_version);
            if (configured_ok && entry_okrun_meets(data->runner, ctx.entry_okrun_version)) {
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
        const auto program = fs::path(name).stem().string();
        if (!written.contains(program + ".json")) {
            rec::Record r;
            r.name = program;
            r.basis = basis;
            r.fallback = true;
            write_record(r);
        }
    }

    // A home whose entry is a runner (design 2026-12-18 X7): each record is a launch record beside
    // the name, written whole each time; a name only the xlings program can start goes, and says so.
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
                const auto link = bin / (name + std::string(luban::platform::exe_suffix()));
                if (fs::exists(fs::symlink_status(link, ec)) && runner.classify(link).state == ShimState::Current)
                    fs::remove(link, ec);
                fs::remove(launch, ec);
                if (name != "xlings") unserved.push_back(name);
                continue;
            }
            luban::platform::write_file_atomic(launch.string(), text);
            launched.insert(launch.filename().string());
        }
        for (fs::directory_iterator it(bin, ec), end; !ec && it != end; it.increment(ec)) {
            const auto file = it->path().filename().string();
            if (file.ends_with(".okrun") && !launched.contains(file)) fs::remove(it->path(), ec);
        }
        if (!unserved.empty()) {
            std::string names;
            for (const auto& n : unserved) names += (names.empty() ? "" : ", ") + n;
            log::warn("{}: {} need the xlings program to start, which this home's runner entry is not; "
                      "they are not in {}", subos_dir.string(), names, bin.string());
        }
    }

    // Records of names no longer in the table are derived state: the table's writer removes them.
    if (fs::is_directory(dir, ec)) {
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto file = it->path().filename().string();
            if (!file.ends_with(".json") || written.contains(file)) continue;
            std::error_code rec;
            fs::remove(it->path(), rec);
        }
    }
}

} // namespace xlings::xvm
