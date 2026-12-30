module xlings.core.view.envs;

import std;
import xlings.core.utils;
import nlohmann.json;
import luban.platform;
import luban.subos.manifest;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.state.store;
import xlings.core.log;
import xlings.core.view.scope;

namespace xlings::view::envs {

namespace {

fs::path content_file_(const fs::path& subosDir) { return subosDir / ".xlings.json"; }

// Where a provider's payload lives, for `${pkgdir}`.
//
// A binding is `<name>@<version>` and carries no namespace, while the store
// directory is `<ns>-x-<name>` (or a bare `<name>` for the primary index). So
// the bare spelling is tried first and the namespaced ones are found by scan.
// The scan is over the handful of bindings that actually appear in `envs`,
// not over the whole store.
//
// Returning empty is meaningful: expansion then leaves `${pkgdir}` in place
// rather than collapsing the value to a host path, and doctor D3 reports it.
fs::path pkgdir_for_binding_(std::string_view binding) {
    const auto at = binding.find('@');
    if (at == std::string_view::npos) return {};
    const std::string name(binding.substr(0, at));
    const std::string version(binding.substr(at + 1));
    if (name.empty() || version.empty()) return {};

    const auto store = Config::paths().dataDir / "xpkgs";
    std::error_code ec;

    if (auto direct = store / name / version; fs::is_directory(direct, ec))
        return direct;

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
}

luban::subos::manifest::Placeholders placeholders_for_(const fs::path& subosDir) {
    return luban::subos::manifest::Placeholders{
        .subosdir    = subosDir,
        .home        = luban::platform::get_home_dir(),
        .xlings_home = Config::paths().homeDir,
        .pkgdir_of   = pkgdir_for_binding_,
    };
}

// Is this the name of a library that is welded to a particular ld.so?
//
// ld.so and libc.so.6 are two halves of one build and talk to each other over
// GLIBC_PRIVATE. Pairing halves from different builds does not fail to load --
// it segfaults before main, naming nothing.
//
// This list is deliberately just those two, and not the rest of the glibc set.
// The argument for a wider list is that libm and friends come from the same
// build; the argument against is measured. nvidia-gl-host-link has to offer
// the vendor library libpthread/librt/libdl, which since glibc 2.34 are
// compatibility stubs with 27, 13 and 9 defined symbols -- their
// implementations moved into libc.so.6 -- and without them the NVIDIA device
// disappears from EGL enumeration entirely. Flagging those would break a
// working configuration to prevent nothing. libm has real surface (1203
// symbols), but a host binary that picks up a mismatched libm dies with
// "version `GLIBC_2.38' not found" and names the file. Loud and diagnosable
// is not what this guard is for; it is for the failure that names nothing.
bool is_loader_coupled_soname_(std::string_view file) {
    return file == "libc.so.6"
        || file.starts_with("libc.musl-")
        || file.starts_with("ld-linux")
        || file.starts_with("ld-musl");
}

// Refuse to put a libc on a process-global search path.
//
// LD_LIBRARY_PATH and LD_PRELOAD are inherited by every child, and most
// children in a subos are HOST binaries running under the HOST loader. A
// directory of ours holding libc.so.6 hands them our half of a pair whose
// other half is the host's, which is the loader/libc split the rest of this
// codebase exists to prevent -- arrived at from the one direction the
// same-source assertion cannot see, because nothing we installed is wrong.
// `xlings subos use` returned a /bin/bash that died of SIGSEGV before
// printing a character, on a host whose glibc was the same upstream version
// as ours and merely a different build.
//
// Dropping the offending entry rather than the whole variable: the other
// directories on it are usually the point of the declaration, and a package
// that gathers dependencies into one directory has no way to ask for "all of
// these except the libc" today.
void drop_loader_coupled_dirs_(std::vector<luban::subos::manifest::Resolved>& envs) {
    for (auto& v : envs) {
        const bool is_preload = v.var == "LD_PRELOAD"
                             || v.var == "DYLD_INSERT_LIBRARIES";
        if (v.var != "LD_LIBRARY_PATH" && v.var != "DYLD_LIBRARY_PATH"
            && !is_preload) continue;

        std::vector<std::string> kept, dropped;
        std::error_code ec;
        // Hand-rolled split/join. `views::split | ranges::to<std::string>`
        // reads better and makes gcc 16 fail the whole module with "Bad file
        // data" pointing at an unrelated TU; gcc 15 compiles it. Not worth a
        // toolchain investigation for four lines.
        for (std::size_t pos = 0; pos <= v.value.size(); ) {
            const auto sep = v.value.find(':', pos);
            const auto len = (sep == std::string::npos ? v.value.size() : sep) - pos;
            std::string entry = v.value.substr(pos, len);
            pos = (sep == std::string::npos ? v.value.size() : sep) + 1;
            if (entry.empty()) { if (sep == std::string::npos) break; continue; }

            bool offends = false;
            if (is_preload) {
                offends = is_loader_coupled_soname_(
                    fs::path(entry).filename().string());
            } else if (fs::is_directory(entry, ec)) {
                for (const auto& e : luban::platform::dir_entries(entry)) {
                    if (is_loader_coupled_soname_(e.path().filename().string())) {
                        offends = true;
                        break;
                    }
                }
            }
            (offends ? dropped : kept).push_back(std::move(entry));
            if (sep == std::string::npos) break;
        }
        if (dropped.empty()) continue;

        v.value.clear();
        for (const auto& k : kept) {
            if (!v.value.empty()) v.value += ':';
            v.value += k;
        }
        for (const auto& d : dropped) {
            log::aside(
                "  {} — dropped {} (declared by {}): it holds a libc, "
                "and this variable is inherited by host binaries running under "
                "the host loader",
                v.var, d,
                v.providers.empty() ? std::string{"?"} : v.providers.front());
        }
    }
    std::erase_if(envs, [](const luban::subos::manifest::Resolved& v) {
        return v.value.empty() && !v.unresolved;
    });
}

// The variables a subos exports, resolved and ready to apply.
//
// Empty for a subos with no declarations, which is every subos until a package
// makes one -- so both call sites below stay silent in the common case.
}  // namespace

std::vector<luban::subos::manifest::Resolved> package_envs(const fs::path& dir) {
    // Asked for each package an install registers, and most SubOSes declare nothing: read again when it changed.
    static struct { fs::path dir; std::string stat; luban::subos::manifest::Info info; } kept;
    if (const auto stat = state::stat_of(content_file_(dir)); stat.empty() || kept.dir != dir || kept.stat != stat) {
        auto doc = luban::subos::manifest::read_document(dir);
        if (!doc) return {};
        kept = { dir, stat, luban::subos::manifest::parse(*doc) };
    }
    // C2: only the providers that can take effect. A package installed at two
    // versions keeps both sections -- the dormant one is what lets `xlings use`
    // switch back without a reinstall -- but only the active one contributes.
    // Which is active is xvm's answer; nothing here re-derives it. See manifest::select_effective.
    if (kept.info.envs.empty()) return {};
    auto info = luban::subos::manifest::select_effective(
        kept.info, dir == Config::xvm_artifact_subos_dir() ? Config::workspace() : active_in(Config::paths().homeDir, dir));
    auto envs = luban::subos::manifest::resolve(info, placeholders_for_(dir));
    drop_loader_coupled_dirs_(envs);
    return envs;
}

namespace {

std::string expand_(std::string value, const fs::path& subosDir, const fs::path& projectRoot) {
    const std::array<std::pair<std::string_view, std::string>, 4> placeholders{{
        {"${home}", luban::platform::get_home_dir()},
        {"${xlings_home}", Config::paths().homeDir.string()},
        {"${subosdir}", subosDir.string()},
        {"${projectdir}", projectRoot.string()},
    }};
    for (const auto& [key, with] : placeholders) {
        if (with.empty()) continue;
        for (auto at = value.find(key); at != std::string::npos; at = value.find(key, at + with.size()))
            value.replace(at, key.size(), with);
    }
    return value;
}

std::expected<nlohmann::json, std::string> read_object_(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(file, ec))) return nlohmann::json::object();
    const auto text = luban::platform::read_file(file);
    if (!text) return std::unexpected(std::format("{} could not be read: {}", file.string(), text.error().message()));
    auto j = nlohmann::json::parse(*text, nullptr, false);
    if (!j.is_object()) return std::unexpected(std::format("{} is not a JSON object", file.string()));
    return j;
}

