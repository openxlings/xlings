// A root as something to carry (design part 2 §9, part 3): exported as a tree,
// an archive, a drive image or a live ISO, and packed.
module xlings.core.subos;

import std;
import mcpplibs.os;
import xlings.core.config;
import xlings.core.home;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer;
import xlings.core.home.domain_producer_source;
import xlings.core.subos.store_closure;
import nlohmann.json;
import xlings.core.state.selection;
import xlings.core.log;
import luban.platform;
import luban.platform.stream;
import xlings.core.profile;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import luban.okelf;
import xlings.core.subos.root;
import luban.subos.home_view;
import luban.subos.policy_store;
import luban.subos.policy;
import luban.subos.rootfs;
import luban.subos.root_etc;
import luban.subos.root_check;
import luban.subos.library_cache;
import luban.subos.roles;
import luban.subos.boot;
import luban.journal;
import xlings.core.subos.ports;
import xlings.core.xself;
import xlings.core.xim.extract;
import xlings.core.xim.commands;
import xlings.core.xim.catalog;
import luban.subos.image;
import luban.platform.target;
import luban.subos.tools;
import luban.subos.door;
import luban.subos.caps;
import luban.subos.edition;
import xlings.core.version_order;
import xlings.core.confirm;
import xlings.compat.companions;
import :root_shared;

namespace xlings::subos {

using namespace rootcmd_;

namespace {
namespace rf = luban::subos::rootfs;
namespace bt = luban::subos::boot;
}  // namespace

// ── export ───────────────────────────────────────────────────────────

namespace {

bool same_bytes_(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (!fs::is_regular_file(a, ec) || !fs::is_regular_file(b, ec) || fs::file_size(a, ec) != fs::file_size(b, ec))
        return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    std::vector<char> p(1 << 16), q(1 << 16);
    while (x && y) {
        x.read(p.data(), static_cast<std::streamsize>(p.size()));
        y.read(q.data(), static_cast<std::streamsize>(q.size()));
        if (x.gcount() != y.gcount() || !std::equal(p.begin(), p.begin() + x.gcount(), q.begin())) return false;
    }
    return true;
}

}  // namespace

int run_export_home_(int argc, char* argv[], EventStream& stream, const UsageError& usageError) {
    std::string name;
    fs::path into;
    bool linked = false;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--into" && i + 1 < argc) into = argv[++i];
        else if (a == "--linked") linked = true;
        else if (!a.empty() && a[0] != '-' && name.empty()) name = a;
        else { usageError("usage: xlings subos __export-home <name> --into <dir> [--linked]"); return 2; }
    }
    if (name.empty() || into.empty()) { usageError("usage: xlings subos __export-home <name> --into <dir> [--linked]"); return 2; }
    if (!exists_(name)) { error_(stream, "no SubOS named '" + name + "'"); return 1; }
    if (!role_allows_(luban::subos::roles::Op::Export, name, stream)) return 1;
    if (!luban::platform::on_linux()) {
        error_(stream, "exporting a root needs Linux", "export it on a Linux machine");
        return 1;
    }

    const auto stage = fs::absolute(into);
    if (auto fresh = require_new_output_(stage); !fresh) { error_(stream, fresh.error()); return 1; }
    const auto home = home_dir_();
    const auto instance = luban::subos::HomeView{home}.instance(name);
    // The image's xlings runs with no host under it: the static release build.
    fs::path entry = home / "bin" / "xlings";
    std::error_code ec;
    auto check_io = [&]() {
        if (!ec) return true;
        error_(stream, "cannot construct exported root: " + ec.message(), {}, ErrorCode::Internal);
        return false;
    };
    auto write_json = [&](const fs::path& path, const nlohmann::json& value) {
        const auto written = write_json_(path, value);
        if (written) return true;
        error_(stream, written.error(), {}, ErrorCode::Internal);
        return false;
    };
    if (!fs::exists(entry, ec)) entry = luban::platform::get_executable_path();
    entry = fs::weakly_canonical(entry, ec);
    if (auto info = luban::okelf::read(entry); !info || !info->interpreter.empty()) {
        error_(stream, entry.string() + " is not a static build; an image's xlings must run with no "
                                        "host libraries",
               std::format("use the release build of xlings (xlings install xlings), or `mcpp build --target {}`",
                           luban::subos::image::native_arch().triple));
        return 1;
    }
    auto ws = workspace_of_(name);
    if (!ws) { error_(stream, "the workspace of '" + name + "' is unreadable"); return 1; }

