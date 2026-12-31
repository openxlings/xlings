module xlings.core.home.domain_producer;
import std;
import mcpplibs.os;
import xlings.core.config;
import xlings.core.home;
import xlings.core.entry_binary;
import xlings.compat.companions;
import xlings.core.xself.init;
import xlings.core.home_config;
import xlings.core.home_health;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer_source;
import xlings.core.xvm.shim_identity;
import nlohmann.json;
import luban.platform;
import luban.platform.stream;
import luban.runtime.cancellation;
import luban.journal;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.caps;
import xlings.subos.gpu;
import luban.subos.door;
import luban.subos.ports;

namespace xlings::home::domain_producer {
namespace {
using Json = nlohmann::json;
std::expected<void, std::string> name_(std::string_view name) {
    if (name == "current") return std::unexpected("'current' is a reserved subos name");
    if (name.empty() || name == "." || name == ".." ||
        name.find_first_of("/\\") != std::string_view::npos)
        return std::unexpected(std::format("invalid subos name: '{}'", name));
    return {};
}
std::expected<bool, std::string> present_(const fs::path& path) {
    std::error_code ec;
    auto status = fs::symlink_status(path, ec);
    if (status.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) return false;
    if (ec) return std::unexpected(path.string() + ": cannot inspect domain state: " + ec.message());
    return true;
}
std::expected<void, std::string> directory_(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (ec || !fs::is_directory(status)) return std::unexpected(path.string() + ": domain path is not a real directory");
    luban::platform::read_symlink(path, ec);
    if (!ec) return std::unexpected(path.string() + ": domain path redirects through a link");
    return {};
}
std::expected<void, std::string> mkdir_(const fs::path& path) {
    auto exists = present_(path);
    if (!exists) return std::unexpected(exists.error());
    if (*exists) return directory_(path);
    std::error_code ec;
    if (!fs::create_directory(path, ec) || ec) return std::unexpected(path.string() + ": domain directory reservation conflict");
    return {};
}
// A release's launcher as the dispatcher carries no client. The domain is given this client's image, in its
// store, where a launcher looks in a home `self install` made. The domain's processes write there, so
// every directory on the way is a real one and the file is replaced, never written through.
std::expected<void, std::string> carry_client_(const prefix_domain::Domain& domain) {
    if constexpr (!mcpplibs::os::is_image) {
        return {};
    } else {
        const auto image = mcpplibs::os::env::image();
        if (!image) return {};
        const auto kind = fs::path(*image).extension();
        if (kind != ".oke" && kind != ".okb") return {};
        const auto store = domain.physicalHome / "data" / "xpkgs" / "xim-x-xlings";
        const auto payload = store / std::string(Info::VERSION);
        const auto to = kind == ".okb" ? payload / "xlings.okb" : xself::bundle_host_image(payload);
        std::vector<fs::path> below;
        for (auto dir = to.parent_path(); dir != domain.physicalHome; dir = dir.parent_path()) below.push_back(dir);
        for (const auto& dir : below | std::views::reverse)
            if (auto made = mkdir_(dir); !made) return made;
        std::error_code ec;
        if (fs::is_regular_file(fs::symlink_status(to, ec)) && xvm::same_bytes(*image, to)) return {};
        const auto staged = fs::path(to.string() + ".carry");
        fs::remove(staged, ec);
        if (!mcpplibs::os::fs::copy_file(*image, staged) || !mcpplibs::os::fs::rename(staged, to, true)) {
            fs::remove(staged, ec);
            return std::unexpected(to.string() + ": cannot give the domain this client's image");
        }
        return {};
    }
}
std::expected<void, std::string> write_(const fs::path& path, const Json& doc) {
    std::error_code ec;
    fs::path stage;
    for (int attempt = 0; attempt < 100; ++attempt) {
        auto candidate = path.parent_path() / (".xlings-domain-write-" + std::to_string(std::random_device{}()));
        if (fs::create_directory(candidate, ec)) { stage = std::move(candidate); break; }
        if (ec && ec != std::errc::file_exists) return std::unexpected(path.string() + ": cannot reserve metadata staging");
    }
    if (stage.empty()) return std::unexpected(path.string() + ": cannot reserve metadata staging");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ignored; fs::remove(path / "document", ignored); fs::remove(path, ignored); }
    } cleanup{stage};
    try { luban::platform::write_file_atomic((stage / "document").string(), doc.dump(2)); }
    catch (const std::exception& error) { return std::unexpected(path.string() + ": " + error.what()); }
    return luban::platform::rename_no_replace(stage / "document", path);
}
std::expected<void, std::string> regular_(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
        return std::unexpected(path.string() + ": domain state must be a regular file");
    return {};
}
std::expected<void, std::string> committed_(const fs::path& home, const fs::path& instance) {
    if (auto regular = regular_(instance / ".xlings.json"); !regular) return regular;
    const auto selection = subos_selection(home, instance);
    if (!selection) return std::unexpected(selection.error());
    if (!*selection) return std::unexpected(instance.string() + ": producer workspace is missing or invalid");
    auto generation = luban::subos::rootfs::current(instance);
    if (!generation) return std::unexpected(instance.string() + ": producer has no committed root generation");
    return luban::subos::rootfs::validate_generation(instance, *generation);
}
}