std::expected<void, std::string> write_object_(const fs::path& file, const nlohmann::json& j) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    try {
        luban::platform::write_file_atomic(file.string(), j.dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{} could not be written: {}", file.string(), e.what()));
    }
    return {};
}

std::vector<Env> user_(const nlohmann::json& envs, std::string_view where, const fs::path& subosDir,
                       const fs::path& projectRoot) {
    auto parsed = parse(envs, where);
    if (!parsed) {
        log::aside("{}", parsed.error());
        return {};
    }
    for (auto& v : *parsed) v.value = expand_(v.value, subosDir, projectRoot);
    return std::move(*parsed);
}

void append_packages_(std::vector<Env>& out, const fs::path& subosDir) {
    for (auto& r : package_envs(subosDir))
        out.push_back({r.var, r.op == luban::subos::manifest::OP_PREPEND ? "prepend" : "set", r.value, "package",
                       r.providers, r.unresolved, r.conflicted});
}

fs::path project_state_(const fs::path& projectRoot) { return Config::place_of(projectRoot).state_file(); }

}  // namespace

std::expected<std::vector<Env>, std::string> parse(const nlohmann::json& envs, std::string_view where) {
    std::vector<Env> out;
    if (envs.is_null()) return out;
    if (!envs.is_object()) return std::unexpected(std::format("{}: envs is not a table of names", where));
    for (auto it = envs.begin(); it != envs.end(); ++it) {
        if (it.key().empty()) return std::unexpected(std::format("{}: a variable has no name", where));
        if (it->is_string()) {
            out.push_back({it.key(), "set", it->get<std::string>(), "user"});
        } else if (it->is_object() && it->size() == 1 && it->contains("prepend") && (*it)["prepend"].is_string()) {
            out.push_back({it.key(), "prepend", (*it)["prepend"].get<std::string>(), "user"});
        } else {
            return std::unexpected(std::format("{}: {} is neither a value nor {{ prepend = \"...\" }}", where, it.key()));
        }
    }
    return out;
}

