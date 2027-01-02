module xlings.core.xvm.shim;

import std;
import xlings.core.utils;
import xlings.core.view.envs;
import xlings.core.view.isolation;
import xlings.core.view.declaration;
import luban.subos.kit;
import luban.subos.caps;
import luban.subos.ports;
import luban.subos.home_view;
import xlings.core.view.scope;
import nlohmann.json;
import xlings.core.config;
import xlings.core.log;
import xlings.core.diag;
import luban.platform;
import mcpplibs.os;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.system;   // program_name_of
import xlings.core.xvm.errors;
import xlings.core.xvm.owner;
import xlings.core.xvm.runner;
import xlings.core.version_order;
import luban.okelf;
// For `project_contributions()` -- the one answer to "which project
// declares this command". Implementation-unit import only; the xvm
// interface stays free of xself.
import xlings.core.xself.init;
import xlings.core.xvm.shim_table;
import xlings.core.xvm.shim_view;
import xlings.core.xvm.bound_view;
import xlings.entry.exec;
import xlings.entry.record;
import xlings.core.home_config;
import xlings.core.state.store;
import xlings.core.state.selection;
import xlings.core.home_identity;
import luban.subos.rootfs;
import luban.platform.target;
import xlings.core.home.layers;
import xlings.core.home;

namespace xlings::xvm {

std::expected<std::string, std::string> root_compiler_alias(std::string alias,
    const VData& data, const std::filesystem::path& scope, const std::filesystem::path& root) {
    if (!luban::platform::on_linux()) return alias;
    if (!data.bindingGroup || data.bindingGroup->provider != "xim:gcc"
        || data.bindingGroup->rootTarget != "xim-gnu-gcc") return alias;
    const auto end = alias.find_first_of(" \t");
    const auto driver = std::filesystem::path(alias.substr(0, end)).filename().string();
    const bool compiler = driver == "gcc" || driver == "g++" || driver == "cc" || driver == "c++"
        || driver.ends_with("-gcc") || driver.ends_with("-g++") || driver.ends_with("-c++");
    if (!compiler || !luban::subos::rootfs::running_projection(root, scope)) return alias;
    const auto flag = "--sysroot=" + scope.string();
    const auto found = alias.find(flag);
    if (found == alias.npos || (found > 0 && alias[found - 1] != ' ' && alias[found - 1] != '\t')
        || (found + flag.size() != alias.size() && alias[found + flag.size()] != ' '
            && alias[found + flag.size()] != '\t')) return alias;
    std::string loader;
    if constexpr (luban::platform::build_arch() == "x86_64") loader = "/lib64/ld-linux-x86-64.so.2";
    else if constexpr (luban::platform::build_arch() == "aarch64") loader = "/lib/ld-linux-aarch64.so.1";
    else return std::unexpected("this GCC root has no supported logical loader for its architecture");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(root / std::filesystem::path(loader).relative_path(), ec) || ec)
        return std::unexpected("the GCC root has no logical glibc loader " + loader + "; install glibc in this scope");
    alias.replace(found, flag.size(), "--sysroot=/");
    alias += " -Wl,--dynamic-linker," + loader;
    return alias;
}

bool is_xlings_binary(std::string_view name) {
    return name == "xlings";
}

// `argv[0]` is the running machine's, so the suffix taken off is this machine's.
std::string extract_program_name(const char* argv0) {
    return entry::record::started_as(argv0);
}

std::optional<std::filesystem::path>
resolve_owner_home(const std::filesystem::path& invoked) {
    namespace fs = std::filesystem;

    // The nearest home above the file, by home_identity's one answer: its
    // marker, else the legacy layout minus a SubOS. The structural predicate
    // this replaced accepted a SubOS, since every SubOS has an empty `subos/`
    // of its own (#617), and the walk stopped one level too early.
    //
    // One link at a time, the file's own location first. Resolving the whole
    // chain answered with where the ENTRY lives, which is the home only when
    // the entry is the home's own file: a home whose entry links to a system
    // package's binary (deployment S) had every shim anchored to nothing. A
    // link to a shim from outside any home still reaches it on the next hop.
    auto walk_up = [](fs::path p) -> std::optional<fs::path> {
        for (int hop = 0; hop < 16; ++hop) {
            std::error_code ec;
            auto dir = fs::weakly_canonical(p.parent_path(), ec);
            if (ec || dir.empty()) dir = p.parent_path();
            if (auto h = home_identity::nearest_home(dir)) return h;
            if (!fs::is_symlink(p, ec)) break;
            auto target = fs::read_symlink(p, ec);
            if (ec) break;
            p = target.is_absolute() ? target : dir / target;
        }
        return std::nullopt;
    };

    if (invoked.has_parent_path() && !invoked.parent_path().empty()) {
        std::error_code ec;
        auto abs = fs::absolute(invoked, ec);
        if (!ec) {
            if (auto h = walk_up(abs)) return h;
        }
    } else if (!invoked.empty()) {
        // Found on PATH, as a shell finds it: argv[0] is the bare name, and
        // the file the shell ran is the first of that name there. Its home --
        // not the entry's -- is the owner: a user's view runs the system's
        // xlings through shims of its own (part 2 J48), and the entry's home
        // answered with the system's choice.
        const auto path = utils::get_env_or_default("PATH");
        for (std::size_t start = 0; start <= path.size();) {
            auto end = path.find(luban::platform::path_separator(), start);
            if (end == std::string::npos) end = path.size();
            const auto dir = path.substr(start, end - start);
            start = end + 1;
            if (dir.empty()) continue;
            std::error_code ec;
            const auto candidate = fs::path(dir) / invoked;
            if (!fs::exists(fs::symlink_status(candidate, ec))) continue;
            if (auto h = walk_up(candidate)) return h;
            break;
        }
    }

    auto exe = luban::platform::get_executable_path();
    if (!exe.empty()) {
        if (auto h = walk_up(exe)) return h;
    }
    return std::nullopt;
}

std::optional<std::filesystem::path>
handoff_target(const std::filesystem::path& ownImage) {
    namespace fs = std::filesystem;
    if (ownImage.empty()) return std::nullopt;

    // A shim by location: `<home>/subos/<s>/bin/<name>`. The entry itself,
    // a payload in the store, a release archive and a dev build all live
    // elsewhere, and none of them ever hands off.
    const auto bin = ownImage.parent_path();
    if (bin.filename() != "bin") return std::nullopt;
    if (bin.parent_path().parent_path().filename() != "subos") {
        return std::nullopt;
    }

    const auto home = resolve_owner_home(ownImage);
    if (!home) return std::nullopt;
    const auto entry = *home / "bin"
        / ((luban::platform::os_name() == "windows") ? "xlings.exe" : "xlings");

    const auto self = luban::platform::file_identity(ownImage);
    const auto target = luban::platform::file_identity(entry);
    if (!self || !target || *self == *target) return std::nullopt;

    std::error_code ec;
    const auto sizeA = fs::file_size(ownImage, ec);
    if (ec) return std::nullopt;
    const auto sizeB = fs::file_size(entry, ec);
    if (ec) return std::nullopt;
    const auto timeA = fs::last_write_time(ownImage, ec);
    if (ec) return std::nullopt;
    const auto timeB = fs::last_write_time(entry, ec);
    if (ec) return std::nullopt;
    if (sizeA == sizeB && timeA == timeB) return std::nullopt;

    return entry;
}

void leave_given_directories() {
    for (const auto name : xlings::entry::exec::kGivenDirectories)
        luban::platform::unset_env_variable(std::string(name));
}

bool consume_handoff_marker() {
    const char* v = xlings::utils::env_cstr("XLINGS_HANDOFF");
    if (v == nullptr || *v == '\0') return false;
    xlings::utils::set_env("XLINGS_HANDOFF", "");
    return true;
}

bool home_knows_program(const std::filesystem::path& home,
                        const std::string& program) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto cfg = home / ".xlings.json";
    if (!fs::is_regular_file(cfg, ec)) return false;

    // Distinguish "unreadable due to ownership" from "genuinely not
    // registered". A sudo-installed home is root-owned; a later non-root
    // invocation can't read its .xlings.json and would otherwise get a
    // misleading "<program>: not installed" instead of a permissions hint.
    if (std::ifstream probe(cfg, std::ios::binary); !probe.is_open()) {
        log::warn("cannot read {} (permission denied)",
                  Config::display_path(cfg));
        log::warn("  this home may be owned by another user — avoid mixing "
                  "sudo and non-sudo xlings on the same home");
        return false;
    }

    auto has_versions = [](const nlohmann::json& e) {
        return e.is_object() && e.contains("versions")
            && e["versions"].is_object() && !e["versions"].empty();
    };

    // Fast path: the home config's `dbIndex` (written beside `versions` by
    // every current writer) answers the existence question from the cheap
    // capture -- a lex of the config's first few hundred bytes instead of a
    // DOM of all 3.6 MB. The index is a fast path, never an authority: a
    // MISS here falls through to the real database below, because a
    // hand-edited config can carry a `versions` entry the index does not
    // know. A HIT is as good as the DB saying yes -- both were written by
    // the same save_versions dump, so trusting the index on a hit is the
    // same trust every DB reader already extends to that writer.
    if (auto cap = home_config_capture(cfg, HomeCaptureMode::AbortAtVersions);
        cap && cap->ok) {
        if (auto idx = cap->json.find("dbIndex"); idx != cap->json.end()
            && idx->is_object()) {
            if (idx->contains(program)) return true;
            for (auto it = idx->begin(); it != idx->end(); ++it) {
                // The value too, because the shim file's name may differ
                // from the DB key (VInfo::filename) -- the same comparison
                // the slow path below performs.
                if (it->is_string()
                    && it->get<std::string>() == program) {
                    return true;
                }
            }
        }
    }

    // The real check, against the real database: the versions DB file when
    // the home has one, else the home config's `versions` field.
    // load_versions_json owns that choice; neither source counts as "empty"
    // just because the other exists.
    auto versionsRoot = load_versions_json(home);
    if (!versionsRoot || !versionsRoot->is_object()) return false;
    const auto& versions = *versionsRoot;

    if (versions.contains(program) && has_versions(versions[program]))
        return true;

    // The shim file name may differ from the DB key (VInfo::filename).
    for (auto it = versions.begin(); it != versions.end(); ++it) {
        const auto& e = it.value();
        if (!e.is_object()) continue;
        if (!e.contains("filename") || !e["filename"].is_string()) continue;
        auto fn = e["filename"].get<std::string>();
        if (!fn.empty() && program_name_of(fn) == program
            && has_versions(e)) {
            return true;
        }
    }
    return false;
}