std::expected<std::optional<Scope>, std::string> read_scope(const fs::path& ownerHome, std::string_view name) {
    if (auto valid = name_(name); !valid) return std::unexpected(valid.error());
    const auto control = luban::subos::HomeView{ownerHome}.instance(name);
    auto exists = present_(control);
    if (!exists) return std::unexpected(exists.error());
    if (!*exists) return std::optional<Scope>{};
    if (auto real = directory_(control); !real) return std::unexpected(real.error());
    const auto file = luban::subos::HomeView{ownerHome}.instance_file(name);
    auto metadata = read_json_for_update(file);
    if (!metadata) return std::unexpected(metadata.error());
    if (!metadata->contains("prefix_domain")) return std::optional<Scope>{};
    auto selected = prefix_domain::parse((*metadata)["prefix_domain"].dump(), ownerHome);
    if (!selected) return std::unexpected(selected.error());
    if (!selected->privateHome) return std::optional<Scope>{};
    const auto producer = luban::subos::HomeView{selected->physicalHome}.instance(name);
    if (auto there = present_(producer); there && !*there)
        return std::unexpected(std::format("'{0}' is recorded here and its system is gone: `xlings subos remove {0}` takes the record away", name));
    if (auto real = directory_(producer); !real) return std::unexpected(real.error());
    const auto producerFile = luban::subos::HomeView{selected->physicalHome}.instance_file(name);
    if (auto regular = regular_(producerFile); !regular) return std::unexpected(regular.error());
    auto actual = read_json_for_update(producerFile);
    if (!actual) return std::unexpected(actual.error());
    if (!actual->contains("kind") || (*actual)["kind"] != "rootfs")
        return std::unexpected(producerFile.string() + ": prefix-domain producer is not a rootfs instance");
    if (auto committed = committed_(selected->physicalHome, producer); !committed) return std::unexpected(committed.error());
    return std::optional<Scope>{Scope{*selected, control, producer, luban::subos::HomeView{selected->logicalHome}.instance(name)}};
}

std::expected<std::optional<Scope>, std::string> record_without_system(const fs::path& ownerHome, std::string_view name) {
    if (auto valid = name_(name); !valid) return std::unexpected(valid.error());
    const auto control = luban::subos::HomeView{ownerHome}.instance(name);
    if (auto there = present_(control); !there || !*there) return there ? std::expected<std::optional<Scope>, std::string>{std::nullopt} : std::unexpected(there.error());
    auto metadata = read_json_for_update(luban::subos::HomeView{ownerHome}.instance_file(name));
    if (!metadata) return std::unexpected(metadata.error());
    if (!metadata->contains("prefix_domain")) return std::optional<Scope>{};
    auto domain = prefix_domain::parse((*metadata)["prefix_domain"].dump(), ownerHome);
    if (!domain) return std::unexpected(domain.error());
    if (!domain->privateHome) return std::optional<Scope>{};
    const auto producer = luban::subos::HomeView{domain->physicalHome}.instance(name);
    auto there = present_(producer);
    if (!there) return std::unexpected(there.error());
    if (*there) return std::optional<Scope>{};
    return Scope{*domain, control, producer, luban::subos::HomeView{domain->logicalHome}.instance(name)};
}

std::expected<void, std::string> refresh_entry(const Domain& domain, const fs::path& entry) {
    auto checked = prefix_domain::parse(prefix_domain::serialize(domain), domain.ownerHome);
    if (!checked) return std::unexpected(checked.error());
    if (!domain.privateHome) return std::unexpected("managed dispatcher requires a private domain");
    auto refreshed = entry_binary::refresh_mirror(entry, {domain.ownerHome, domain.physicalHome});
    if (!refreshed) return std::unexpected(refreshed.error());
    if (auto carried = carry_client_(domain); !carried) return carried;
    const auto shims = xself::repoint_stale_shims(domain.physicalHome);
    if (shims.refused || !shims.failed.empty())
        return std::unexpected("private dispatcher is current but stale shims could not be repaired; retry the owner command");
    // What an older archive placed beside the entry travels with it: the domain's root is laid out
    // from the domain's bin, so its programs are there before the first root is made.
    return compat::companions::v2026_12::carry_into_domain(domain.ownerHome / "bin", domain.physicalHome / "bin");
}