std::expected<nlohmann::json, std::string> read_env(const fs::path& subosDir) {
    auto j = read_object_(content_file_(subosDir));
    if (!j) return std::unexpected(j.error());
    return j->value("envs", nlohmann::json::object());
}

std::expected<void, std::string> write_env(const fs::path& subosDir, std::string_view name, const nlohmann::json& value) {
    const auto file = content_file_(subosDir);
    auto j = read_object_(file);
    if (!j) return std::unexpected(j.error());
    auto& envs = (*j)["envs"];
    if (!envs.is_object()) envs = nlohmann::json::object();
    if (value.is_null()) envs.erase(std::string(name));
    else envs[std::string(name)] = value;
    if (auto checked = parse(envs, file.string()); !checked) return std::unexpected(checked.error());
    return write_object_(file, *j);
}

std::vector<Env> table_of_env(const fs::path& subosDir) {
    std::vector<Env> out;
    if (auto envs = read_env(subosDir)) out = user_(*envs, content_file_(subosDir).string(), subosDir, {});
    else log::aside("{}", envs.error());
    append_packages_(out, subosDir);
    return out;
}

std::vector<Env> table() {
    const auto scope = Config::subos_scope();
    if (scope.project.empty()) return table_of_env(scope.root);
    std::vector<Env> out;
    // What the last install took, before its base environment's (a project's envs come first).
    if (auto state = read_object_(project_state_(scope.project)))
        out = user_(state->value("envs", nlohmann::json::object()), project_state_(scope.project).string(),
                    scope.root, scope.project);
    if (scope.base != "none" && !scope.base.empty()) {
        const auto base = Config::subos_dir(scope.base);
        if (auto envs = read_env(base))
            for (auto& v : user_(*envs, content_file_(base).string(), base, {}))
                if (std::ranges::none_of(out, [&](const Env& o) { return o.name == v.name; })) out.push_back(std::move(v));
    }
    append_packages_(out, scope.root);
    return out;
}

void apply(const std::vector<Env>& table) {
    // A package's first: its `set` fills only what nobody set; then a person's, which win over the
    // process's value; a prepend joins in front either way.
    for (const auto* source : {"package", "user"})
        for (const auto& v : table) {
            if (v.source != source || v.unresolved) continue;
            const char* now = std::getenv(v.name.c_str());
            if (v.op == "prepend") {
                xlings::utils::set_env(
                    v.name, luban::platform::prepend_to_list(v.name, v.value, now ? std::string(now) : std::string{},
                                                             luban::platform::path_separator()));
            } else if (v.source == std::string_view("user") || now == nullptr) {
                xlings::utils::set_env(v.name, v.value);
            }
        }
}

std::expected<void, std::string> take_project_envs(const fs::path& projectRoot, const nlohmann::json& declared) {
    const auto file = project_state_(projectRoot);
    if (auto checked = parse(declared, "xlings.toml [envs]"); !checked) return std::unexpected(checked.error());
    auto j = read_object_(file);
    if (!j) return std::unexpected(j.error());
    const auto envs = declared.is_object() ? declared : nlohmann::json::object();
    if (j->value("envs", nlohmann::json::object()) == envs && !j->contains("envs_moved_on")) return {};
    (*j)["envs"] = envs;
    j->erase("envs_moved_on");
    return write_object_(file, *j);
}

std::string project_envs_moved_on(const fs::path& projectRoot, const nlohmann::json& declared) {
    const auto file = project_state_(projectRoot);
    auto j = read_object_(file);
    if (!j) return {};
    const auto taken = j->value("envs", nlohmann::json::object());
    const auto now = declared.is_object() ? declared : nlohmann::json::object();
    if (taken == now) return {};
    // Said once per change of the declaration.
    if (j->value("envs_moved_on", nlohmann::json()) == now) return {};
    (*j)["envs_moved_on"] = now;
    (void)write_object_(file, *j);
    return "this project's [envs] changed since its last install; its programs run with that install's values "
           "until the next one";
}

}  // namespace xlings::view::envs