    auto closureInputs = subos_root::store_closure::read_scope(home, name, subos_root::tree_of(home, name));
    if (!closureInputs) { error_(stream, closureInputs.error()); return 1; }
    auto checkedClosure = subos_root::store_closure::collect(*closureInputs);
    if (!checkedClosure) { error_(stream, checkedClosure.error()); return 1; }
    auto sourceMapping = xlings::home::domain_producer_source::read();
    if (!sourceMapping) { error_(stream, sourceMapping.error()); return 1; }
    const auto originalVersions = Config::versions();
    auto exportedVersions = originalVersions;
    const auto selectedKey = [&](const std::string& target, const std::string& key) {
        const auto installed = ws->installed.find(target);
        const auto active = ws->active.find(target);
        return (installed != ws->installed.end() && std::ranges::find(installed->second, key) != installed->second.end()) ||
               (active != ws->active.end() && active->second == key);
    };
    const auto imagePath = [&](const fs::path& path) -> std::expected<fs::path, std::string> {
        const auto normalized = path.lexically_normal();
        if (!normalized.is_absolute()) return normalized;
        // The environment's runtime (part 3 §4): bound through <home>/abi,
        // which the image's home has too -- the runtime its root carries.
        if (const auto abi = normalized.lexically_relative(home / "abi"); !abi.empty() && *abi.begin() != "..")
            return (home / "abi" / abi).lexically_normal();
        for (const auto& mount : checkedClosure->mounts) {
            const auto slot = mount.source.lexically_relative(mount.home);
            std::vector<fs::path> sources{mount.source, mount.destination};
            if (*sourceMapping && mount.home == (**sourceMapping).recordedHome)
                sources.push_back((**sourceMapping).physicalHome / slot);
            for (const auto& source : sources) {
                const auto relative = normalized.lexically_relative(source);
                if (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..") {
                    auto mapped = (home / slot / relative).lexically_normal();
                    if (mapped.filename().empty() && mapped != mapped.root_path()) mapped = mapped.parent_path();
                    return mapped;
                }
            }
        }
        return std::unexpected(normalized.string() + ": export path is outside the checked payload closure");
    };
    for (auto target = exportedVersions.begin(); target != exportedVersions.end();) {
        for (auto version = target->second.versions.begin(); version != target->second.versions.end();) {
            if (!selectedKey(target->first, version->first)) {
                version = target->second.versions.erase(version); continue;
            }
            auto& data = version->second;
            const auto mapField = [&](std::string& text) -> bool {
                if (text.empty()) return true;
                auto mapped = imagePath(fs::path(xvm::expand_path(text, home.string())));
                if (!mapped) { error_(stream, mapped.error()); return false; }
                text = mapped->generic_string(); return true;
            };
            if (!mapField(data.path) || !mapField(data.includedir) || !mapField(data.libdir) || !mapField(data.fileSrc)) return 1;
            for (auto& header : data.bindingHeaders) if (!mapField(header.sourceDir)) return 1;
            data.sourceHome.clear(); data.sourceScope.clear(); data.layerMetadata.clear(); data.sourceRecord.clear(); data.sourceConfigured = false;
            ++version;
        }
        if (target->second.versions.empty()) target = exportedVersions.erase(target);
        else ++target;
    }

    fs::create_directories(stage, ec);
    if (!check_io()) return 1;
    const auto image_home = stage / home.relative_path();
    const auto image_default = luban::subos::HomeView{image_home}.instance("default");
    log::info("exporting '{}' ...", name);