std::optional<std::filesystem::path>
resolve_dispatch_home(const std::string& program, const char* argv0) {
    namespace fs = std::filesystem;

    auto env_or_empty = [](const char* key) -> std::string {
        return utils::get_env_or_default(key);
    };

    auto mode = env_or_empty("XLINGS_SHIM_ANCHOR");
    if (mode == "0" || mode == "legacy" || mode == "off") {
        log::debug("shim home: anchoring disabled (XLINGS_SHIM_ANCHOR={})", mode);
        return std::nullopt;
    }

    auto owner = resolve_owner_home(fs::path(argv0 ? argv0 : ""));
    auto envHomeStr = env_or_empty("XLINGS_HOME");
    fs::path envHome = envHomeStr.empty() ? fs::path{} : fs::path(envHomeStr);

    auto same = [](const fs::path& a, const fs::path& b) {
        if (a.empty() || b.empty()) return false;
        std::error_code ec;
        auto ca = fs::weakly_canonical(a, ec);
        std::error_code ec2;
        auto cb = fs::weakly_canonical(b, ec2);
        return (ec || ec2) ? (a == b) : (ca == cb);
    };

    // hop 1: owner home (the shim's own home) — the contract.
    if (owner && home_knows_program(*owner, program)) {
        if (!envHome.empty() && !same(*owner, envHome)
            && home_knows_program(envHome, program)) {
            log::warn("shim '{}' owned by {} is also resolvable in XLINGS_HOME={}; "
                      "using the owner home (env-based shim switching is deprecated "
                      "— put that home's subos bin on PATH instead)",
                      program, owner->string(), envHome.string());
        }
        log::debug("shim home: owner={} (hop 1)", owner->string());
        return owner;
    }

    // A person's view of the home this environment shows is the owner of its shims whatever it holds itself: what it
    // does not know the home below does, and dispatch in the view reads both.
    if (owner && !home::viewed_from(*owner).empty()) {
        log::debug("shim home: owner={}, a view", owner->string());
        return owner;
    }

    // hop 2: env XLINGS_HOME — DEPRECATED compat fallback ("borrowing").
    if (!envHome.empty() && !same(owner.value_or(fs::path{}), envHome)
        && home_knows_program(envHome, program)) {
        log::warn("shim '{}' is not installed in its owning home{}; falling back "
                  "to XLINGS_HOME={} (deprecated, will be removed in a future "
                  "release)",
                  program,
                  owner ? (" " + owner->string()) : std::string(""),
                  envHome.string());
        log::debug("shim home: env={} (hop 2)", envHome.string());
        return envHome;
    }

    // hop 3: default ~/.xlings — covers orphan shims copied out of a home.
    fs::path defaultHome = fs::path(luban::platform::get_home_dir()) / ".xlings";
    if (!same(owner.value_or(fs::path{}), defaultHome)
        && !same(envHome, defaultHome)
        && home_knows_program(defaultHome, program)) {
        log::debug("shim home: default={} (hop 3)", defaultHome.string());
        return defaultHome;
    }

    // No candidate knows the program: bind to the owner so the error is
    // reported against the home this shim belongs to; otherwise leave
    // Config's legacy resolution (env/default) in place.
    if (owner) {
        log::debug("shim home: owner={} (no candidate knows '{}')",
                   owner->string(), program);
        return owner;
    }
    return std::nullopt;
}

// The suffixes an executable may carry on this target, newest-first.
//
// Returned as a dynamic-extent span so the two arms have one type and the
// choice can be made by the COMPILER rather than the preprocessor: both arrays
// are compiled on every target, so a change that breaks the arm this build does
// not take fails here instead of in the other platform's CI run.
std::span<const std::string_view> executable_extensions_() {
    static constexpr std::string_view kWin[]   = {"", ".exe", ".bat", ".cmd"};
    static constexpr std::string_view kPosix[] = {""};
    if (luban::platform::on_windows()) {
        return std::span<const std::string_view>{kWin};
    } else {
        return std::span<const std::string_view>{kPosix};
    }
}

// A binding recorded by ANOTHER home (#749, design 2026-11-27 §21.2 item 3): a
// project's workspace is a directory of its own, not a home's, and a run with
// XLINGS_HOME=<other> writes that home's payload paths into it. The payload's
// identity is in the path -- the store and the version after `data/xpkgs/` --
// so the home reading it resolves that identity in its OWN store. `home` is the
// home the recorded path names (empty when it is not a store path); `rebased`
// the registration over this home's payload, when this home has it.
struct OtherHome_ {
    std::filesystem::path home;
    std::optional<VData> rebased;
};

OtherHome_ recorded_by_other_home_(const VData& vdata, const std::string& xlings_home) {
    namespace fs = std::filesystem;
    OtherHome_ out;
    // A borrowed registration names its layer on purpose (`sourceHome`).
    if (vdata.path.empty() || !vdata.sourceHome.empty()) return out;
    const fs::path recorded(expand_path(vdata.path, xlings_home));
    std::error_code ec;
    if (fs::exists(recorded, ec)) return out;
    std::vector<fs::path> parts(recorded.begin(), recorded.end());
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        if (parts[i] != "data" || parts[i + 1] != "xpkgs") continue;
        fs::path home;
        for (std::size_t j = 0; j < i; ++j) home /= parts[j];
        if (fs::weakly_canonical(home, ec) == fs::weakly_canonical(xlings_home, ec)) return out;
        out.home = home;
        fs::path mine = fs::path(xlings_home) / "data" / "xpkgs";
        for (std::size_t j = i + 2; j < parts.size(); ++j) mine /= parts[j];
        if (!fs::exists(mine, ec)) return out;
        const auto from = home.string();
        const auto rebase = [&](std::string& value) {
            if (value.starts_with(from)) value = xlings_home + value.substr(from.size());
        };
        VData mineData = vdata;
        mineData.path = mine.string();
        rebase(mineData.includedir);
        rebase(mineData.libdir);
        rebase(mineData.fileSrc);
        for (auto& [_, value] : mineData.envs) rebase(value);
        out.rebased = std::move(mineData);
        return out;
    }
    return out;
}

std::filesystem::path resolve_executable(const std::string& program_name,
                                         const std::string& path,
                                         const std::string& xlings_home) {
    namespace fs = std::filesystem;

    auto expanded = expand_path(path, xlings_home);
    auto base = fs::path(expanded);

    // Try direct: path/program_name, then path/bin/program_name
    auto candidate1 = base / program_name;
    if (fs::exists(candidate1)) return candidate1;
    auto candidate2 = base / "bin" / program_name;
    if (fs::exists(candidate2)) return candidate2;

    if (luban::platform::on_windows()) {
        // Windows: try .exe / .bat / .cmd (bare name already tried above)
        constexpr std::string_view win_exts[] = {".exe", ".bat", ".cmd"};
        for (auto ext : win_exts) {
            auto p1 = base / (program_name + std::string(ext));
            if (fs::exists(p1)) return p1;
            auto p2 = base / "bin" / (program_name + std::string(ext));
            if (fs::exists(p2)) return p2;
        }
    }

    return {};
}