// Where packages come from is the owner's choice, followed as it changes
// (an index added later, another mirror): the domain's copy of those keys is
// brought to the owner's before anything runs there.
std::expected<void, std::string> follow_owner_config_(const Domain& domain) {
    const auto configFile = domain.physicalHome / ".xlings.json";
    std::error_code ec;
    if (!fs::is_regular_file(configFile, ec)) return {};
    auto config = read_json_for_update(configFile);
    if (!config) return std::unexpected(config.error());
    auto original = home_health::known(domain.ownerHome);
    if (!original) return std::unexpected(original.error());
    bool changed = false;
    for (const auto* key : {"mirror", "xim", "index_repos", "resource_servers", "language"}) {
        const bool there = original->contains(key);
        if (there && (!config->contains(key) || (*config)[key] != (*original)[key])) {
            (*config)[key] = (*original)[key];
            changed = true;
        } else if (!there && config->contains(key)) {
            config->erase(key);
            changed = true;
        }
    }
    // Replaced in place (write_ publishes a new file and refuses an existing one).
    if (changed) luban::platform::write_file_atomic(configFile.string(), config->dump(2) + "\n");
    return {};
}

// The owner's index, as a system is made (design 2026-10-16 L §7): a query
// inside it answers from what is here and never fetches, so a system without
// an index answered "package index not available" to its first `xlings list`.
// The index snapshot a domain resolves with is the owner's, as it is now
// (design 2026-10-19 §9.3): what luban chose a version from on the host is
// what the domain resolves it in. Carried as a system is made and whenever
// one runs through the domain, when an index's version marker differs from
// the owner's -- never fetched there.
std::string index_marker_(const fs::path& dir) {
    std::ifstream in(dir / ".xlings-index-version");
    std::string line;
    std::getline(in, line);
    return line;
}

// The domain's copy brought to the owner's in place, a file at a time (each
// written beside and renamed over), what the owner's no longer has removed,
// the version markers last (design 2026-10-20 §4.13 V12): a running system
// has the directory bound and moves to the new snapshot -- a copy swapped in
// whole left it a deleted one, so it was carried only as a system was made.
// The parsed cache stays the domain's own (carry_owner_caches_).
bool copy_if_differs_(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (fs::is_regular_file(to, ec) && fs::file_size(from, ec) == fs::file_size(to, ec)
        && luban::platform::read_file_to_string(from.string()) == luban::platform::read_file_to_string(to.string()))
        return true;
    return mcpplibs::os::fs::copy_file(from, to).has_value();
}

bool sync_index_(const fs::path& from, const fs::path& to) {
    constexpr std::string_view kMarker = ".xlings-index-version", kCache = ".xlings-index-cache.json";
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) return false;
    std::set<fs::path> wanted;
    std::vector<fs::path> markers;
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        const auto rel = it->path().lexically_relative(from);
        const auto name = rel.filename().string();
        if (rel == ".git") {   // of a directory a person works in: its history is no part of the index
            it.disable_recursion_pending();
            continue;
        }
        if (name == kCache || name.ends_with(".carry")) continue;
        wanted.insert(rel);
        std::error_code e;
        if (it->is_symlink(e)) {
            const auto link = fs::read_symlink(it->path(), e);
            if (!e && fs::read_symlink(to / rel, e) != link) {
                fs::remove(to / rel, e);
                fs::create_symlink(link, to / rel, e);
            }
            if (e) return false;
        } else if (it->is_directory(e)) {
            fs::create_directories(to / rel, e);
            if (e) return false;
        } else if (name == kMarker) {
            markers.push_back(rel);
        } else if (!copy_if_differs_(it->path(), to / rel)) {
            return false;
        }
    }
    if (ec) return false;
    std::vector<fs::path> gone;
    for (fs::recursive_directory_iterator it(to, ec), end; !ec && it != end; it.increment(ec)) {
        const auto rel = it->path().lexically_relative(to);
        if (rel.filename() == kCache || wanted.contains(rel)) continue;
        gone.push_back(it->path());
        if (std::error_code e; it->is_directory(e) && !it->is_symlink(e)) it.disable_recursion_pending();
    }
    for (const auto& path : gone) {
        std::error_code e;
        fs::remove_all(path, e);  // subos-remove-all-ok: what the owner's index no longer has, in the domain's copy of it
    }
    for (const auto& rel : markers)
        if (!copy_if_differs_(from / rel, to / rel)) return false;
    return !ec;
}