    // The image's own system home: this instance is its `default`.
    std::set<fs::path> copiedSlots;
    for (const auto& mount : checkedClosure->mounts) {
        const auto relative = mount.source.lexically_relative(mount.home);
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
            !copiedSlots.insert(relative).second) {
            error_(stream, "export closure has conflicting or unproved payload destinations"); return 1;
        }
        const auto copied = image_home / relative;
        if (auto c = copy_tree_(mount.source, copied); !c) {
            error_(stream, c.error(), {}, ErrorCode::Internal); return 1;
        }
        // ELF interpreters and recipe aliases retain their logical source
        // prefix. Only the checked slot is exposed there; bytes live once in
        // the image's owned store and no external source home is needed.
        const auto ownedSlot = home / relative;
        if (mount.destination != ownedSlot) {
            const auto logicalSlot = stage / mount.destination.relative_path();
            fs::create_directories(logicalSlot.parent_path(), ec);
            if (!check_io()) return 1;
            fs::create_directory_symlink(ownedSlot, logicalSlot, ec);
            if (!check_io()) return 1;
        }
        {
            auto evidence = xlings::home::read_json_for_update(copied / ".xlings-resolution.json");
            if (!evidence) { error_(stream, evidence.error()); return 1; }
            if (!evidence->contains("deps") || !(*evidence)["deps"].is_array()) {
                error_(stream, "exported payload has no checked runtime evidence"); return 1;
            }
            for (auto& dependency : (*evidence)["deps"]) {
                const auto mapField = [&](nlohmann::json& field) -> bool {
                    if (!field.is_string()) { error_(stream, "invalid exported runtime dependency path"); return false; }
                    const fs::path path(field.get<std::string>());
                    if (!path.is_absolute()) return true;
                    auto mapped = imagePath(path);
                    if (!mapped) { error_(stream, mapped.error()); return false; }
                    field = mapped->generic_string(); return true;
                };
                // Bound through the environment's runtime: whichever runtime
                // the image's root carries answers it (its install_dir names
                // the provider at install time, which may be another system's).
                if (dependency.value("source", std::string{}) == "scope") continue;
                if (!dependency.contains("install_dir") || !mapField(dependency["install_dir"])) return 1;
                if (dependency.contains("libdirs")) {
                    if (!dependency["libdirs"].is_array()) { error_(stream, "invalid exported runtime libdirs"); return 1; }
                    for (auto& libdir : dependency["libdirs"]) if (!mapField(libdir)) return 1;
                }
            }
            if (!write_json(copied / ".xlings-resolution.json", *evidence)) return 1;
        }
    }
    const bool has_data = fs::exists(home / "data", ec);
    if (!check_io()) return 1;
    for (fs::directory_iterator it(has_data ? home / "data" : instance, ec), end;
         has_data && !ec && it != end; it.increment(ec)) {
        const auto& e = *it;
        const auto n = e.path().filename().string();
        if (n == "xpkgs" || n == "runtimedir" || n == "stale" || n == "incoming" || n.starts_with(".")) continue;
        // The records are of the whole home; the image's xlings makes its own of the configuration below.
        if (n == "releases" || n == "releases.index") continue;
        if (auto c = copy_tree_(e.path(), image_home / "data" / n); !c) {
            error_(stream, c.error(), {}, ErrorCode::Internal);
            return 1;
        }
    }
    if (!check_io()) return 1;
    fs::create_directories(image_default, ec);
    if (!check_io()) return 1;
    for (fs::directory_iterator it(instance, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& e = *it;
        const auto n = e.path().filename().string();
        if (n == rf::kTree || n == rf::kPointer || n == rf::kGenerations || n == "home" || n == "tmp"
            || n == "home.img" || n == ".mountpoint" || n == state::selection_file({}).filename())
            continue;
        if (auto c = copy_tree_(e.path(), image_default / n); !c) {
            error_(stream, c.error(), {}, ErrorCode::Internal);
            return 1;
        }
    }
    if (!check_io()) return 1;
    // The projection, re-planned for its new name: same payloads, its
    // sysroot now at subos/default.
    {
        auto plan = rf::plan(subos_root::inputs(home, instance, ws->active, exportedVersions));
        const auto from = instance.generic_string(), to = (luban::subos::HomeView{home}.instance("default")).generic_string();
        for (auto& l : plan.links) {
            auto t = l.target.generic_string();
            if (t.starts_with(from + "/") || t == from) l.target = to + t.substr(from.size());
        }
        // A tarball or a directory is started by an init that mounts nothing:
        // its directories are links (design 2026-10-16 L §6.2).
        if (auto c = rf::commit(image_default, plan, "export of " + name,
                                linked ? rf::Directories::Linked : rf::Directories::Mounted); !c) {
            error_(stream, c.error(), {}, ErrorCode::Internal);
            return 1;
        }
    }
    fs::create_directories(luban::subos::HomeView{image_home}.subos_root(), ec);
    if (!check_io()) return 1;
    fs::create_directory_symlink("default", luban::subos::HomeView{image_home}.instance("current"), ec);
    if (!check_io()) return 1;
    fs::create_directories(image_home / "bin", ec);
    if (!check_io()) return 1;
    if (auto copied = mcpplibs::os::fs::copy_file(entry, image_home / "bin" / "xlings"); !copied) {
        error_(stream, "cannot construct exported root: " + copied.error().message(), {}, ErrorCode::Internal);
        return 1;
    }
    if (!luban::platform::set_file_executable(image_home / "bin" / "xlings", true)) {
        error_(stream, "cannot make the exported root's entry executable: " +
                           (image_home / "bin" / "xlings").string(), {}, ErrorCode::Internal);
        return 1;
    }
    // The programs an older archive placed beside the entry travel with the client they belong to
    // (part 3 §8; Luban design §A1). A binary that is another's byte for byte is a link to it in an
    // image: a live one is held in memory, and the second name costs nothing.
    std::vector<std::string> placed;
    for (const auto& companion : compat::companions::v2026_12::beside_the_entry(entry.parent_path())) {
        const auto from = entry.parent_path() / companion;
        if (!fs::is_regular_file(from, ec)) { ec.clear(); continue; }
        const auto twin = std::ranges::find_if(placed, [&](const std::string& other) {
            return same_bytes_(from, entry.parent_path() / other);
        });
        if (twin != placed.end()) {
            fs::create_symlink(*twin, image_home / "bin" / companion, ec);
            if (!check_io()) return 1;
            continue;
        }
        if (auto copied = mcpplibs::os::fs::copy_file(from, image_home / "bin" / companion); !copied) {
            error_(stream, "cannot construct exported root: " + copied.error().message(), {}, ErrorCode::Internal);
            return 1;
        }
        if (!luban::platform::set_file_executable(image_home / "bin" / companion, true)) {
            error_(stream, "cannot make the exported root's companion executable: " +
                               (image_home / "bin" / companion).string(), {}, ErrorCode::Internal);
            return 1;
        }
        placed.push_back(companion);
    }
    ec.clear();
    fs::create_directories(image_home / "boot", ec);
    if (!check_io()) return 1;
    if (!compat::companions::v2026_12::place_boot_links(image_home, ec))
        stream.emit(LogEvent{LogLevel::warn, std::format("no {} beside {}: this root runs its tools, "
                                                         "but a machine cannot boot it (xlings self update)",
                                                         compat::companions::v2026_12::stage0, entry.string())});
    if (!check_io()) return 1;
    {
        // The home config: this instance's packages, nothing of the builder's.
        auto j = nlohmann::json::parse(read_text_(home / ".xlings.json"), nullptr, false);
        if (!j.is_object()) j = nlohmann::json::object();
        nlohmann::json versions = nlohmann::json::object();
        if (j.contains("versions") && j["versions"].is_object()) {
            for (auto target = j["versions"].begin(); target != j["versions"].end(); ++target) {
                const auto normalizedTarget = exportedVersions.find(target.key());
                if (normalizedTarget == exportedVersions.end()) continue;
                auto encodedTarget = target.value();
                auto& entries = encodedTarget["versions"];
                for (auto version = entries.begin(); version != entries.end();) {
                    const auto normalized = normalizedTarget->second.versions.find(version.key());
                    if (normalized == normalizedTarget->second.versions.end()) {
                        version = entries.erase(version); continue;
                    }
                    const auto encoded = xvm::vdata_to_json(normalized->second);
                    for (const auto* field : {"path", "includedir", "libdir", "fileSrc", "bindingHeaders"})
                        if (encoded.contains(field)) version.value()[field] = encoded[field];
                    version.value().erase("layer");
                    ++version;
                }
                versions[target.key()] = std::move(encodedTarget);
            }
        }
        j["versions"] = versions;
        j.erase("dbIndex");
        fs::remove(image_home / "data/versions.json", ec);
        if (!check_io()) return 1;
        j["activeSubos"] = "default";
        for (auto k : {"knownProjects", "subos"}) j.erase(k);
        if (!write_json(image_home / ".xlings.json", j)) return 1;
        const bool multi = home == fs::path("/xlings");
        nlohmann::json marker{{"layout", multi ? "multi" : "single"}, {"mode", "root"}, {"root_layout", multi ? "multi" : "single"}};
        if (!write_json(image_home / ".xlings-home", marker)) return 1;
    }

    // The image's <home>/abi is its root's runtime (what a session binds
    // there: sandbox.cpp), so a payload bound through it runs.
    if (const auto runtime = rf::usr_of(image_default).parent_path() / std::string(rf::kRuntimeDir);
        fs::is_directory(runtime, ec)) {
        fs::create_directory_symlink(runtime.lexically_relative(image_home), image_home / "abi", ec);
        if (!check_io()) return 1;
    }
    ec.clear();

    log::info("'{}': its system home is in {}", name, stage.string());
    return 0;
}