AliasResolution resolve_alias_program(const std::string& program_name,
                                      const std::string& path,
                                      const std::string& xlings_home,
                                      const std::filesystem::path& subos_bin,
                                      std::string_view searchPath) {
    namespace fs = std::filesystem;

    if (program_name.empty()) return {};

    // An absolute alias is not searched for; it either exists or it does not.
    // It is NOT a host command -- a recipe that pins a full path into its own
    // payload store writes one, and calling that "satisfied by the host" gets
    // the portability question exactly backwards.
    if (fs::path(program_name).is_absolute()) {
        std::error_code ec;
        if (fs::exists(program_name, ec)) {
            return {AliasOrigin::Absolute, fs::path(program_name)};
        }
        return {};
    }

    if (auto own = resolve_executable(program_name, path, xlings_home);
        !own.empty()) {
        return {AliasOrigin::Payload, std::move(own)};
    }

    // Compile-time platform choice, expressed to the COMPILER rather than to the
    // preprocessor: with `if constexpr` / a constexpr ternary both arms are still
    // type-checked on every target, so a change that breaks the arm this build does
    // not take fails here instead of in the other platform's CI run.
    const auto exts = executable_extensions_();

    const auto probe = [&](const fs::path& dir) -> fs::path {
        if (dir.empty()) return {};
        for (auto ext : exts) {
            auto candidate = dir / (program_name + std::string(ext));
            std::error_code ec;
            if (fs::exists(candidate, ec) && !fs::is_directory(candidate, ec)) {
                return candidate;
            }
        }
        return {};
    };

    if (auto sibling = probe(subos_bin); !sibling.empty()) {
        return {AliasOrigin::SubosBin, std::move(sibling)};
    }

    std::size_t start = 0;
    while (start <= searchPath.size() && !searchPath.empty()) {
        auto end = searchPath.find(luban::platform::path_separator(), start);
        auto part = searchPath.substr(
            start, end == std::string_view::npos ? std::string_view::npos
                                                 : end - start);
        if (!part.empty()) {
            if (auto hit = probe(fs::path(part)); !hit.empty()) {
                return {AliasOrigin::SystemPath, std::move(hit)};
            }
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }

    return {};
}

std::optional<std::string> merge_shim_env_value(const std::string& expanded,
                                                const std::string& existing) {
    if (existing.empty()) return expanded;
    std::size_t start = 0;
    while (start <= existing.size()) {
        auto end = existing.find(luban::platform::path_separator(), start);
        auto part = existing.substr(start, end == std::string::npos
                                           ? std::string::npos : end - start);
        if (part == expanded) return std::nullopt;  // already present
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return expanded + luban::platform::path_separator() + existing;
}

// The scope's declared isolation (XT-20 to XT-22), read once the program's scope is known (its
// variables applied): what an environment's program starts under. Unset for a name the scope does
// not claim (the host's program runs as it is).
std::optional<std::expected<std::optional<luban::subos::kit::Environment>, std::string>> gIsolation_;

std::optional<std::string> setup_envs(const VData& vdata,
                const std::string& resolved_path,
                const std::string& xlings_home,
                const std::string& active_subos_dir) {
    // The subos library farm, declared by the layer that resolved WHICH subos
    // this process runs in.
    //
    // The same contract the shell profile, `subos spawn` and `--sandbox` each
    // declare (E2a, 2026.8.11.1) -- but those three cover entry into a subos,
    // and a shim is the fourth way a program starts: `gcc` invoked from a
    // plain shell that never sourced the profile, or from a build system that
    // sanitises the environment. The `ld` wrapper in the binutils payload
    // reads this variable, so a path where nobody sets it is a path where the
    // wrapper silently does nothing -- which is indistinguishable from it
    // working.
    //
    // Set unconditionally rather than only-if-absent: this layer resolved the
    // ACTIVE subos for this process (project > env > home), and the profile's
    // value is the home's default, which is the wrong one inside a project
    // subos. The most specific answerer wins.
    if (!active_subos_dir.empty()) {
        xlings::utils::set_env(
            "XLINGS_SUBOS_LIB",
            (std::filesystem::path(active_subos_dir) / "lib").string());
    }

    // Set envs from VData
    for (auto& [key, value] : vdata.envs) {
        // Same hazard as the alias: an env value recorded at install time can
        // name that install's subos. Re-point it at the active one.
        auto expanded = expand_subos_placeholder(
            normalize_subos_paths(expand_path(value, xlings_home),
                                  xlings_home, active_subos_dir),
            active_subos_dir);
        if (auto vanishing = vanishing_xlings_reference(expanded)) {
            return vanishing;
        }
        auto existing = utils::get_env_or_default(key);
        // An unset list that means something (XDG_DATA_DIRS: /usr/share)
        // keeps its meaning behind what is put in front (J28).
        if (existing.empty()) existing = luban::platform::list_default(key);
        if (auto merged = merge_shim_env_value(expanded, existing))
            xlings::utils::set_env(key, *merged);
    }

    // Prepend resolved program's directory to PATH
    if (!resolved_path.empty()) {
        auto dir = std::filesystem::path(resolved_path).parent_path().string();
        auto existing_path = utils::get_env_or_default("PATH");
        auto bin_dir = Config::paths().binDir.string();
        std::string new_path;
        if (!dir.empty()) new_path = dir;
        if (!bin_dir.empty()) {
            if (!new_path.empty()) new_path += luban::platform::path_separator();
            new_path += bin_dir;
        }
        if (!existing_path.empty()) {
            if (!new_path.empty()) new_path += luban::platform::path_separator();
            new_path += existing_path;
        }
        xlings::utils::set_env("PATH", new_path);
    }
    // The scope's variables (design 2026-12-11 §5.7): a person's and its packages', the table
    // `subos use` applies too. A project's are what its last install took.
    if (const auto scope = Config::subos_scope(); !scope.project.empty())
        if (const auto said = view::envs::project_envs_moved_on(scope.project, Config::project_declared_envs());
            !said.empty())
            diag::emit({
                .level   = diag::Level::Warn,
                .code    = "scope.declaration_pending",
                .summary = said,
                .source  = Config::display_path(view::ProjectPlace{scope.project}.declaration()),
                .actions = {{"take the declaration", "xlings install"}},
            });
    view::envs::apply(view::envs::table());
    gIsolation_ = view::isolation::taken();
    return std::nullopt;
}

void report_vanishing_reference_(const std::string& program_name,
                                 const std::string& name) {
    if (name == "XLINGS_DYNAMIC_SUBOS_DIR") {
        log::error("xlings: '{}' needs the active subos, and none resolved",
                   program_name);
        log::error("  hint: xlings subos list   (then `xlings subos use <name>`)");
        return;
    }
    log::error("xlings: '{}' is registered against '{}', which this client "
               "does not provide", program_name, name);
    log::error("  this record was written by a newer index than the xlings "
               "running it");
    log::error("  hint: xlings self update   (entry: {})",
               std::string(Info::VERSION));
}

// ─── Host passthrough ───────────────────────────────────────────────
//
// A shim exists in a bin directory because some scope needs the NAME on PATH.
// When the scope actually being resolved makes no claim on that name, the file
// must not change anything: it hands the name back to PATH.
//
// Every comparable tool does this and every one of them excludes its own
// directories while doing it -- proto skips its shims/bin dirs and any
// directory holding a `registry.json`, aqua skips anything resolving to
// `aqua-proxy`, pyenv strips its shims dir from PATH first. rustup does not,
// and pays for it by re-exec'ing itself about twenty times before a counter
// stops it.

// Would this candidate just send us back into xlings?
bool is_own_shim_(const std::filesystem::path& candidate,
                  const std::filesystem::path& entryBinary,
                  const std::filesystem::path& home) {
    std::error_code ec;
    if (std::filesystem::equivalent(candidate, entryBinary, ec) && !ec) {
        return true;
    }
    // Path containment as well as file identity. A shim in ANOTHER home is a
    // different file, so `equivalent` says no -- but exec'ing it would land
    // us in that home's dispatch, one hop from the same question. The depth
    // guard would eventually stop it; not starting is better.
    ec.clear();
    auto canonCandidate = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) return false;
    std::error_code hec;
    auto canonHome = std::filesystem::weakly_canonical(home, hec);
    if (hec || canonHome.empty()) return false;
    auto c = canonCandidate.string();
    auto h = canonHome.string();
    return c.starts_with(h + "/") || c.starts_with(h + "\\");
}

// Was this shim reached by PATH, or named directly?
//
// The distinction decides whether passing through is honest. A shim found by
// PATH under its bare name is a ROUTING entry: the user typed a name, PATH
// happened to hit xlings's file, and if this scope has no opinion the right
// answer is whatever would have run without that file. A shim invoked by an
// explicit PATH -- `<project>/.xlings/subos/_/bin/node` -- is not that. The
// caller pointed at one installation; running a different program instead
// would be substituting for the exact thing they named.
//
// argv[0] without a path component came from a PATH search and is not a
// location (the same reading `resolve_owner_home` uses), so it is routing.
// With a path, it is routing only if the file lives in this home -- a project
// subos bin is never on PATH, so a shim there was always named deliberately.
bool invoked_as_routing_entry_(const char* argv0,
                               const std::filesystem::path& home) {
    if (argv0 == nullptr || *argv0 == '\0') return true;
    std::filesystem::path invoked(argv0);
    if (!invoked.has_parent_path() || invoked.parent_path().empty()) {
        return true;                      // bare name: came from PATH
    }
    // The DIRECTORY, never the file.
    //
    // A shim IS a symlink to the entry binary, and `weakly_canonical` follows
    // it -- so canonicalising the invoked path turns
    // `<project>/.xlings/subos/_/bin/node` into `<home>/bin/xlings` and every
    // shim on the machine looks like it lives in the home. Resolving the
    // parent directory is both correct and what the question actually is:
    // which bin directory was this reached through.
    std::error_code ec;
    auto canonDir = std::filesystem::weakly_canonical(invoked.parent_path(), ec);
    if (ec) return false;                 // cannot tell: do not substitute
    std::error_code hec;
    auto canonHome = std::filesystem::weakly_canonical(home, hec);
    if (hec || canonHome.empty()) return false;
    auto i = canonDir.string();
    auto h = canonHome.string();
    return i.starts_with(h + "/") || i.starts_with(h + "\\");
}

// The first executable on PATH with this name that is not one of ours.
std::filesystem::path find_host_passthrough_(const std::string& program_name,
                                             const std::string& xlings_home) {
    const auto raw_path = utils::get_env_or_default("PATH");
    if (raw_path.empty()) return {};

    std::filesystem::path home(xlings_home);
    auto entry = home / "bin" / (luban::platform::os_name() == "windows"
                                     ? "xlings.exe" : "xlings");

    const auto exts = executable_extensions_();

    std::string_view search(raw_path);
    std::size_t start = 0;
    while (start <= search.size()) {
        auto end = search.find(luban::platform::path_separator(), start);
        auto part = search.substr(
            start, end == std::string_view::npos ? std::string_view::npos
                                                 : end - start);
        if (!part.empty()) {
            std::filesystem::path dir{std::string(part)};
            for (auto ext : exts) {
                auto candidate = dir / (program_name + std::string(ext));
                std::error_code ec;
                if (!std::filesystem::exists(candidate, ec) || ec) continue;
                if (std::filesystem::is_directory(candidate, ec)) continue;
                if (is_own_shim_(candidate, entry, home)) continue;
                return candidate;
            }
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return {};
}

// Say so -- but only where a person is watching.
//
// Interactively this is the difference between "my project setup is fine" and
// "I am in the wrong directory". In a pipeline, a Makefile or CI it is noise
// on the one path that is supposed to look exactly like plain PATH resolution,
// so it stays quiet there.
void report_passthrough_(const std::string& program_name,
                         const std::filesystem::path& host) {
    if (!luban::platform::stderr_is_terminal()) return;
    // `warn`, and NOT `info`, for a reason that has nothing to do with
    // severity: `log::info` writes to STDOUT (log.cppm), so it would land in
    // the piped output of the command being passed through --
    // `node --version | grep` would read this line as node's answer. `warn`
    // writes to stderr, which is the stream the guard above tests.
    log::warn("{}: no version in subos '{}'; running {}",
              program_name, Config::subos_scope().name, host.string());
}

// Windows has no exec: the program is created directly and waited for, its
// exit code returned. Never through cmd.exe -- there `&` in an argument ran
// the rest as a command and `"`, `%` and `^` were rewritten. A command script
// (.bat, .cmd) can only be run by cmd.exe, so an argument that interpreter
// would read as syntax is refused with its reason rather than escaped: `%`
// has no escape on a command line.
std::optional<int> confined_(const std::vector<std::string>& args, std::string_view shown);

bool has_windows_suffix_(const std::filesystem::path& program) {
    auto ext = program.extension().string();
    for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return ext == ".exe" || ext == ".bat" || ext == ".cmd" || ext == ".com";
}

int run_windows_(std::vector<std::string> args) {
    if (auto confined = confined_(args, args.front())) return *confined;
    // A file without a suffix beside one with it (a payload's POSIX script
    // `bin/gcc` next to `bin/gcc.exe`) is not what Windows runs: cmd.exe
    // used to pick the suffixed one, so the program is the same here. A name
    // may hold a dot (`ld.mold`), so only an executable suffix counts as one.
    if (const std::filesystem::path program(args.front()); !has_windows_suffix_(program)) {
        for (const auto ext : executable_extensions_()) {
            if (ext.empty()) continue;
            std::error_code ec;
            if (auto withExt = program.string() + std::string(ext); std::filesystem::is_regular_file(withExt, ec)) {
                args.front() = withExt;
                break;
            }
        }
    }
    return luban::platform::run_argv(args);   // a script's arguments are held to cmd's rule there
}

// The shim becomes the program it routes to, keeping its process (POSIX). An image cannot replace
// itself with another program: it asks the entry to (`handed_to_the_entry_'), or it runs the program bound to itself, passes a request to end on to
// it, and ends as it ended (luban.platform become, mcpplibs.os exec). Run as a plain child, the
// program was in a process group of its own and outlived a TERM to the shim: `timeout 5 nvim ...`
// left nvim holding its caller's pipe (SHIM-TERM-PASSED). An environment that declares isolation starts its program through the light environment's kit,
// or not at all (XT-22); inside one, no second layer (ENV-LAYER-ONLY). nullopt: start it as it is.
std::optional<int> confined_(const std::vector<std::string>& args, std::string_view shown) {
    if (!gIsolation_) return std::nullopt;
    const auto& taken = *gIsolation_;
    if (!taken) {
        log::error("xlings: {} does not start: its scope's isolation could not be read ({})", shown, taken.error());
        log::error("  hint: xlings install   (in the scope, to take its declaration again)");
        return 1;
    }
    if (!*taken) return std::nullopt;
    auto env = luban::platform::environment();
    if (luban::subos::kit::inside(env)) return std::nullopt;
    // What starts confined receives its streams alone and is started from here, by the entry's own process,
    // where the caller's signals arrive: an entry that waits for a request runs the image itself.
    if (xlings::entry::exec::request_handoff({})) return 0;
    const luban::subos::HomeView home{Config::paths().homeDir};
    const auto caps = luban::subos::caps::probe(home, luban::subos::Ports{});
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    auto prepared = luban::subos::kit::prepare(**taken, home, caps, args, cwd.generic_string(), std::move(env));
    if (!prepared) {
        const auto& unmet = prepared.error().missing.front();
        std::vector<diag::Action> actions{{"see what this machine can enforce", "xlings self doctor --isolation"}};
        constexpr std::string_view repair = "xlings self doctor --isolation --fix";
        if (unmet.fix.starts_with(repair)) actions.push_back({"set this machine up for it, once", std::string(repair)});
        diag::emit({
            .level   = diag::Level::Error,
            .code    = "env.isolation_unavailable",
            .summary = std::format("{} does not start: its scope declares an isolation nothing here can hold ({}{})",
                                   shown, unmet.reason, unmet.fix.empty() ? std::string() : "; " + unmet.fix),
            .actions = std::move(actions),
        });
        return 1;
    }
    log::debug("{} starts confined in {}", shown, (*taken)->name);
    auto rc = luban::subos::kit::run(*prepared);
    if (!rc) {
        log::error("xlings: {} could not be started confined: {}", shown, rc.error());
        return 1;
    }
    return *rc;
}

// Asks the entry that started this image to replace itself with the program (xlings.entry.exec): the program so
// has the caller's process and every descriptor of it. False where no entry waits for a request.
bool handed_to_the_entry_(const std::vector<std::string>& args) {
    if (xlings::entry::exec::handoff().empty()) return false;
    mcpplibs::os::process::spawn_options o;
    luban::platform_impl::with_live_environment(o);
    xlings::entry::exec::Request request{.cwd = {}, .argv = args, .env = {}};
    for (auto& [name, value] : o.env)
        if (value) request.env.emplace_back(std::move(name), std::move(*value));
    return xlings::entry::exec::request_handoff(request);
}

int become_or_run_(const std::vector<std::string>& args, std::string_view shown, int failed) {
    if (auto confined = confined_(args, shown)) return *confined;
    if (handed_to_the_entry_(args)) return 0;
    leave_given_directories();
    (void)luban::platform::become(args);
    // Returned: the exec failed.
    log::error("xlings: failed to exec '{}'", shown);
    return failed;
}

// A program of this system, started in the shim's place: the shim becomes it where the system has exec.
int start_(std::vector<std::string> args, std::string_view shown, int failed) {
    return luban::platform::on_posix() ? become_or_run_(args, shown, failed) : run_windows_(std::move(args));
}

int exec_host_program_(const std::filesystem::path& host,
                       int argc, char* argv[]) {
    gIsolation_.reset();   // the host's program, not the scope's
    auto hostStr = host.string();
    std::vector<std::string> args{hostStr};
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    return start_(std::move(args), hostStr, 127);
}

// ── `ldd` answers in the file's world, not this subos's ──────────────
//
// `ldd` is the one registered program whose answer belongs to its ARGUMENT
// rather than to the subos it was dispatched from. Every ldd -- ours and the
// host's -- picks a loader from its own `RTLDLIST` and runs the target through
// it. For a file built against a different glibc that is simply the wrong
// loader, and the result is not an error message, it is a WRONG ANSWER:
//
//   * on a host whose binaries use DT_RELR, the subos loader rejects every one
//     of them with "DT_RELR without GLIBC_ABI_DT_RELR dependency" (#608);
//   * on a host whose binaries do not, measured here, it reports every host
//     library as `not found` -- and exits 0, so `set -e` and `pipefail` both
//     miss it, and a script that bundles `ldd` output ships an empty bundle.
//
// The file already carries the answer. `PT_INTERP` is the loader it was linked
// for, frozen at build time, and running it with LD_TRACE_LOADED_OBJECTS=1 is
// exactly what every `ldd` script does once it has chosen one. So: use the
// file's own answer when the file has one.
//
// Note what this is NOT: a "host vs ours" dispatcher. There is no such branch.
// Adding one would make the loader question have two answerers again (and add
// a dependency on the host having an `ldd` at all). Deleting the substitution
// leaves one answerer -- the file.
//
// Falls through to the packaged `ldd` for exactly the inputs where the file has
// no answer: no argument, options only, not an ELF, or no PT_INTERP (a static
// executable or a shared library). Those are the cases the script handles
// correctly today, including its `not a dynamic executable` message.
//
// Verified byte-for-byte on a real home: for a host binary the output matches
// `/usr/bin/ldd`, and for a store binary it matches what the packaged `ldd`
// produced before this existed.
struct LddDelegation {
    std::filesystem::path interpreter;
    // The one file argument, as it was spelled on the command line. Carried
    // rather than re-found at the call site: two copies of "which argument is
    // the file" is the shape this whole change removes, and they would agree
    // only for as long as nobody edited one of them.
    std::string target;
    // Name/value pairs to export before exec'ing it. `ldd`'s own flags are
    // loader environment variables and nothing else -- the packaged script
    // translates them exactly this way, which is why doing it here is not a
    // reimplementation of ldd but the same three-line table.
    std::vector<std::pair<std::string, std::string>> env;
};

std::optional<LddDelegation> ldd_delegation_(int argc, char* argv[]) {
    std::string target;
    bool warn = false, bindNow = false, unused = false, verbose = false;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a.empty()) continue;
        if (a.front() == '-') {
            // glibc's ldd, verbatim:
            //   -d/--data-relocs      warn=yes
            //   -r/--function-relocs  warn=yes bind_now=yes
            //   -u/--unused           unused=yes
            //   -v/--verbose          verbose=yes
            if (a == "-d" || a == "--data-relocs")          { warn = true; }
            else if (a == "-r" || a == "--function-relocs") { warn = true; bindNow = true; }
            else if (a == "-u" || a == "--unused")          { unused = true; }
            else if (a == "-v" || a == "--verbose")         { verbose = true; }
            else {
                // --version, --help, `--`, anything unknown: the packaged
                // script owns those, including the usage error. Passing an
                // option we do not understand to the loader would make it the
                // name of the program to trace -- measured: `ldd -r f` became
                // "-r: cannot open shared object file".
                return std::nullopt;
            }
            continue;
        }
        // Several files is a legitimate ldd invocation and not one we can
        // serve with a single exec. Hand it back whole.
        if (!target.empty()) return std::nullopt;
        target = std::string(a);
    }
    if (target.empty()) return std::nullopt;

    std::error_code ec;
    if (!std::filesystem::is_regular_file(target, ec) || ec) return std::nullopt;
    auto info = luban::okelf::read(target);
    if (!info || info->interpreter.empty()) return std::nullopt;

    // The interpreter has to be runnable, or delegating would turn a working
    // report into an exec failure. A payload whose PT_INTERP names a loader
    // that is gone is a real state this home can be in.
    std::filesystem::path interp(info->interpreter);
    if (!std::filesystem::is_regular_file(interp, ec) || ec) return std::nullopt;

    LddDelegation d{ .interpreter = std::move(interp),
                     .target      = std::move(target) };
    d.env.emplace_back("LD_TRACE_LOADED_OBJECTS", "1");
    if (warn)    d.env.emplace_back("LD_WARN", "yes");
    if (bindNow) d.env.emplace_back("LD_BIND_NOW", "yes");
    if (verbose) d.env.emplace_back("LD_VERBOSE", "yes");
    if (unused) {
        const char* existing = std::getenv("LD_DEBUG");
        std::string value = (existing != nullptr && *existing != '\0')
            ? std::string(existing) + ",unused" : std::string("unused");
        d.env.emplace_back("LD_DEBUG", std::move(value));
    }
    return d;
}

// The payload root a registration's path is beneath: `.../data/xpkgs/<package>/<version>`.
std::filesystem::path payload_root_of_(const std::filesystem::path& path) {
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

// A program's `file` beneath its payload root, `${arch}` the kernel's (design 2026-12-11 §7.2);
// empty when it names none (the registered program is its file).
std::filesystem::path program_file_(const VData& vdata, const std::string& xlings_home) {
    if (vdata.file.empty()) return {};
    auto relative = vdata.file;
    const auto host = runner::host_format();
    const auto arch = host.substr(host.find('-') + 1);
    for (auto at = relative.find("${arch}"); at != std::string::npos; at = relative.find("${arch}", at + arch.size()))
        relative.replace(at, 7, arch);
    return payload_root_of_(expand_path(vdata.path, xlings_home)) / relative;
}

std::expected<std::vector<std::string>, CannotStart> start_words(
    const std::string& program, const std::string& version, const VData& data, const std::function<const VersionDB&()>& db,
    const Workspace& active, const std::map<std::string, std::string>& runners, const std::string& xlings_home) {
    namespace fs = std::filesystem;
    if (!data.alias.empty()) return std::vector<std::string>{};
    const auto payload_file = [&] {
        auto file = program_file_(data, xlings_home);
        return file.empty() ? resolve_executable(program, data.path, xlings_home) : file;
    };
    const auto missing = [&](const fs::path& file) {
        return CannotStart{std::format("{} {}'s file is not in its payload: {}", program, version, file.string()),
                           std::format("xlings install {}@{} --reconfig", program, strip_namespace(version))};
    };
    if (runner::native(data.format, runners)) {
        auto file = payload_file();
        if (file.empty()) return std::unexpected(missing(expand_path(data.path, xlings_home)));
        return std::vector{file.string()};
    }
    // An ok program the entry's libokrun runs, as its shim record would have it: started through
    // the entry's okrun role, which every loader entry has. Measured: before this, the first start
    // after an install (no record yet) refused with "xim:okrun is not installed".
    if (data.format == "ok" && runner::entry_runs_ok(runners, data.runner, xself::entry_okrun())) {
        const auto entry = xself::xlings_binary_in_home(xlings_home);
        const auto file = program_file_(data, xlings_home);
        if (xself::entry_supports_loader(entry) && !file.empty() && fs::exists(file)) {
            log::debug("runner for {} (ok): the entry's okrun ({})", program, entry.string());
            return runner::command_line(runner::entry_okrun_command(), entry.string(), file.string(), program);
        }
    }
    const auto chosen = runner::resolve(db(), active, runners, data.format, data.runner);
    if (!chosen)
        return std::unexpected(CannotStart{std::format("{} {} is a program of format '{}': {}", program, version, data.format, chosen.error().message),
                                           chosen.error().install});
    const auto& choice = **chosen;
    const auto* runnerData = get_vdata(db(), choice.target, choice.versionKey);
    const auto runnerProgram = runnerData ? resolve_executable(choice.command.program, runnerData->path, xlings_home) : fs::path{};
    if (runnerProgram.empty())
        return std::unexpected(CannotStart{std::format("{}'s runner {}@{} has no program '{}'", program, choice.package, choice.version, choice.command.program),
                                           std::format("xlings install {}@{} --reconfig", choice.package, choice.version)});
    const auto file = payload_file();
    if (file.empty() || !fs::exists(file)) return std::unexpected(missing(file));
    log::debug("runner for {} ({}): {}@{}, {}", program, data.format, choice.package, choice.version, choice.why);
    return runner::command_line(choice.command, runnerProgram.string(), file.string(), program);
}

// A program of `vdata.format`, started by its runner.
int run_through_runner_(const std::string& program_name, const std::string& version, const VData& vdata,
                        const Workspace& workspace, const std::map<std::string, std::string>& table,
                        const std::string& xlings_home, const std::string& active_subos_dir, int argc, char* argv[], int depth) {
    std::optional<VersionDB> db;
    auto args = start_words(program_name, version, vdata, [&]() -> const VersionDB& { return db ? *db : db.emplace(Config::versions()); },
                            workspace, table, xlings_home);
    if (!args) {
        log::error("xlings: {}", args.error().message);
        if (!args.error().install.empty()) log::error("  hint: {}", args.error().install);
        return 1;
    }
    // What its package states for it (`envs`), which its runner passes on. Its own directory is not put into PATH: what
    // lies there is a program of this format, which nothing on this system starts by its name.
    if (auto vanishing = setup_envs(vdata, "", xlings_home, active_subos_dir)) {
        report_vanishing_reference_(program_name, *vanishing);
        return 1;
    }
    const auto shown = Config::display_path(args->front());
    for (int i = 1; i < argc; ++i) args->emplace_back(argv[i]);
    xlings::utils::set_env("XLINGS_SHIM_DEPTH", std::to_string(depth + 1));
    // An image asks the entry that started it to start the runner; where no entry waits for that, it is a program as any.
    return xlings::entry::exec::handoff().empty() ? start_(std::move(*args), shown, 1) : become_or_run_(*args, shown, 1);
}

int shim_dispatch(const std::string& program_name, int argc, char* argv[]) {
    // Recursion guard: detect infinite shim re-invocation
    constexpr int MAX_SHIM_DEPTH = 8;
    constexpr int FALLBACK_DEPTH = MAX_SHIM_DEPTH + 2;
    auto depth_str = xlings::utils::env_cstr("XLINGS_SHIM_DEPTH");
    int depth = depth_str ? std::atoi(depth_str) : 0;
    if (depth >= FALLBACK_DEPTH) {
        log::error("xlings: shim recursion detected for '{}' (depth={})", program_name, depth);
        log::error("  hint: the real '{}' binary may not be installed", program_name);
        return 1;
    }

    log::debug("shim dispatch: program={}, depth={}", program_name, depth);

    auto& cfg = Config::paths();
    auto xlings_home = cfg.homeDir.string();
    // The one resolution point that is correct in all three selection modes
    // (project subos > XLINGS_ACTIVE_SUBOS > the home's activeSubos field).
    auto active_subos_dir = Config::xvm_artifact_subos_dir().string();

    // ── The dispatch view: cache first, full resolution on any miss ────
    //
    // Every input file the view was resolved from is stamped ONCE, here,
    // and the same stats serve the load check and the store stamp: a view's
    // content and its stamp must come from the same instant, or a stale
    // view could wear a fresh stamp. Every load failure is a miss, and a
    // miss resolves the slow way -- it can never produce a different
    // answer. Absent inputs use INT64_MIN, which both round-trips through
    // the cache file (as the "absent" mark) and sorts as "the least fresh
    // possible" in the store-suppression check below.
    std::map<std::string, xvm::ShimViewStat> viewFingerprint;
    auto addFingerprint = [&viewFingerprint](const std::filesystem::path& p) {
        viewFingerprint[p.string()] =
            xvm::shim_view_stat(p).value_or(xvm::ShimViewStat{
                0, std::numeric_limits<std::int64_t>::min()});
    };
    // EVERY file the workspace and versions answer can be read from, at
    // every layer the merge consults. The workspace alone has three stores:
    // the global subos file (the base layer), `workspace_config_path()` --
    // Config's one answer for the file THIS scope reads and writes, which
    // in project scope is the project state file or the project subos file,
    // NOT the global one (a use that switched a project's node used to be
    // invisible to a fingerprint that only named the subos file) -- and the
    // project manifest, whose `workspace` is the intent layer. The project
    // state file also carries project-scope versions, so find_vinfo's
    // project half is stamped by the same entry.
    addFingerprint(cfg.homeDir / ".xlings.json");
    addFingerprint(xlings::versions_db_path(cfg.homeDir));
    addFingerprint(state::place_of_home(cfg.homeDir).records);
    addFingerprint(Config::global_subos_dir() / ".xlings.json");
    addFingerprint(state::selection_file(Config::global_subos_dir()));
    addFingerprint(Config::workspace_config_path());
    // Every layer of the scope, its declaration too: a base the project names, an environment's
    // xlings.toml (view::chain).
    for (const auto& file : Config::scope_files()) addFingerprint(file);
    std::string viewCtx;
    if (Config::has_project_config() && !Config::project_dir().empty()) {
        addFingerprint(Config::project_manifest_path());
        addFingerprint(Config::project_state_path());
        // The context tag keeps projects out of each other's cache: two
        // projects sharing the global subos resolve different workspaces
        // against the same subos file, so the file identities alone cannot
        // tell their views apart -- the project it was resolved for has to
        // be part of the cache key. FNV-1a rather than std::hash: the tag
        // is part of a PERSISTENT file name, and std::hash makes no
        // stability promise across standard-library versions (a new
        // libstdc++ would silently invalidate every cache file). A
        // collision only evicts the other project's entry -- the
        // fingerprint still guards correctness.
        std::uint64_t fnv = 1469598103934665603ull;
        for (char c : Config::project_dir().string()) {
            fnv ^= static_cast<unsigned char>(c);
            fnv *= 1099511628211ull;
        }
        viewCtx = std::format("{:08x}",
                              static_cast<std::uint32_t>(fnv & 0xffffffffu));
    }

    // A project whose xlings.toml cannot be used runs nothing in its place: not the home's
    // version, and never a program its [policy] would have confined (XT-23, XT-24).
    if (const auto& failure = Config::project_declaration_failure(); !failure.message.empty()) {
        diag::emit(view::unreadable(failure,
            std::format("this project's xlings.toml cannot be used, so {} does not run here", program_name),
            Config::display_path(Config::project_declaration()),
            {{ "outside this project", "cd " + Config::project_dir().parent_path().string() }}));
        return view::refusal_exit_code(failure);
    }
    // The same for the environment's xlings.toml this scope reads (XT-3): the one the shell is in,
    // or the project's base.
    if (const auto broken = Config::environment_declaration_error()) {
        diag::emit(view::unreadable(broken->failure,
            std::format("this SubOS's xlings.toml cannot be used, so {} does not run here", program_name),
            Config::display_path(broken->file)));
        return view::refusal_exit_code(broken->failure);
    }

    std::optional<xvm::ShimView> view = xvm::load_shim_view(
        active_subos_dir, viewCtx, program_name, viewFingerprint);

    xvm::Workspace workspace;
    xvm::WorkspaceInstalled installed;
    xvm::VersionDB db;
    if (view) {
        workspace = std::move(view->workspace);
        installed = std::move(view->installed);
        db = std::move(view->slice);
    } else {
        // Get effective workspace (project > subos > global)
        workspace = Config::effective_workspace();
        installed = Config::workspace_installed();
        // This dispatch needs ONE target's entry, not the whole merged
        // database: match_version, get_vdata and the diagnostics below are
        // all target-scoped, and find_vinfo applies the same
        // project-over-global overlay merged_versions would, for this
        // target alone.
        if (auto info = Config::find_vinfo(program_name)) {
            db[program_name] = std::move(*info);
        }
    }

    // Look up active version for this program
    auto version = get_active_version(workspace, program_name);
    // A user's view in a system (its own ~/.xlings over the system's home)
    // that has made nothing of its own active for this name runs the system
    // default's (design 2026-10-20 §4.2: project > user view > system;
    // WuXian §13.3, H25) -- a view that only inherits is not "not installed".
    std::optional<std::filesystem::path> below;
    if (version.empty() && !installed.contains(program_name)) {
        if (!cfg.systemLayer.empty()) below = cfg.systemLayer;
        else if (auto layer = home::system_layer(); layer) {
            std::error_code same;
            if (!std::filesystem::equivalent(*layer, cfg.homeDir, same)) below = *layer;
        }
    }
    if (below) {
        // The system's default is the system's own subos (its instance
        // name), else the one this view stands in, else the home's default.
        std::vector<std::string> scopes;
        for (auto name : {Config::system_instance(), Config::subos_scope().name, std::string("default")})
            if (!name.empty() && std::ranges::find(scopes, name) == scopes.end()) scopes.push_back(std::move(name));
        for (const auto& scope : scopes) {
            if (scope.empty()) continue;
            auto system = home::layers::read_snapshot(*below, scope);
            if (!system) {
                log::debug("shim: the system default ({}) could not be read: {}", scope, system.error());
                continue;
            }
            if (auto inherited = get_active_version(system->workspace.active, program_name); !inherited.empty()) {
                version = std::move(inherited);
                if (auto info = system->versions.find(program_name); info != system->versions.end())
                    db[program_name] = info->second;
                log::debug("shim: {} from the system default ({}, {}): {}", program_name, below->string(), scope, version);
                break;
            }
        }
    }
    if (version.empty()) {
        // Tri-state diagnostic, scoped to the CURRENT subos's installed[]
        // (NOT the global versions DB — pre-0.4.19 the "available" list
        // showed every version every subos had ever installed, which was
        // misleading from inside a fresh / pruned subos):
        //
        //   * installed[] empty + global DB empty       → never installed
        //   * installed[] empty + global DB has entries → installed in
        //     another subos, current subos has no view of it (suggest
        //     `xlings install` — payload is shared, but this subos
        //     needs to opt in)
        //   * installed[] non-empty                     → some versions
        //     are opted-in but no active pointer; list THOSE versions
        //     and tell the user to `xlings use` one of them
        const auto& subos_installed = installed;
        std::vector<std::string> here;
        if (auto it = subos_installed.find(program_name); it != subos_installed.end()) {
            here = it->second;
        }

        if (here.empty()) {
            // A closed environment takes nothing from the shell's: a name the home has and this environment does
            // not declare is told with the two ways to declare it (design 2026-12-15 D121).
            if (Config::has_project_config() && Config::project_base().kind == view::Base::Kind::None) {
                auto elsewhere = get_all_versions(db, program_name);
                if (!elsewhere.empty()) {
                    version_order::sort_desc(elsewhere);
                    std::string coordinate = program_name;
                    if (auto owner = recorded_owner(db, program_name, elsewhere.front())) {
                        coordinate = owner->canonical().substr(0, owner->canonical().rfind('@'));
                        if (coordinate.starts_with("xim:")) coordinate.erase(0, 4);   // the default index is not spelled
                    }
                    diag::emit({
                        .code    = "scope.not_in_subos",
                        .summary = std::format("{} is not declared by this SubOS, and it takes nothing from the shell's", program_name),
                        .source  = Config::display_path(Config::project_manifest_path()),
                        .facts   = { diag::candidates("found in the home", elsewhere, 2) },
                        .actions = { { "declare it in this SubOS", std::format("xlings install {}", coordinate) },
                                     { "or in the shell's home SubOS", std::format("xlings install -g {}", coordinate) } },
                    });
                    return 1;
                }
            }
            // Nothing in this scope claims this name -- not active, not even
            // opted into `installed[]`. So the file on PATH is here for some
            // OTHER scope's sake: a project declared it, and a project's own
            // bin is never on PATH, so its command names have to live in the
            // directory that is.
            //
            // That file must not change what happens outside the project.
            // Hand the name back to PATH: run whatever would have run if
            // xlings had never put a file there.
            //
            // ONLY in this branch. The other two -- `installed[]` has the
            // name but nothing is active, or a version is pinned and not
            // installed -- are CLAIMS this scope makes and cannot satisfy,
            // and running the host's copy instead would be the silent
            // substitution pyenv still ships (a pinned-but-missing version
            // whose command exists on the system runs the system one and
            // prints nothing). A claim we cannot meet is an error.
            //
            // And only for a shim PATH found, not one the caller named by
            // path -- see invoked_as_routing_entry_.
            if (invoked_as_routing_entry_(argc > 0 ? argv[0] : nullptr,
                                          cfg.homeDir)) {
              if (auto host = find_host_passthrough_(program_name, xlings_home);
                  !host.empty()) {
                report_passthrough_(program_name, host);
                xlings::utils::set_env("XLINGS_SHIM_DEPTH",
                                           std::to_string(depth + 1));
                return exec_host_program_(host, argc, argv);
              }
            }

            // Same state, same wording, same code as `xlings use` reports --
            // the shim used to say "xlings: '{}' is not installed in current
            // subos" while `use` said "in this subos ({})", so the two halves
            // of one product described one condition differently.
            // Which project, if any, is the reason this name is on PATH at
            // all. Without it the remedy was `xlings install <name>` for a
            // package the user never asked for -- and one that need not even
            // be a valid package name.
            std::vector<std::string> providers;
            for (const auto& contribution : xself::project_contributions()) {
                if (!contribution.readable) continue;
                if (std::ranges::find(contribution.commands,
                                      xvm::shim_filename(program_name))
                    == contribution.commands.end()) {
                    continue;
                }
                providers.push_back(contribution.root.string());
            }

            const auto origin = Config::version_origin(program_name);
            // The package to offer, when a record proves one. Dispatch has no
            // index loaded and must not guess a package name from a program
            // name; see xvm::recorded_owner.
            auto elsewhere = get_all_versions(db, program_name);
            std::string installCoordinate;
            if (!elsewhere.empty()) {
                auto newest = elsewhere;
                version_order::sort_desc(newest);
                if (auto owner = recorded_owner(db, program_name,
                                                newest.front())) {
                    installCoordinate = owner->canonical();
                }
            }
            diag::emit(not_in_subos({
                .target             = program_name,
                .subos              = Config::subos_scope().name,
                .versionsElsewhere  = std::move(elsewhere),
                .providedByProjects = std::move(providers),
                .source             = origin.source,
                .fromProject        = origin.fromDeclaration,
                .declarer           = origin.declarer,
                .installCoordinate  = std::move(installCoordinate),
            }));
        } else {
            // Genuinely different state: opted into this subos, but nothing is
            // pointed at. Different code, because the way out is different.
            diag::Diagnostic d {
                .code    = "xvm.no_active_version",
                .summary = std::format(
                    "{} is installed in this subos, but no version is active",
                    program_name),
                .facts   = { diag::candidates("installed here", here, 6) },
            };
            auto newest = here;
            version_order::sort_desc(newest);
            d.actions.push_back({ "pick one",
                std::format("xlings use {} {}", program_name, newest.front()) });
            diag::emit(d);
        }
        return 1;
    }

    // Resolve version (fuzzy match)
    auto resolved_version = match_version(db, program_name, version);
    // A version the project declares is the project's only once it is installed there: a payload
    // another scope registered is not this scope's (#765, XT-15).
    if (!resolved_version.empty() && Config::declared_version(program_name)) {
        const auto it = installed.find(program_name);
        if (it == installed.end() || std::ranges::find(it->second, resolved_version) == it->second.end())
            resolved_version.clear();
    }
    if (resolved_version.empty()) {
        // The user did not type this version. Something pinned it -- most
        // often a project `.xlings.json` -- and before `version_source` there
        // was no way for them to find out which file, because this layer only
        // ever saw the merged answer.
        //
        // The old form printed the bare failure plus every version in
        // std::map order and no way out at all: measured on a real home, one
        // 877-character line of 94 versions with `0.0.100` ahead of `0.0.24`.
        //
        // WARN when the project manifest is what asked, error otherwise.
        //
        // The command did fail either way -- nothing ran, and the exit code
        // below stays non-zero so a script still sees that. But a project that
        // simply has not been set up yet is one documented command away from
        // working, and xlings knows which command; red bold "[error]" for
        // "your project needs installing" reads as a fault in the tool.
        //
        // The gate is which LAYER pinned it, not whether a project config
        // exists -- a project can sit in a directory whose pin for THIS
        // program came from the global subos file, and there `xlings install`
        // would install the project's other packages and exit 0 having left
        // this exactly as broken as it was.
        const auto origin = Config::version_origin(program_name);
        // The home may hold the very version, for another SubOS: "not installed" beside a list that names it
        // reads as a defect. What is missing is this scope's own taking of it, which downloads nothing.
        const bool inTheHome = !match_version(db, program_name, version).empty();
        diag::Diagnostic d {
            .level   = origin.fromDeclaration ? diag::Level::Warn
                                                  : diag::Level::Error,
            .code    = "xvm.pinned_version_missing",
            .summary = origin.fromDeclaration
                ? std::format("{}@{} is the version {} asks for, and {}",
                              program_name, version, origin.declarer,
                              inTheHome ? "it is not set up there yet, though the home has it"
                                        : "it is not installed yet")
                : std::format("{}@{} is selected here, and no such version "
                              "is installed", program_name, version),
            .source  = origin.source,
        };
        auto all = get_all_versions(db, program_name);
        if (!all.empty()) {
            // Two, not five. The point of this row is "you do have some of
            // these" -- the reader is going to run the action, not shop the
            // list, and a long row pushes the action off the screen.
            d.facts.push_back(diag::candidates(
                "installed", all, 2,
                std::format("xlings list {}", program_name)));
        }
        if (origin.fromDeclaration) {
            // `xlings install` with no arguments reads the project manifest
            // and installs everything it declares. Naming the coordinate by
            // hand instead would make the user do what the project file
            // already says, and get it wrong when there is more than one
            // declared dependency.
            d.actions.push_back({ origin.declarer == "this project" ? "set this project up" : "set this SubOS up",
                                  "xlings install" });
        } else {
            // `program_name` is a PROGRAM. When some version of it is
            // recorded here, the record names the package that provides it,
            // and the pinned version of THAT package is the install. With no
            // record at all there is nothing to prove the package's name, so
            // the search goes first -- it always runs -- and the plain
            // install is offered for the common case where the two coincide.
            std::string owned;
            for (const auto& v : all) {
                if (auto owner = recorded_owner(db, program_name, v)) {
                    owned = std::format("{}{}@{}",
                        owner->ns.empty() ? std::string{} : owner->ns + ":",
                        owner->package, version);
                    break;
                }
            }
            if (!owned.empty()) {
                d.actions.push_back({ "install the pinned one",
                    std::format("xlings install {}", owned) });
            } else {
                d.actions.push_back({ "find the package that provides it",
                    std::format("xlings search {}", program_name) });
                d.actions.push_back({ "if the package shares the name",
                    std::format("xlings install {}@{}", program_name, version) });
            }
            if (!d.source.empty()) {
                // Deliberately does NOT repeat the source string: it is
                // already on the `from` row two lines up, and an action row
                // that restates its own context is how these blocks get long
                // enough that nobody finishes reading them.
                d.facts.push_back({ "to change the pin", "edit the file above" });
            }
        }
        diag::emit(d);
        return 1;
    }

    log::debug("resolved version: {} -> {}", version, resolved_version);

    auto vdata = get_vdata(db, program_name, resolved_version);
    if (!vdata) {
        log::error("xlings: no path info for {} {}", program_name, resolved_version);
        return 1;
    }
    // Recorded by another home: this home's own copy of the same payload, or
    // an error that says whose path it was (below), never a dead path.
    const auto otherHome = recorded_by_other_home_(*vdata, xlings_home);
    if (otherHome.rebased) vdata = &*otherHome.rebased;

    // Full resolution succeeded under the stats stamped above: hand the
    // next dispatch of this program the answer. Stored under those SAME
    // stats, so an input that changes later reads as a mismatch -- never
    // as a fresh stamp on stale content. Cache hits skip this: their
    // content came from the cache, not from a resolution worth re-storing.
    //
    // NOT stored when any input was written in the last two seconds. A
    // fingerprint of size+mtime can be fooled by an equal-length rewrite
    // landing in the same timestamp tick (1-2s on FAT/exFAT/some network
    // mounts; `xlings use node 20.19.0` → `use node 22.17.1` is exactly an
    // equal-length rewrite). Suppressing the store for 2s after any input
    // write closes that window completely: a stale hit would need a
    // rewrite AFTER the store whose mtime equals the stored one, but the
    // store only happens ≥2s after the previous write, and the rewrite's
    // mtime is ≥ its own time -- strictly newer than anything the store
    // could have recorded. A suppressed store costs the next dispatch one
    // full resolution; nothing else.
    if (!view) {
        // "Not stored when any input was written in the last two seconds."
        // Absent inputs (the {0,-1} sentinel) are SKIPPED here, not
        // treated as ancient: with a negative file_clock their sentinel
        // mtime would make now-mtime a huge NEGATIVE number, which reads
        // as "written in the future" and would suppress every store
        // forever -- measured, the first version of this guard never
        // stored anything.
        const auto nowTicks =
            std::chrono::file_clock::now().time_since_epoch().count();
        const auto freshWindow = std::chrono::duration_cast<
            std::chrono::file_clock::duration>(std::chrono::seconds(2))
                                     .count();
        bool freshlyWritten = false;
        for (const auto& [file, stat] : viewFingerprint) {
            if (stat.mtime == std::numeric_limits<std::int64_t>::min()) {
                continue;  // absent input: nothing was written
            }
            if (nowTicks - stat.mtime < freshWindow) {
                freshlyWritten = true;
                break;
            }
        }
        if (freshlyWritten) {
            log::debug("shim view: inputs freshly written; not storing {}",
                       program_name);
        } else {
            xvm::ShimView fresh;
            fresh.workspace = workspace;
            fresh.installed = installed;
            fresh.slice = db;
            xvm::store_shim_view(active_subos_dir, viewCtx, program_name,
                                 viewFingerprint, fresh);
        }
    }

    // Each target (including binding targets) has its own workspace version
    // and vdata, so use program_name directly for execution.
    std::string exec_name = program_name;

    if (!vdata->alias.empty()) {
        // Env alias fallback: prepend bindir to PATH, run alias via system
        auto expanded_path = expand_path(vdata->path, xlings_home);
        auto bin_path = (std::filesystem::path(expanded_path) / "bin").string();
        auto existing_path = utils::get_env_or_default("PATH");
        auto cfg_bin = Config::paths().binDir.string();

        std::string new_path;
        if (!expanded_path.empty() && std::filesystem::exists(expanded_path))
            new_path = expanded_path;
        if (std::filesystem::exists(bin_path)) {
            if (!new_path.empty()) new_path += luban::platform::path_separator();
            new_path += bin_path;
        }
        if (!cfg_bin.empty()) {
            if (!new_path.empty()) new_path += luban::platform::path_separator();
            new_path += cfg_bin;
        }
        if (!existing_path.empty()) {
            if (!new_path.empty()) new_path += luban::platform::path_separator();
            new_path += existing_path;
        }
        xlings::utils::set_env("PATH", new_path);

        // Setup custom envs
        if (auto vanishing =
                setup_envs(*vdata, "", xlings_home, active_subos_dir)) {
            report_vanishing_reference_(program_name, *vanishing);
            return 1;
        }

        // COMPAT: an alias written before the placeholder existed carries the
        // absolute path of whatever subos was active at install time. Re-point
        // it at the subos THIS process resolves to -- project, env and global
        // selection all land on xvm_artifact_subos_dir(). A record written by
        // a current xlings has no such path, so this is a no-op for it.
        //
        // Kept for records written before the placeholder existed. New
        // records carry `${XLINGS_SUBOS}` and have no path here to rewrite.
        std::string alias_cmd = normalize_subos_paths(
            vdata->alias[0], xlings_home, active_subos_dir);

        // The record stored a marker rather than one subos's answer, and this
        // is the only layer that knows which subos this process resolved to
        // -- which is exactly why the answer was not in the database.
        alias_cmd = expand_subos_placeholder(alias_cmd, active_subos_dir);
        const auto root_alias = root_compiler_alias(alias_cmd, *vdata, active_subos_dir);
        if (!root_alias) { log::error("xlings: {}", root_alias.error()); return 1; }
        alias_cmd = *root_alias;

        // Refuse rather than hand a vanishing reference to the shell.
        //
        // This is the guard the 0.4.51 incident needed: that client predated
        // the marker, passed it through, and `sh` turned `--sysroot=<marker>`
        // into `--sysroot=` -- a valid flag meaning "use the host root". Every
        // build in the home silently stopped being self-contained and the
        // first visible symptom was a missing crt1.o three layers down.
        //
        // Checked AFTER setup_envs, so a variable the alias legitimately
        // defers to (`${XLINGS_SUBOS_LIB}`) has already been exported and does
        // not trip this.
        if (auto vanishing = vanishing_xlings_reference(alias_cmd)) {
            report_vanishing_reference_(program_name, *vanishing);
            return 1;
        }

        if (depth >= MAX_SHIM_DEPTH) {
            // Fallback: resolve alias command to full path to break recursion
            auto expanded_pkg = expand_path(vdata->path, xlings_home);
            log::debug("shim alias fallback (depth={}): program={}, alias='{}'", depth, program_name, alias_cmd);
            log::debug("  package path: {}", expanded_pkg);
            log::debug("  PATH: {}", utils::get_env_or_default("PATH"));

            auto first_space = alias_cmd.find(' ');
            std::string alias_prog = (first_space != std::string::npos)
                ? alias_cmd.substr(0, first_space) : alias_cmd;

            auto alias_exe = resolve_executable(alias_prog, vdata->path, xlings_home);
            if (!alias_exe.empty()) {
                std::string alias_rest = (first_space != std::string::npos)
                    ? alias_cmd.substr(first_space) : "";
                alias_cmd = luban::platform::shell_quote(alias_exe.string()) + alias_rest;
                log::debug("  resolved: {} -> {}", alias_prog, alias_exe.string());
            } else if (alias_prog == program_name) {
                log::error("xlings: alias for '{}' references itself but real binary not found", program_name);
                log::error("  path: {}", expanded_pkg);
                return 1;
            }
        }

        xlings::utils::set_env("XLINGS_SHIM_DEPTH", std::to_string(depth + 1));

        // An alias that is plain words naming this payload's own program
        // (gcc's `gcc --sysroot=<dir>`) runs directly: no /bin/sh between
        // the shim and the compiler, so it dispatches in a root that has no
        // shell (design part 2 §2.4 G2, SHIM-NO-SHELL). Anything the shell
        // would interpret -- a variable, a quote, a pipe -- still goes
        // through it, as before.
        if (luban::platform::on_posix()) {
            if (alias_cmd.find_first_of("$`'\"\\|;&<>()*?[]{}~#\n") == std::string::npos) {
                std::vector<std::string> words;
                std::istringstream in(alias_cmd);
                for (std::string w; in >> w;) words.push_back(w);
                if (!words.empty()) {
                    auto exe = resolve_executable(words.front(), vdata->path, xlings_home);
                    if (!exe.empty()) {
                        std::vector<std::string> args{exe.string()};
                        args.insert(args.end(), words.begin() + 1, words.end());
                        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
                        return become_or_run_(args, exe.string(), 127);
                    }
                }
            }
        }

        // An alias that is plain words runs as argv, replacing this process --
        // no shell, which a Luban root may not have (Luban design §A4). Shell
        // syntax in it (the recipe asked for a shell) goes through one.
        if (luban::platform::on_posix()) {
            if (auto words = luban::platform::split_plain_words(alias_cmd)) {
                for (int i = 1; i < argc; ++i) words->emplace_back(argv[i]);
                return become_or_run_(*words, words->front(), 127);
            }
        }
        // Windows: an alias without cmd.exe syntax whose first word is this
        // payload's program runs directly, as on POSIX above. White space
        // separates its words; a backslash is a path's, not an escape.
        if (luban::platform::on_windows()) {
            if (alias_cmd.find_first_of("\"%^&|<>()!\r\n") == std::string::npos) {
                std::vector<std::string> words;
                std::istringstream in(alias_cmd);
                for (std::string w; in >> w;) words.push_back(w);
                if (!words.empty()) {
                    auto exe = resolve_executable(words.front(), vdata->path, xlings_home);
                    if (!exe.empty()) {
                        std::vector<std::string> args{exe.string()};
                        args.insert(args.end(), words.begin() + 1, words.end());
                        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
                        return run_windows_(args);
                    }
                }
            }
        }
        // The alias is a command for the shell (cmd.exe on Windows). The
        // arguments appended to it pass through that shell's parser; on
        // Windows one it would read as syntax is refused, not rewritten.
        std::vector<std::string> appended(argv + 1, argv + argc);
        if (luban::platform::on_windows()) {
            if (auto problem = luban::platform::command_interpreter_problem(appended); !problem.empty()) {
                log::error("xlings: {}; the alias of '{}' runs through cmd.exe", problem, program_name);
                return 126;
            }
        }
        std::string cmd = alias_cmd;
        for (const auto& arg : appended) {
            cmd += " ";
            cmd += luban::platform::shell_quote(arg);
        }
        if (auto confined = confined_({"/bin/sh", "-c", cmd}, program_name)) return *confined;
        return luban::platform::exec(cmd);
    }

    // See `ldd_target_interpreter_`. Placed BEFORE `resolve_executable` on
    // purpose: a payload whose packaged `ldd` script is itself broken (the
    // 2.39 fromsource build ships one whose RTLDLIST assignment was shredded by
    // a path rewrite, so it does not survive `bash -n` -- #522) must still give
    // a correct answer for any file that carries its own loader.
    // `if constexpr`, not `#ifdef`: the body compiles on every target, so it
    // cannot rot on the platforms that do not run it. `exec_host_program_`
    // already owns the one genuinely platform-specific step (execvp where
    // there is one, a quoted command where there is not).
    //
    // ELF and PT_INTERP are a Linux concern; macOS has no `ldd` and Windows
    // has no loader to hand the file to.
    if (luban::platform::on_linux()) {
        if (program_name == "ldd") {
            if (auto d = ldd_delegation_(argc, argv)) {
                for (const auto& [name, value] : d->env) {
                    xlings::utils::set_env(name, value);
                }
                xlings::utils::set_env("XLINGS_SHIM_DEPTH",
                                           std::to_string(depth + 1));
                // Only the file: ldd's own flags became the environment
                // above, and the loader would read any of them left on the
                // command line as the program to trace.
                auto interpStr = d->interpreter.string();
                const char* only[] = { interpStr.c_str(),
                                       d->target.c_str(), nullptr };
                return exec_host_program_(d->interpreter, 2,
                                          const_cast<char**>(only));
            }
        }
    }

    // A program of another format starts through its runner (design 2026-12-11 §7): the runner is
    // chosen from the records and the scope's format table, its command from the runner package's
    // own declaration.
    if (const auto table = Config::runners(); !runner::native(vdata->format, table))
        return run_through_runner_(program_name, resolved_version, *vdata, workspace, table, xlings_home, active_subos_dir, argc, argv, depth);

    auto exe_path = program_file_(*vdata, xlings_home);
    if (exe_path.empty()) exe_path = resolve_executable(exec_name, vdata->path, xlings_home);
    if (exe_path.empty() && !otherHome.home.empty()) {
        log::error("xlings: {} {} is recorded here by another home ({}), and this home does not have it",
                   program_name, resolved_version, otherHome.home.string());
        log::error("  hint: install it in this home: xlings install {}@{}", program_name, resolved_version);
        return 1;
    }
    if (exe_path.empty()) {
        log::error("xlings: executable '{}' not found", exec_name);
        log::error("  path: {}", expand_path(vdata->path, xlings_home));
        log::error("  hint: install with xlings install {}@{}", program_name, resolved_version);
        return 1;
    }

    log::debug("exe path: {}", exe_path.string());

    // Setup environment
    if (auto vanishing = setup_envs(*vdata, exe_path.string(), xlings_home,
                                    active_subos_dir)) {
        report_vanishing_reference_(program_name, *vanishing);
        return 1;
    }

    // The versions this one is bound to come first on the PATH its program starts with (design
    // 2026-12-14, E4): the caller's PATH does not decide them.
    auto path = utils::get_env_or_default("PATH");
    const auto bound = bound_path(Config::paths().homeDir, payload_root_of_(exe_path), Config::bindings());
    for (const auto& dir : bound | std::views::reverse) path = path.empty() ? dir.string() : dir.string() + luban::platform::path_separator() + path;
    if (!bound.empty()) xlings::utils::set_env("PATH", path);

    // Increment shim depth before exec so child processes see it
    xlings::utils::set_env("XLINGS_SHIM_DEPTH", std::to_string(depth + 1));

    std::vector<std::string> args{exe_path.string()};
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    return start_(std::move(args), Config::display_path(exe_path), 1);
}

}