// The owner's indexes, by their place below `data`. One the owner reads from a directory of their own is a link there
// (`linked`), which leads nowhere inside.
struct OwnerIndex {
    fs::path from, place;
    bool linked { false };
};
std::vector<OwnerIndex> owner_indexes_(const Domain& domain) {
    std::vector<OwnerIndex> out;
    const auto look = [&](const fs::path& place, const std::function<bool(const std::string&)>& is_one) {
        std::error_code ec;
        for (fs::directory_iterator it(domain.ownerHome / "data" / place, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e;
            const auto name = it->path().filename();
            if (it->is_directory(e) && is_one(name.string())) out.push_back({it->path(), place / name, it->is_symlink(e)});
        }
    };
    look({}, [](const std::string& name) { return name.starts_with("xim-pkgindex"); });
    look("xim-index-repos", [](const std::string&) { return true; });
    return out;
}

std::expected<void, std::string> carry_owner_index_(const Domain& domain) {
    std::set<fs::path> places;
    for (const auto& index : owner_indexes_(domain)) {
        places.insert(index.place);
        const auto target = domain.physicalHome / "data" / index.place;
        std::error_code ec;
        if (fs::is_symlink(target, ec)) fs::remove(target, ec);   // never written through
        // A directory of the owner's says no version: what differs in it is found file by file.
        if (!index.linked && fs::exists(target, ec) && index_marker_(index.from) == index_marker_(target)) continue;
        if (!sync_index_(index.from, target))
            return std::unexpected(std::format("cannot carry the index {} into {}", index.place.generic_string(), domain.physicalHome.string()));
    }
    std::error_code ec;
    if (places.empty()) return {};
    for (fs::directory_iterator it(domain.physicalHome / "data/xim-index-repos", ec), end; !ec && it != end; it.increment(ec))
        if (std::error_code e; !places.contains(fs::path("xim-index-repos") / it->path().filename()))
            fs::remove_all(it->path(), e);  // subos-remove-all-ok: an extension index the owner no longer has, in the domain's copy
    return {};
}

// The owner's parsed index, carried with it (design 2026-10-20 §4): a cache
// names its recipes by absolute path, so the owner's names the owner's home
// and is rebuilt inside -- where nobody can: a sandbox's /xlings is
// read-only, a user's view writes nothing of the system's. Written here
// instead, its paths where the domain sees them (logicalHome), whenever the
// domain's differs (a system made before this carried the owner's as it
// was). Only for the same snapshot of the index: whether it is current is
// the reader's to judge, as for any cache (the head it records).
void carry_owner_cache_(const fs::path& owner, const fs::path& target, const fs::path& logical) {
    std::error_code ec;
    const auto cacheName = ".xlings-index-cache.json";
    if (!fs::is_regular_file(owner / cacheName, ec) || !fs::is_directory(target, ec)) return;
    if (index_marker_(owner) != index_marker_(target)) return;
    std::ifstream in(owner / cacheName);
    auto cache = nlohmann::json::parse(in, nullptr, false);
    if (!cache.is_object() || !cache.contains("entries") || !cache["entries"].is_object()) return;
    // A linked one's names the directory the link leads to.
    const auto here = fs::is_symlink(owner, ec) ? fs::weakly_canonical(owner, ec) : owner;
    const auto from = here.lexically_normal().generic_string(), to = logical.lexically_normal().generic_string();
    for (auto it = cache["entries"].begin(); it != cache["entries"].end(); ++it) {
        auto& entry = it.value();
        if (!entry.is_object()) return;
        const auto path = entry.value("path", std::string{});
        if (path.empty()) continue;
        if (!path.starts_with(from + "/")) return;   // not the owner's own: not ours to move
        entry["path"] = to + path.substr(from.size());
    }
    const auto text = cache.dump();
    if (fs::is_regular_file(target / cacheName, ec) && luban::platform::read_file_to_string((target / cacheName).string()) == text) return;
    const auto staged = target / (std::string(cacheName) + ".carry");
    {
        std::ofstream out(staged, std::ios::trunc);
        out << text;
        if (!out) { fs::remove(staged, ec); return; }
    }
    fs::rename(staged, target / cacheName, ec);
    if (ec) fs::remove(staged, ec);
}

void carry_owner_caches_(const Domain& domain) {
    for (const auto& index : owner_indexes_(domain))
        carry_owner_cache_(index.from, domain.physicalHome / "data" / index.place, domain.logicalHome / "data" / index.place);
}

std::expected<void, std::string> prepare(const Domain& domain, const fs::path& entry) {
    if (!domain.privateHome) return std::unexpected("namespace producer requires an owner-private domain");
    if (auto reserved = prefix_domain::prepare_private(domain); !reserved) return reserved;
    for (const auto* relative : {"bin", "subos", "data", "data/runtimedir", "tmp"})
        if (auto dir = mkdir_(domain.physicalHome / relative); !dir) return dir;
    // The owner's download cache, shared when it can be (never a reason to fail).
    {
        std::error_code ec;
        fs::create_directories(domain.ownerHome / "data" / "runtimedir", ec);
    }
    const auto configFile = domain.physicalHome / ".xlings.json";
    auto configExists = present_(configFile);
    if (!configExists) return std::unexpected(configExists.error());
    if (!*configExists) {
        auto original = home_health::known(domain.ownerHome);
        if (!original) return std::unexpected(original.error());
        Json config = Json::object();
        for (const auto* key : {"mirror", "xim", "index_repos", "resource_servers", "language"})
            if (original->contains(key)) config[key] = (*original)[key];
        config["activeSubos"] = "default";
        config["projectScope"] = false;
        if (auto written = write_(configFile, config); !written) return written;
    } else {
        if (auto regular = regular_(configFile); !regular) return regular;
        if (auto synced = follow_owner_config_(domain); !synced) return synced;
    }
    if (auto carried = carry_owner_index_(domain); !carried) return carried;
    carry_owner_caches_(domain);
    return refresh_entry(domain, entry);
}

Surroundings surroundings(const Domain& domain) {
    Surroundings out;
    out.sets = {{"XLINGS_HOME", domain.logicalHome.string()},
                {"HOME", domain.logicalHome.string()},
                {"TMPDIR", (domain.logicalHome / "tmp").string()},
                {"PATH", (luban::subos::HomeView{domain.logicalHome}.instance("default") / "bin").string() + ":"
                             + (domain.logicalHome / "bin").string() + ":/usr/sbin:/usr/bin:/sbin:/bin"}};
    // The proxy, and how the command is to speak and whether it may ask:
    // what a command routed here from the owner's side was run with.
    out.passes = {"HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "NO_PROXY",
                  "http_proxy", "https_proxy", "all_proxy", "no_proxy",
                  "XLINGS_AGENT_MODE", "XLINGS_NON_INTERACTIVE", "XLINGS_TRACE", "XLINGS_TRACE_ID", "XLINGS_ACTOR", "XLINGS_OPS_PARENT",
                  // A frontend that greets for itself (luban) asks for no line of
                  // ours: a root's entry, run here, is asked the same (E18).
                  "XLINGS_ENTER_QUIET",
                  "NO_COLOR", "TERM", "COLUMNS"};
    // The owner's downloads are the domain's too (part 3 §3.3): archives are
    // checked by their sha256 wherever they came from, so a system made from
    // what the host already fetched downloads nothing again.
    std::error_code ec;
    if (const auto downloads = domain.ownerHome / "data" / "runtimedir";
        fs::is_directory(downloads, ec) && fs::is_directory(domain.physicalHome / "data" / "runtimedir", ec))
        out.downloads = downloads;
    return out;
}

std::expected<std::vector<std::string>, std::string> command(const Domain& domain,
    std::span<const std::string> arguments, std::optional<OutputBinding> output,
    const domain_producer_source::Facade* source, bool runtime) {
    if (!luban::platform::on_linux()) return std::unexpected("prefix-domain production requires Linux user namespaces");
    auto checked = prefix_domain::parse(prefix_domain::serialize(domain), domain.ownerHome);
    if (!checked) return std::unexpected(checked.error());
    if (!domain.privateHome) return std::unexpected("namespace producer requires an owner-private domain");
    if (domain.systemSource && (!source || source->mapping.physicalHome != *domain.systemSource ||
        source->mapping.recordedHome != fs::path(domain_producer_source::SOURCE_ALIAS) ||
        source->mapping.logicalHome != domain.logicalHome))
        return std::unexpected("system-domain command requires its checked read-only source facade");
    if (!domain.systemSource && source) return std::unexpected("undeclared system source facade");
    const auto producer = domain.physicalHome / "bin/xlings";
    if (auto regular = regular_(producer); !regular) return std::unexpected(regular.error());
    fs::path bwrap;
    std::error_code ec;
    if (const auto* explicitBackend = std::getenv("XDEV_BWRAP"); explicitBackend && *explicitBackend) {
        luban::subos::caps::Backend selected{.name = "bwrap", .bin = explicitBackend, .source = "explicit"};
        luban::subos::caps::probe_bwrap(selected);
        if (!selected.usable) return std::unexpected("explicit domain backend failed: " + selected.probe_output);
        bwrap = selected.bin;
    } else if (auto selected = luban::subos::caps::locate_bwrap(luban::subos::HomeView{domain.ownerHome}, luban::subos::Ports{})) {
        if (!selected->usable) return std::unexpected("domain backend probe failed: " + selected->probe_output);
        bwrap = selected->bin;
    }
    if (bwrap.empty()) return std::unexpected("prefix-domain producer requires bwrap; no host-prefix fallback");
    std::vector<std::string> argv{bwrap.string(), "--die-with-parent", "--new-session", "--unshare-user"};
    if (!runtime) argv.push_back("--unshare-pid");
    // Management maps the same host owner to a non-root namespace ID. Both
    // construction workers and root views must create child user namespaces:
    // mapping parent UID 0 needs creator CAP_SETFCAP since Linux 5.12. The
    // actual root-view provider still maps its child to UID 0.
    argv.insert(argv.end(), {"--uid", "1000", "--gid", "1000"});
    // bwrap's initial root is namespace-owned tmpfs. Mount each host entry
    // read-only so a missing /xlings mountpoint never requires a host mkdir.
    const auto bind_host_entry = [&](const fs::path& path) -> std::expected<void, std::string> {
        auto status = fs::symlink_status(path, ec);
        if (ec) return std::unexpected(path.string() + ": cannot inspect host build root: " + ec.message());
        if (fs::is_symlink(status)) {
            const auto target = fs::read_symlink(path, ec);
            if (ec) return std::unexpected(path.string() + ": cannot read host build-root link: " + ec.message());
            argv.insert(argv.end(), {"--symlink", target.string(), path.string()});
        } else if (fs::is_directory(status) || fs::is_regular_file(status)) {
            argv.insert(argv.end(), {"--ro-bind", path.string(), path.string()});
        }
        // Host sockets/devices are not installation tools. /dev and /proc
        // below are namespace-specific rather than host device bindings.
        return {};
    };
    for (fs::directory_iterator it("/", ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        if (path == domain.logicalHome || path == "/run" || path == "/proc" || path == "/dev") continue;
        if (auto bound = bind_host_entry(path); !bound) return std::unexpected(bound.error());
    }
    if (ec) return std::unexpected("cannot enumerate host build root: " + ec.message());
    argv.insert(argv.end(), {"--tmpfs", "/run"});
    for (fs::directory_iterator it("/run", ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        if (path == "/run/xlings-domain-output" || path == "/run/xlings-system-source" || path == "/run/xlings-domain-context") continue;
        if (auto bound = bind_host_entry(path); !bound) return std::unexpected(bound.error());
    }
    if (ec && ec != std::errc::no_such_file_or_directory)
        return std::unexpected("cannot enumerate host build /run: " + ec.message());
    const auto given = surroundings(domain);
    argv.insert(argv.end(), {"--bind", domain.physicalHome.string(), domain.logicalHome.string(),
        "--dev", "/dev", "--proc", "/proc"});
    // A session run here (subos use, exec, start: a desktop) may draw with
    // this computer's GPU when its system is granted it -- its sandbox
    // decides, from devices it can see (J58: a desktop in a private domain
    // composed in software, the domain's /dev having no render node). Only
    // the device nodes; /sys is bound read-only above.
    if (arguments.size() >= 2 && arguments[0] == "subos" && (arguments[1] == "use" || arguments[1] == "exec" || arguments[1] == "start")) {
        if (const auto devices = luban::subos::door::devices("gpu")) {
            const auto gpu = subos::gpu::passthrough_args(devices->nodes, {});
            argv.insert(argv.end(), gpu.begin(), gpu.end());
        }
    }
    argv.push_back("--clearenv");
    for (const auto& [name, value] : given.sets) argv.insert(argv.end(), {"--setenv", name, value});
    argv.insert(argv.end(), {"--chdir", domain.logicalHome.string()});
    for (const auto& name : given.passes)
        if (const auto* value = std::getenv(name.c_str()); value && *value) argv.insert(argv.end(), {"--setenv", name, value});
    if (given.downloads)
        argv.insert(argv.end(), {"--bind", given.downloads->string(), (domain.logicalHome / "data" / "runtimedir").string()});
    if (source) {
        argv.insert(argv.end(), {"--ro-bind", source->mapping.physicalHome.string(), source->mapping.recordedHome.string()});
        for (const auto& binding : source->metadata)
            argv.insert(argv.end(), {"--ro-bind", binding.source.string(), binding.destination.string()});
        for (const auto& binding : source->payloads)
            argv.insert(argv.end(), {"--ro-bind", binding.source.string(), binding.destination.string()});
        argv.insert(argv.end(), {"--ro-bind", source->context.string(), std::string(domain_producer_source::CONTEXT_FILE),
            "--setenv", "XLINGS_SYSTEM_LAYER", source->mapping.recordedHome.string()});
    }
    if (output) {
        if (auto directory = directory_(output->source); !directory) return std::unexpected(directory.error());
        if (output->guest != fs::path("/run/xlings-domain-output")) return std::unexpected("invalid domain output binding");
        argv.insert(argv.end(), {"--bind", output->source.string(), output->guest.string()});
    }
    argv.insert(argv.end(), {"--remount-ro", "/run", "--remount-ro", "/", "--", (domain.logicalHome / "bin/xlings").string()});
    argv.insert(argv.end(), arguments.begin(), arguments.end());
    return argv;
}
std::expected<int, std::string> run(const Domain& domain, std::span<const std::string> arguments,
                                  std::optional<OutputBinding> output, bool runtime,
                                  const std::function<void(std::string_view)>& lines,
                                  std::optional<std::chrono::milliseconds> limit) {
    if (auto refreshed = refresh_entry(domain, luban::platform::get_executable_path()); !refreshed)
        return std::unexpected(refreshed.error());
    if (auto synced = follow_owner_config_(domain); !synced) return std::unexpected(synced.error());
    // The owner's index as it is now, with its parsed cache: a system made
    // before kept the snapshot (and the cache) it was made with. Never a
    // reason not to run: what it had is still there.
    (void)carry_owner_index_(domain);
    carry_owner_caches_(domain);
    struct Stage {
        fs::path path;
        ~Stage() {
            if (!path.empty()) {
                std::error_code ignored;
                fs::remove_all(path, ignored); // subos-remove-all-ok: exclusively reserved source-facade staging outside the private home
            }
        }
    } stage;
    std::optional<domain_producer_source::Facade> facade;
    if (domain.systemSource) {
        std::error_code ec;
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto candidate = domain.physicalHome.parent_path() / (".source-view-" + std::to_string(std::random_device{}()));
            if (fs::create_directory(candidate, ec)) { stage.path = candidate; break; }
            if (ec && ec != std::errc::file_exists) return std::unexpected("cannot reserve source facade: " + ec.message());
        }
        if (stage.path.empty()) return std::unexpected("cannot reserve source facade staging");
        auto prepared = domain_producer_source::prepare(domain, stage.path);
        if (!prepared) return std::unexpected(prepared.error());
        facade.emplace(std::move(*prepared));
    }
    // Asked to stop (design 2026-10-21 §7.3): nothing more is started, and
    // what runs there is asked to stop too.
    if (luban::runtime::stop_requested()) return std::unexpected(std::string("cancelled"));
    // What it records goes to its own home's journal, under this operation's
    // trace: the link says where (design 2026-10-21 §7.4).
    luban::journal::ops::event("link", {{"home", domain.physicalHome.string()}, {"trace", luban::journal::ops::trace()}});
    auto argv = command(domain, arguments, output, facade ? &*facade : nullptr, runtime);
    if (!argv) return std::unexpected(argv.error());
    if (!lines) return luban::platform::run_argv_with_timeout(*argv, limit.value_or(std::chrono::milliseconds::max()));
    std::string pending;
    const int rc = luban::platform::stream::run(*argv, [&](std::string_view channel, std::string_view bytes) {
        if (channel == "stderr") { std::cerr << bytes; return; }
        pending.append(bytes);
        for (auto nl = pending.find('\n'); nl != std::string::npos; nl = pending.find('\n')) {
            lines(std::string_view(pending).substr(0, nl));
            pending.erase(0, nl + 1);
        }
    }, [] { return luban::runtime::stop_requested(); });
    if (!pending.empty()) lines(pending);
    return rc;
}

std::expected<void, std::string> check_control_removal(const Scope& scope, std::string_view name) {
    if (auto valid = name_(name); !valid) return valid;
    const luban::subos::HomeView owner{scope.domain.ownerHome};
    if (scope.controlInstance != owner.instance(name) ||
        scope.producerInstance != luban::subos::HomeView{scope.domain.physicalHome}.instance(name))
        return std::unexpected("domain removal scope does not match its owner");
    for (const auto& path : {owner.subos_root(), scope.controlInstance, scope.domain.ownerHome / "config",
                             scope.domain.ownerHome / "config/subos", owner.config_dir(name)})
        if (auto real = directory_(path); !real) return real;
    std::error_code ec;
    if (!fs::is_empty(scope.controlInstance, ec) || ec)
        return std::unexpected(scope.controlInstance.string() + ": control contains unowned data; nothing removed");
    const auto file = owner.instance_file(name);
    if (auto regular = regular_(file); !regular) return regular;
    auto descriptor = read_json_for_update(file);
    if (!descriptor) return std::unexpected(descriptor.error());
    const Json expected{{"kind", "rootfs"}, {"prefix_domain", Json::parse(prefix_domain::serialize(scope.domain))}};
    if (*descriptor != expected)
        return std::unexpected(file.string() + ": control descriptor changed; nothing removed");
    if (auto regular = regular_(scope.domain.ownerHome / ".xlings.json"); !regular) return regular;
    auto registry = read_json_for_update(scope.domain.ownerHome / ".xlings.json");
    if (!registry) return std::unexpected(registry.error());
    const auto key = std::string(name);
    if (!registry->contains("subos") || !(*registry)["subos"].is_object() ||
        !(*registry)["subos"].contains(key) || (*registry)["subos"][key] != Json{{"dir", ""}})
        return std::unexpected("domain control registry does not prove ownership");
    return {};
}

std::expected<void, std::string> remove_control(const Scope& scope, std::string_view name) {
    auto actual = present_(scope.producerInstance);
    if (!actual) return std::unexpected(actual.error());
    if (*actual) return std::unexpected("domain producer instance still exists; its control is retained");
    if (auto checked = check_control_removal(scope, name); !checked) return checked;
    const luban::subos::HomeView owner{scope.domain.ownerHome};
    std::string conflict;
    auto committed = update_home_config(scope.domain.ownerHome, [&](Json& registry) {
        const auto key = std::string(name);
        if (!registry.contains("subos") || !registry["subos"].is_object() ||
            !registry["subos"].contains(key) || registry["subos"][key] != Json{{"dir", ""}}) {
            conflict = "domain control registry changed; control retained"; return false;
        }
        registry["subos"].erase(key);
        return true;
    });
    if (!committed) return std::unexpected(committed.error());
    if (!conflict.empty()) return std::unexpected(conflict);
    std::error_code ec;
    if (!fs::remove(scope.controlInstance, ec) || ec)
        return std::unexpected("cannot remove empty domain control: " + ec.message());
    if (!fs::remove(owner.instance_file(name), ec) || ec)
        return std::unexpected("cannot remove proved domain descriptor: " + ec.message());
    // An unknown sibling is retained; only this empty derived directory can disappear.
    fs::remove(owner.config_dir(name), ec);
    return {};
}

std::expected<void, std::string> publish_scope(const Domain& domain, std::string_view name) {
    if (auto valid = name_(name); !valid) return valid;
    const auto actual = luban::subos::HomeView{domain.physicalHome}.instance(name);
    if (auto directory = directory_(actual); !directory) return directory;
    auto actualMetadata = read_json_for_update(luban::subos::HomeView{domain.physicalHome}.instance_file(name));
    if (!actualMetadata) return std::unexpected(actualMetadata.error());
    if (!actualMetadata->contains("kind") || (*actualMetadata)["kind"] != "rootfs")
        return std::unexpected("namespace producer did not publish a rootfs instance");
    if (auto committed = committed_(domain.physicalHome, actual); !committed) return committed;
    auto registry = home_health::known(domain.ownerHome);
    if (!registry) return std::unexpected(registry.error());
    if (registry->contains("subos") && (*registry)["subos"].contains(std::string(name)))
        return std::unexpected(std::format("subos '{}' already exists", name));
    if (auto dir = mkdir_(luban::subos::HomeView{domain.ownerHome}.subos_root()); !dir) return dir;
    const auto control = luban::subos::HomeView{domain.ownerHome}.instance(name);
    std::error_code ec;
    if (!fs::create_directory(control, ec) || ec)
        return std::unexpected(control.string() + ": control instance conflict; produced domain retained");
    for (const auto& path : {domain.ownerHome / "config", domain.ownerHome / "config/subos",
                             luban::subos::HomeView{domain.ownerHome}.config_dir(name)})
        if (auto dir = mkdir_(path); !dir) return dir;
    const auto file = luban::subos::HomeView{domain.ownerHome}.instance_file(name);
    auto exists = present_(file);
    if (!exists || *exists) return std::unexpected(file.string() + ": control metadata conflict; existing data preserved");
    Json metadata{{"kind", "rootfs"}, {"prefix_domain", Json::parse(prefix_domain::serialize(domain))}};
    if (auto written = write_(file, metadata); !written) return written;
    std::string conflict;
    auto saved = update_home_config(domain.ownerHome, [&](Json& document) {
        if (document.contains("subos") && !document["subos"].is_object()) {
            conflict = "prefix-domain control registry became invalid"; return false;
        }
        if (!document.contains("subos")) document["subos"] = Json::object();
        if (document["subos"].contains(std::string(name))) {
            conflict = "prefix-domain control registry name conflict"; return false;
        }
        document["subos"][std::string(name)] = {{"dir", ""}};
        return true;
    });
    if (!saved) return std::unexpected("cannot record prefix-domain control: " + saved.error());
    if (!conflict.empty()) return std::unexpected(conflict);
    return {};
}
}