// ── pack ─────────────────────────────────────────────────────────────

int run_pack_(int argc, char* argv[], EventStream& stream, const UsageError& usageError) {
    std::string name, as;
    fs::path out_dir = ".";
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--as" && i + 1 < argc) as = argv[++i];
        else if (a == "--out" && i + 1 < argc) out_dir = argv[++i];
        else if (!a.empty() && a[0] != '-' && name.empty()) name = a;
        else { usageError("unknown option for `xlings subos pack`: " + a); return 1; }
    }
    const auto at = as.find('@');
    if (name.empty() || at == std::string::npos) {
        usageError("usage: xlings subos pack <name> --as <ns:pkg@version> [--out <dir>]");
        return 1;
    }
    if (!exists_(name)) { error_(stream, "no SubOS named '" + name + "'"); return 1; }
    auto ws = workspace_of_(name);
    if (!ws) { error_(stream, "the workspace of '" + name + "' is unreadable"); return 1; }
    const auto colon = as.find(':');
    const auto pkg = as.substr(colon == std::string::npos ? 0 : colon + 1,
                               at - (colon == std::string::npos ? 0 : colon + 1));
    const auto ver = as.substr(at + 1);
    if (!safe_component_(pkg) || !safe_component_(ver) || as.find('@', at + 1) != std::string::npos
        || (colon != std::string::npos && (colon >= at || !safe_component_(as.substr(0, colon))))) {
        usageError("--as expects a package name and version without path separators");
        return 1;
    }
    const auto home = home_dir_();
    const auto kind = subos_root::read_kind(home, name);
    if (!kind) { error_(stream, kind.error()); return 1; }
    const auto file = fs::absolute(out_dir) / std::format("{}-{}.tar.gz", pkg, ver);
    if (auto fresh = require_new_output_(file); !fresh) {
        error_(stream, fresh.error(), "choose a new package version or output directory");
        return 1;
    }
    auto scratch = OwnedStage::create(fs::absolute(out_dir));
    if (!scratch) { error_(stream, scratch.error(), {}, ErrorCode::Internal); return 1; }
    const auto stage = scratch->path() / std::format("{}-{}", pkg, ver);
    std::error_code ec;
    fs::create_directory(stage, ec);
    if (ec) { error_(stream, "cannot create package staging: " + ec.message()); return 1; }
    // What a subos-type xpkg carries: the workspace it declares and, for a
    // root, its kind. Payloads are not packed: they come from the index.
    nlohmann::json j;
    j["workspace"] = nlohmann::json::object();
    for (auto& [t, v] : ws->active) j["workspace"][t] = v;
    if (*kind == luban::subos::roles::Kind::Rootfs) j["subos_kind"] = "rootfs";
    {
        std::ofstream config(stage / ".xlings.json");
        config << j.dump(2) << "\n";
        config.close();
        if (!config) { error_(stream, "cannot write package configuration"); return 1; }
    }
    const auto archive = scratch->path() / "output.tar.gz";
    if (auto written = xim::write_tar_gz(stage, archive, xim::ArchiveOwner::AsOnDisk,
                                         stage.filename().string());
        !written) {
        error_(stream, "packing: " + written.error(), {}, ErrorCode::Internal);
        return 1;
    }
    if (auto published = publish_file_(archive, file); !published) {
        error_(stream, published.error());
        return 1;
    }
    log::info("packed '{}' as {}: {}", name, as, file.string());
    log::info("  a recipe: package = {{ name = \"{}\", type = \"subos\", xpm = {{ linux = {{ [\"{}\"] = "
              "{{ url = \"<where you publish it>\", sha256 = \"...\" }} }} }} }}", pkg, ver);
    return 0;
}


}  // namespace xlings::subos
