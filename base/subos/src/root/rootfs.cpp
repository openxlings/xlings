module luban.subos.rootfs;

import std;
import nlohmann.json;
import luban.platform;
import luban.journal;
import luban.subos.home_view;

namespace luban::subos::rootfs {

namespace {

// libfoo.so, libfoo.so.1.2 -- and the loader, ld-linux-x86-64.so.2.
bool is_shared_object(std::string_view name) {
    return (name.starts_with("lib") || name.starts_with("ld-"))
        && (name.ends_with(".so") || name.find(".so.") != std::string_view::npos);
}

bool is_executable_entry(const fs::directory_entry& e) {
    std::error_code ec;
    // A link counts as what it names (busybox's applets are links to it).
    if (!e.is_regular_file(ec)) return false;
    const auto perms = e.status(ec).permissions();
    return !ec && (perms & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec))
                      != fs::perms::none;
}

// The directories under share/ that several packages write into (freedesktop
// and the usual tools): a system's, merged file by file.
bool is_shared_share_dir(std::string_view rel) {
    static constexpr std::array<std::string_view, 26> exact{
        "applications", "icons", "icons/hicolor", "fonts", "man", "locale", "wayland-sessions",
        "xsessions", "dbus-1", "bash-completion", "bash-completion/completions", "fish",
        "zsh", "zsh/site-functions", "pkgconfig", "terminfo", "metainfo", "mime", "mime/packages",
        "glib-2.0/schemas", "luban", "luban/checks.d", "licenses",
        // the default terminal (xdg-terminal-exec), and desktop portals
        "xdg-terminals", "xdg-desktop-portal", "xdg-desktop-portal/portals"};
    if (std::ranges::find(exact, rel) != exact.end()) return true;
    const auto under = [&](std::string_view base) { return rel.starts_with(std::string(base) + "/"); };
    // Every level of hicolor and of fonts; a manual section; a language and its
    // LC_MESSAGES; dbus' service and policy directories; fish's vendor dirs;
    // terminfo's first-letter directories.
    if (under("icons/hicolor") || under("fonts") || under("terminfo")) return true;
    if (under("man") && rel.substr(4).find('/') == std::string_view::npos) return true;
    if (under("locale")) return std::ranges::count(rel, '/') <= 2;
    if (under("dbus-1") && rel.substr(7).find('/') == std::string_view::npos) return true;
    if (under("fish") && rel.substr(5).starts_with("vendor_")) return true;
    return rel == "glib-2.0";
}

std::vector<fs::directory_entry> sorted_entries(const fs::path& dir) {
    std::vector<fs::directory_entry> out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return out;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        out.push_back(*it);
    std::ranges::sort(out, {}, [](const fs::directory_entry& e) { return e.path().filename(); });
    return out;
}

std::string utc_now() {
    return std::format("{:%Y-%m-%dT%H:%M:%SZ}",
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

// A link that names a directory is presented as a bind mount, not followed:
// a symbolic link to a directory took `cd` out of the system's paths (into
// the store), and `pwd` said so (design 2026-10-16 L §6.2). The layout's own
// relative links (usr/lib64 -> lib, usr/sbin -> bin) stay links, and so do
// the sources of a machine's state xlings reads from this host, where nothing
// is mounted -- the factory /etc its /etc links name, the sysusers
// declarations -- and every directory of a generation made for a root that
// mounts nothing (an exported tarball, WSL).
bool is_mount_entry(const Link& link, Directories form = Directories::Mounted) {
    if (form == Directories::Linked) return false;
    const auto under = [&](std::string_view dir) { return link.rel == dir || link.rel.starts_with(std::string(dir) + "/"); };
    if (under("usr/share/factory") || under("usr/lib/sysusers.d")) return false;
    std::error_code ec;
    return link.target.is_absolute() && fs::is_directory(link.target, ec);
}

fs::path generation_dir(const fs::path& subos, int k) {
    return subos / std::string(kGenerations) / std::to_string(k);
}

nlohmann::json conflicts_json(const std::vector<Conflict>& cs) {
    auto a = nlohmann::json::array();
    for (auto& c : cs) a.push_back({{"path", c.rel}, {"kept", c.kept}, {"dropped", c.dropped}});
    return a;
}

// The links a generation holds, as "rel\ttarget" lines in order: what makes
// two plans the same generation.
std::string fingerprint(const Plan& p) {
    std::string s;
    for (auto& l : p.links) s += l.rel + "\t" + l.target.generic_string() + "\n";
    return s;
}

std::optional<std::string> read_checked_text(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input)
        return std::nullopt;
    const auto size = static_cast<std::streamoff>(input.tellg());
    if (size < 0 || size > std::numeric_limits<std::streamsize>::max())
        return std::nullopt;
    std::string text(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(text.data(), static_cast<std::streamsize>(text.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        return std::nullopt;
    return text;
}

std::string read_text(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

bool safe_relative_link(const fs::path& path) {
    if (path.empty() || path.is_absolute() || path.lexically_normal() != path) return false;
    for (const auto& part : path)
        if (part == ".." || part == ".") return false;
    return *path.begin() == "usr" && std::distance(path.begin(), path.end()) > 1;
}

// ── durability (ROOT-GEN-DURABLE) ────────────────────────────────────
//
// A generation is published by two renames, and a rename is durable only
// once the directory holding it is flushed -- the entries it publishes, and
// the files they name, before it. `XLINGS_TRACE=durability` prints the
// order, which is what the test of it reads.

void trace_sync(std::string_view what, const fs::path& path) {
    if (luban::journal::trace_enabled("durability")) luban::journal::trace("durability", std::format("{} {}", what, path.string()));
}

void sync_file(const fs::path& path) {
    trace_sync("file", path);
    (void)luban::platform::sync_file(path);
}

void sync_dir(const fs::path& path) {
    trace_sync("dir", path);
    luban::platform::sync_directory(path);
}

class OwnedStage {
private:
    fs::path path_;

public:
    explicit OwnedStage(fs::path path) : path_{std::move(path)} {}
    OwnedStage(OwnedStage&& other) noexcept : path_{std::exchange(other.path_, {})} {}
    OwnedStage(const OwnedStage&) = delete;
    ~OwnedStage() {
        if (path_.empty()) return;
        std::error_code ec;
        fs::remove_all(path_, ec); // subos-remove-all-ok: exclusively created staging directory, never a preexisting path
    }
    const fs::path& path() const { return path_; }

    static std::expected<OwnedStage, std::string> create(const fs::path& parent) {
        std::error_code ec;
        const auto status = fs::symlink_status(parent, ec);
        if (fs::is_symlink(status)) return std::unexpected("staging parent is a symlink: " + parent.string());
        fs::create_directories(parent, ec);
        if (ec) return std::unexpected("cannot create staging parent: " + ec.message());
        static std::atomic<unsigned long long> serial { 0 };
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto path = parent / std::format(".xlings-stage-{}-{}",
                std::chrono::steady_clock::now().time_since_epoch().count(), serial++);
            if (fs::create_directory(path, ec)) return OwnedStage{path};
            if (ec && ec != std::errc::file_exists)
                return std::unexpected("cannot create staging directory: " + ec.message());
        }
        return std::unexpected("cannot reserve staging directory");
    }
};

// Metadata alone is not ownership: every entry must be a recorded projection
// link, its parent directory, or one of the two metadata files we wrote.
bool owned_generation(const fs::path& subos, int generation,
                      std::string* checkedRecords = nullptr) {
    const auto dir = generation_dir(subos, generation);
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(subos / kGenerations, ec)) || ec ||
        !fs::is_directory(fs::symlink_status(dir, ec)) || ec)
        return false;
    for (const auto name : {"generation.json", "links.tsv"})
        if (!fs::is_regular_file(fs::symlink_status(dir / name, ec)) || ec)
            return false;
    const auto manifest = read_checked_text(dir / "generation.json");
    auto contents = read_checked_text(dir / "links.tsv");
    if (!manifest || !contents)
        return false;
    const auto metadata = nlohmann::json::parse(*manifest, nullptr, false);
    if (!metadata.is_object() || !metadata.contains("number") ||
        !metadata["number"].is_number_integer() || metadata["number"] != generation)
        return false;
    std::unordered_map<std::string, fs::path> links;
    std::unordered_set<std::string> directories{"usr"};
    // A generation from 2026.10.16 has mounts.tsv: the records presented as
    // bind mounts are empty directories here, not links.
    std::unordered_set<std::string> mounted;
    if (fs::is_regular_file(fs::symlink_status(dir / "mounts.tsv", ec)) && !ec) {
        const auto mounts = read_checked_text(dir / "mounts.tsv");
        if (!mounts) return false;
        std::istringstream lines(*mounts);
        for (std::string line; std::getline(lines, line);) {
            const auto tab = line.find('\t');
            if (tab == std::string::npos) return false;
            mounted.insert(line.substr(0, tab));
        }
    }
    std::istringstream records(*contents);
    for (std::string line; std::getline(records, line);) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos)
            return false;
        const fs::path rel = line.substr(0, tab);
        if (!safe_relative_link(rel))
            return false;
        const auto key = rel.generic_string();
        if (!links.emplace(key, line.substr(tab + 1)).second)
            return false;
        for (auto slash = key.rfind('/'); slash != std::string::npos;
             slash = key.rfind('/', slash - 1))
            directories.insert(key.substr(0, slash));
    }
    const auto prefix = dir.generic_string() + "/";
    std::size_t seen{0};
    bool sawUsr = false;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path().generic_string();
        if (!path.starts_with(prefix))
            return false;
        const auto rel = path.substr(prefix.size());
        if (const auto link = links.find(rel); link != links.end() && mounted.contains(rel)) {
            // A mount point: an empty directory, nothing in it.
            it.disable_recursion_pending();
            if (!fs::is_directory(it->symlink_status(ec)) || ec || !fs::is_empty(it->path(), ec) || ec)
                return false;
            ++seen;
            continue;
        }
        if (const auto link = links.find(rel); link != links.end()) {
            // read_symlink proves both the entry type and its exact target.
            // Do not follow it even if its directory-entry type changed.
            it.disable_recursion_pending();
            if (fs::read_symlink(it->path(), ec) != link->second || ec)
                return false;
            ++seen;
            continue;
        }
        const auto status = it->symlink_status(ec);
        if (ec)
            return false;
        if (fs::is_directory(status)) {
            if (!directories.contains(rel))
                return false;
            if (rel == "usr")
                sawUsr = true;
        } else if (!fs::is_regular_file(status) ||
                   (rel != "generation.json" && rel != "links.tsv" && rel != "mounts.tsv")) {
            return false;
        }
    }
    if (ec || !sawUsr || seen != links.size())
        return false;
    if (checkedRecords)
        *checkedRecords = std::move(*contents);
    return true;
}

// ── the inventory (ROOT-SWITCH-SCALE) ────────────────────────────────
//
// What `owned_generation` proves by reading every link, recorded once when
// the generation is placed: the change stamp (inode + ctime) of each of its
// directories and of its two record files, and the payloads it links into.
// Adding, removing or replacing an entry changes its directory's ctime, and
// ctime cannot be set back, so equal stamps mean "as placed". It lives beside
// the generation (root.gen/.<k>.inventory), never inside: the tree is
// immutable once placed. Missing or unequal falls back to the full walk.

fs::path inventory_path(const fs::path& subos, int generation) {
    return subos / std::string(kGenerations) / std::format(".{}.inventory", generation);
}

std::string stamp_line(std::string_view kind, std::string_view rel, const luban::platform::ChangeStamp& s) {
    return std::format("{}\t{}\t{}\t{}\t{}\n", kind, rel, s.inode, s.seconds, s.nanoseconds);
}

std::expected<void, std::string> write_inventory(const fs::path& subos, int generation,
                                                 const std::set<fs::path>& directories,
                                                 const std::set<fs::path>& payloads) {
    const auto dir = generation_dir(subos, generation);
    std::string text;
    for (const auto& rel : directories) {
        auto stamp = luban::platform::change_stamp(rel.empty() ? dir : dir / rel);
        if (!stamp) return std::unexpected("cannot stamp " + (dir / rel).string());
        text += stamp_line("dir", rel.generic_string(), *stamp);
    }
    for (const auto* name : {"generation.json", "links.tsv"}) {
        auto stamp = luban::platform::change_stamp(dir / name);
        if (!stamp) return std::unexpected("cannot stamp " + (dir / name).string());
        text += stamp_line("file", name, *stamp);
    }
    for (const auto& payload : payloads) text += std::format("payload\t{}\n", payload.generic_string());
    try {
        luban::platform::write_file_atomic(inventory_path(subos, generation).string(), text);
    } catch (const std::exception& e) {
        return std::unexpected(std::string("cannot write the generation inventory: ") + e.what());
    }
    return {};
}

enum class Inventory { Matches, Differs, Missing };

// `missingPayload` names the first payload the generation links into that
// is gone: the generation is intact and still cannot be used.
Inventory check_inventory(const fs::path& subos, int generation, fs::path* missingPayload = nullptr,
                          bool payloads = true) {
    const auto text = read_checked_text(inventory_path(subos, generation));
    if (!text) return Inventory::Missing;
    const auto dir = generation_dir(subos, generation);
    auto number = [](std::string_view v, auto& out) {
        auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), out);
        return ec == std::errc{} && ptr == v.data() + v.size();
    };
    bool sawDir = false;
    std::string_view rest(*text);
    while (!rest.empty()) {
        const auto eol = rest.find('\n');
        const auto line = rest.substr(0, eol);
        rest = eol == std::string_view::npos ? std::string_view{} : rest.substr(eol + 1);
        if (line.empty()) continue;
        std::array<std::string_view, 5> f{};
        std::size_t n = 0;
        for (std::size_t at = 0; n < f.size();) {
            const auto tab = line.find('\t', at);
            f[n++] = line.substr(at, tab == std::string_view::npos ? std::string_view::npos : tab - at);
            if (tab == std::string_view::npos) break;
            at = tab + 1;
        }
        if (n == 2 && f[0] == "payload") {
            // One lstat: a payload root is a directory, never a link.
            if (payloads && !luban::platform::change_stamp(fs::path(f[1]))) {
                if (missingPayload) *missingPayload = fs::path(f[1]);
                return Inventory::Differs;
            }
            continue;
        }
        if (n != 5 || (f[0] != "dir" && f[0] != "file")) return Inventory::Differs;
        luban::platform::ChangeStamp want;
        if (!number(f[2], want.inode) || !number(f[3], want.seconds) || !number(f[4], want.nanoseconds))
            return Inventory::Differs;
        const auto have = luban::platform::change_stamp(f[1].empty() ? dir : dir / fs::path(f[1]));
        if (!have || *have != want) return Inventory::Differs;
        sawDir |= f[0] == "dir" && f[1].empty();
    }
    return sawDir ? Inventory::Matches : Inventory::Differs;
}

// Every payload generation `generation` links into still exists.
std::optional<fs::path> missing_payload(const fs::path& subos, int generation) {
    const auto text = read_checked_text(generation_dir(subos, generation) / "links.tsv");
    if (!text) return std::nullopt;
    std::set<fs::path> seen;
    std::istringstream records(*text);
    for (std::string line; std::getline(records, line);) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const auto root = payload_root(line.substr(tab + 1));
        if (!root || !seen.insert(*root).second) continue;
        std::error_code ec;
        if (!fs::exists(*root, ec)) return *root;
    }
    return std::nullopt;
}

}  // namespace

// ── plan ─────────────────────────────────────────────────────────────

Plan plan(const Inputs& in) {
    Plan p;
    std::map<std::string, std::size_t> claimed;   // rel -> index in p.links
    auto claim = [&](std::string rel, fs::path target, std::string from) {
        if (auto it = claimed.find(rel); it != claimed.end()) {
            auto& kept = p.links[it->second];
            // The same file reached another way (lib64 -> lib, a sysroot link
            // into the payload) is not a conflict.
            std::error_code ec;
            if (kept.target != target && !fs::equivalent(kept.target, target, ec))
                p.conflicts.push_back({rel, kept.from, from});
            return;
        }
        // A link never has a link above or below it: a directory claimed whole
        // and a file claimed inside it would make a generation that cannot be
        // committed. The first claim keeps the name; the other is a conflict.
        for (auto parent = fs::path(rel).parent_path(); !parent.empty(); parent = parent.parent_path()) {
            if (auto above = claimed.find(parent.generic_string()); above != claimed.end()) {
                p.conflicts.push_back({rel, p.links[above->second].from, from});
                return;
            }
        }
        const auto below = claimed.lower_bound(rel + "/");
        if (below != claimed.end() && below->first.starts_with(rel + "/")) {
            p.conflicts.push_back({rel, p.links[below->second].from, from});
            return;
        }
        claimed.emplace(rel, p.links.size());
        p.links.push_back({std::move(rel), std::move(target), std::move(from)});
    };

    // A package's share/ (design 2026-10-16 L §6.4). Where several packages
    // write into one directory -- launcher entries, the hicolor icons, fonts,
    // manuals, translations, completions, terminfo -- the directory is the
    // system's and its files are linked one by one; any other directory
    // belongs to one package and is claimed whole (presented as a bind mount).
    // Before, nothing of a payload's share/ reached /usr/share: a desktop's
    // launcher was empty and it had no cursor theme.
    std::function<void(const fs::path&, const std::string&, const std::string&)> claim_share;
    claim_share = [&](const fs::path& dir, const std::string& under, const std::string& from) {
        for (auto& e : sorted_entries(dir)) {
            const auto name = e.path().filename().string();
            const auto rel = under.empty() ? name : under + "/" + name;
            std::error_code ec;
            if (e.is_directory(ec) && is_shared_share_dir(rel)) claim_share(e.path(), rel, from);
            else claim("usr/share/" + rel, e.path(), from);
        }
    };

    // Trees several packages may write into (a package's lib/<dir>, its
    // libexec/; design 2026-10-18 §4.6): a name only one package has is
    // claimed whole -- a bundle's libexec/<name>/ is its own -- and a name
    // several have is merged one level down, the same way, so files meet only
    // where they must (and a clash is a conflict, reported). Upstream programs
    // that name /usr/lib/<dir> or /usr/libexec find them in a system.
    std::function<void(const std::string&, const std::vector<std::pair<fs::path, std::string>>&)> claim_tree;
    claim_tree = [&](const std::string& under, const std::vector<std::pair<fs::path, std::string>>& dirs) {
        std::map<std::string, std::vector<std::pair<fs::path, std::string>>> by_name;
        for (const auto& [dir, from] : dirs)
            for (auto& e : sorted_entries(dir)) by_name[e.path().filename().string()].emplace_back(e.path(), from);
        for (const auto& [name, have] : by_name) {
            std::error_code ec;
            const bool all_dirs = std::ranges::all_of(have, [&](const auto& h) {
                return fs::is_directory(h.first, ec) && !fs::is_symlink(h.first, ec); });
            if (have.size() > 1 && all_dirs) claim_tree(under + "/" + name, have);
            else for (const auto& [path, from] : have) claim(under + "/" + name, path, from);
        }
    };

    // Fixed shape of a merged /usr; claimed first so nothing takes the names.
    claim("usr/lib64", "lib", "layout");
    claim("usr/sbin", "bin", "layout");
    for (auto& [rel, target] : in.runtime) claim(std::string(kRuntimeDir) + "/" + rel, target, "runtime");

    for (auto& prog : in.programs) claim("usr/bin/" + prog.name, prog.target, "program");
    for (auto& lib : in.libraries) claim("usr/lib/" + lib.name, lib.target, "library");

    for (auto& payload : in.payloads) {
        const auto who = payload.generic_string();
        for (auto sub : {"bin", "sbin"}) {
            for (auto& e : sorted_entries(payload / sub))
                if (is_executable_entry(e))
                    claim("usr/bin/" + e.path().filename().string(), e.path(), who);
        }
        // A kernel package's modules (and its vmlinuz, the systemd layout):
        // usr/lib/modules/<version>.
        for (auto& e : sorted_entries(payload / "lib" / "modules"))
            claim("usr/lib/modules/" + e.path().filename().string(), e.path(), who);
        for (auto sub : {"lib", "lib64"}) {
            for (auto& e : sorted_entries(payload / sub)) {
                const auto name = e.path().filename().string();
                std::error_code ec;
                if (is_shared_object(name) && !e.is_directory(ec))
                    claim("usr/lib/" + name, e.path(), who);
            }
        }
        claim_share(payload / "share", {}, who);
    }

    if (!in.sysroot_lib.empty()) {
        for (auto& e : sorted_entries(in.sysroot_lib))
            claim("usr/lib/" + e.path().filename().string(), e.path(), "sysroot");
    }
    claim_share(in.sysroot_share, {}, "sysroot");
    if (!in.sysroot_usr.empty()) {
        for (auto& e : sorted_entries(in.sysroot_usr)) {
            const auto name = e.path().filename().string();
            std::error_code ec;
            if (name == "lib" && e.is_directory(ec)) {
                for (auto& l : sorted_entries(e.path()))
                    claim("usr/lib/" + l.path().filename().string(), l.path(), "sysroot");
            } else if (name == "share" && e.is_directory(ec)) {
                claim_share(e.path(), {}, "sysroot");
            } else if (name != "bin" && name != "sbin" && name != "lib64") {
                claim("usr/" + name, e.path(), "sysroot");
            }
        }
    }
    // After the sysroot, whose names it keeps.
    {
        std::vector<std::pair<fs::path, std::string>> lib_dirs, libexec;
        for (auto& payload : in.payloads) {
            const auto who = payload.generic_string();
            for (auto& e : sorted_entries(payload / "lib")) {
                std::error_code ec;
                if (e.is_directory(ec) && !e.is_symlink(ec) && e.path().filename() != "modules")
                    lib_dirs.emplace_back(e.path(), who);
            }
            std::error_code ec;
            if (fs::is_directory(payload / "libexec", ec)) libexec.emplace_back(payload / "libexec", who);
        }
        // lib/<dir>: each a tree under usr/lib (the libraries at lib/ itself are above).
        std::map<std::string, std::vector<std::pair<fs::path, std::string>>> by_dir;
        for (const auto& [dir, who] : lib_dirs) by_dir[dir.filename().string()].emplace_back(dir, who);
        for (const auto& [name, have] : by_dir) {
            if (have.size() == 1) claim("usr/lib/" + name, have.front().first, have.front().second);
            else claim_tree("usr/lib/" + name, have);
        }
        claim_tree("usr/libexec", libexec);
    }
    return p;
}

// ── generations ──────────────────────────────────────────────────────

std::vector<int> generations(const fs::path& subos) {
    std::vector<int> out;
    for (auto& e : sorted_entries(subos / std::string(kGenerations))) {
        const auto name = e.path().filename().string();
        int k = 0;
        auto [ptr, ec] = std::from_chars(name.data(), name.data() + name.size(), k);
        if (ec == std::errc{} && ptr == name.data() + name.size() && k > 0) out.push_back(k);
    }
    std::ranges::sort(out);
    return out;
}

std::optional<int> current(const fs::path& subos) {
    std::error_code ec;
    const auto target = luban::platform::read_symlink(subos / std::string(kPointer), ec);
    if (ec) return std::nullopt;
    const auto name = target.filename().string();
    int k = 0;
    auto [ptr, err] = std::from_chars(name.data(), name.data() + name.size(), k);
    if (err != std::errc{} || ptr != name.data() + name.size() || k <= 0
        || target != fs::path(kGenerations) / std::to_string(k)) return std::nullopt;
    return k;
}

fs::path usr_of(const fs::path& subos) { return subos / std::string(kPointer) / "usr"; }

std::optional<GenerationInfo> info(const fs::path& subos, int generation) {
    auto j = nlohmann::json::parse(read_text(generation_dir(subos, generation) / "generation.json"),
                                   nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    try {
        GenerationInfo g;
        g.number = generation;
        g.created = j.value("created", "");
        g.reason = j.value("reason", "");
        g.links = j.value("links", std::size_t{0});
        const auto conflicts = j.value("conflicts", nlohmann::json::array());
        if (!conflicts.is_array()) return std::nullopt;
        for (const auto& c : conflicts)
            g.conflicts.push_back({c.value("path", ""), c.value("kept", ""), c.value("dropped", "")});
        return g;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

std::expected<void, std::string> switch_to(const fs::path& subos, int generation, Flush flush, Verify verify) {
    const bool payloads = verify == Verify::TreeAndPayloads;
    std::error_code ec;
    fs::path gone;
    switch (check_inventory(subos, generation, &gone, payloads)) {
    case Inventory::Matches: break;
    case Inventory::Differs:
        if (!gone.empty())
            return std::unexpected(std::format("generation {} links into {}, which is gone; reinstall it "
                                               "or choose another generation", generation, gone.string()));
        [[fallthrough]];
    case Inventory::Missing:
        if (!owned_generation(subos, generation))
            return std::unexpected(std::format("generation {} is absent or is not an intact projection", generation));
        if (auto missing = payloads ? missing_payload(subos, generation) : std::nullopt)
            return std::unexpected(std::format("generation {} links into {}, which is gone; reinstall it "
                                               "or choose another generation", generation, missing->string()));
    }
    const auto pointer = subos / std::string(kPointer);
    const auto status = fs::symlink_status(pointer, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return std::unexpected("cannot inspect root pointer: " + ec.message());
    if (fs::exists(status) && !fs::is_symlink(status))
        return std::unexpected("root pointer is not a symlink; it is left alone");
    auto scratch = OwnedStage::create(subos);
    if (!scratch) return std::unexpected(scratch.error());
    const auto staged = scratch->path() / "pointer";
    fs::create_directory_symlink(fs::path(kGenerations) / std::to_string(generation), staged, ec);
    if (ec) return std::unexpected("cannot stage root pointer: " + ec.message());
    fs::rename(staged, pointer, ec);
    if (ec) return std::unexpected("cannot move root pointer: " + ec.message());
    if (flush == Flush::Durable) sync_dir(subos);
    return {};
}

std::expected<int, std::string> commit(const fs::path& subos, const Plan& p, std::string_view reason, Directories form) {
    std::set<fs::path> names;
    for (const auto& link : p.links) {
        const fs::path rel = link.rel;
        if (!safe_relative_link(rel) || !names.insert(rel).second)
            return std::unexpected("invalid projection path: " + link.rel);
        if (link.rel.find_first_of("\t\n\r") != std::string::npos
            || link.target.generic_string().find_first_of("\t\n\r") != std::string::npos)
            return std::unexpected("projection path cannot contain record separators");
    }
    for (const auto& rel : names)
        for (auto parent = rel.parent_path(); !parent.empty(); parent = parent.parent_path())
            if (names.contains(parent)) return std::unexpected("projection link has a link as parent: " + rel.string());
    const auto gens = generations(subos);
    const auto now = current(subos);
    const auto print = fingerprint(p);
    if (now) {
        std::string checkedRecords;
        if (check_inventory(subos, *now) == Inventory::Matches) {
            if (auto text = read_checked_text(generation_dir(subos, *now) / "links.tsv")) checkedRecords = *text;
        } else if (!owned_generation(subos, *now, &checkedRecords)) {
            checkedRecords.clear();
        }
        // The same records in the same form: a generation from before mounts.tsv
        // (or with other directories mounted) is made again, once.
        std::string wanted;
        for (const auto& link : p.links)
            if (is_mount_entry(link, form)) wanted += link.rel + "\t" + link.target.generic_string() + "\n";
        const auto had = read_checked_text(generation_dir(subos, *now) / "mounts.tsv").value_or(std::string{});
        if (!checkedRecords.empty() && checkedRecords == print && wanted == had) return *now;
    }
    if (!gens.empty() && gens.back() == std::numeric_limits<int>::max())
        return std::unexpected("generation numbers are exhausted");
    const int next = gens.empty() ? 1 : gens.back() + 1;
    const auto dir = generation_dir(subos, next);
    auto scratch = OwnedStage::create(subos / std::string(kGenerations));
    if (!scratch) return std::unexpected(scratch.error());
    const auto staging = scratch->path() / "generation";
    std::error_code ec;
    fs::create_directories(staging / "usr", ec);
    if (ec) return std::unexpected("cannot create generation: " + ec.message());
    std::string mountRecords;
    for (const auto& link : p.links) {
        const auto at = staging / link.rel;
        fs::create_directories(at.parent_path(), ec);
        if (ec) return std::unexpected("cannot create projection directory: " + ec.message());
        if (is_mount_entry(link, form)) {
            fs::create_directory(at, ec);
            if (ec) return std::unexpected(std::format("cannot make mount point {}: {}", link.rel, ec.message()));
            mountRecords += link.rel + "\t" + link.target.generic_string() + "\n";
            continue;
        }
        fs::create_symlink(link.target, at, ec);
        if (ec) return std::unexpected(std::format("cannot link {}: {}", link.rel, ec.message()));
    }
    {
        std::ofstream records(staging / "links.tsv", std::ios::binary);
        records << print;
        records.close();
        if (!mountRecords.empty()) {
            std::ofstream mounts(staging / "mounts.tsv", std::ios::binary);
            mounts << mountRecords;
            mounts.close();
            if (!mounts) return std::unexpected("cannot write generation mounts");
        }
        nlohmann::json metadata{{"number", next}, {"created", utc_now()}, {"reason", std::string(reason)},
                               {"links", p.links.size()}, {"conflicts", conflicts_json(p.conflicts)}};
        std::ofstream manifest(staging / "generation.json");
        manifest << metadata.dump(2) << "\n";
        manifest.close();
        if (!records || !manifest) return std::unexpected("cannot write generation metadata");
    }
    // Durable before it is published: the records, then every directory the
    // links were created in, deepest first.
    std::set<fs::path> directories{fs::path{}, fs::path{"usr"}};
    std::set<fs::path> payloads;
    for (const auto& link : p.links) {
        for (auto parent = fs::path(link.rel).parent_path(); !parent.empty(); parent = parent.parent_path())
            directories.insert(parent);
        if (auto root = payload_root(link.target)) payloads.insert(*root);
    }
    for (const auto& link : p.links)
        if (is_mount_entry(link, form)) directories.insert(link.rel);
    sync_file(staging / "links.tsv");
    if (!mountRecords.empty()) sync_file(staging / "mounts.tsv");
    sync_file(staging / "generation.json");
    std::vector<fs::path> deepest(directories.begin(), directories.end());
    std::ranges::sort(deepest, std::greater<>{}, [](const fs::path& d) {
        return std::ranges::distance(d.begin(), d.end());
    });
    for (const auto& d : deepest) sync_dir(d.empty() ? staging : staging / d);
    if (auto placed = luban::platform::rename_no_replace(staging, dir); !placed)
        return std::unexpected(std::format("cannot place generation {}: {}", next, placed.error()));
    sync_dir(subos / std::string(kGenerations));
    if (auto inventory = write_inventory(subos, next, directories, payloads); !inventory)
        trace_sync("inventory-skipped", inventory_path(subos, next));   // the full check still works
    if (auto sw = switch_to(subos, next, Flush::Durable, Verify::Tree); !sw) return std::unexpected(sw.error());
    return next;
}

std::expected<std::vector<fs::path>, std::string> linked_targets(const fs::path& subos, int generation) {
    const auto file = generation_dir(subos, generation) / "links.tsv";
    const auto text = read_checked_text(file);
    if (!text) return std::unexpected(file.string() + ": cannot be read");
    std::vector<fs::path> out;
    std::istringstream records(*text);
    for (std::string line; std::getline(records, line);) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) return std::unexpected(file.string() + ": malformed record");
        out.emplace_back(line.substr(tab + 1));
    }
    return out;
}

std::vector<std::pair<fs::path, fs::path>> mounts_of(const fs::path& generationDir) {
    std::vector<std::pair<fs::path, fs::path>> out;
    const auto text = read_checked_text(generationDir / "mounts.tsv");
    if (!text) return out;
    std::istringstream records(*text);
    for (std::string line; std::getline(records, line);) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const fs::path rel = line.substr(0, tab);
        if (!safe_relative_link(rel)) continue;
        out.emplace_back(rel, fs::path(line.substr(tab + 1)));
    }
    // Shallowest first: a mount is made before what is mounted inside it.
    std::ranges::stable_sort(out, {}, [](const auto& m) { return std::ranges::distance(m.first.begin(), m.first.end()); });
    return out;
}

std::expected<void, std::string> validate_generation(const fs::path& subos, int generation) {
    if (generation <= 0 || !owned_generation(subos, generation))
        return std::unexpected(generation_dir(subos, generation).string()
            + ": projection is incomplete, modified, or not owned by xlings");
    return {};
}

std::vector<int> prune(const fs::path& subos, std::size_t keep, std::span<const int> pinned) {
    std::vector<int> removed;
    auto gens = generations(subos);
    const auto now = current(subos);
    std::error_code pointerError;
    const auto pointer = fs::symlink_status(subos / std::string(kPointer), pointerError);
    if (!now && (fs::exists(pointer) || (pointerError && pointerError != std::errc::no_such_file_or_directory)))
        return removed;
    std::size_t kept = 0;
    for (auto it = gens.rbegin(); it != gens.rend(); ++it) {
        const int k = *it;
        if (now && k == *now) continue;
        if (std::ranges::find(pinned, k) != pinned.end()) continue;
        if (kept < keep) { ++kept; continue; }
        if (!owned_generation(subos, k)) continue;
        std::error_code ec;
        fs::remove_all(generation_dir(subos, k), ec); // subos-remove-all-ok: intact manifest and complete inventory prove derived generation ownership
        if (!ec) {
            fs::remove(inventory_path(subos, k), ec);
            removed.push_back(k);
        }
    }
    std::ranges::sort(removed);
    return removed;
}

// ── a root tree ──────────────────────────────────────────────────────

std::expected<void, std::string> lay_out(const fs::path& root, const fs::path& usr_target,
                                         const fs::path& home, UsrForm form) {
    std::error_code ec;
    auto machine = luban::platform::machine_etc::Directory::open(root, true);
    if (!machine) return std::unexpected(machine.error());

    const auto usr = root / "usr";
    if (form == UsrForm::Mount) {
        // /usr is a mount point (design 2026-10-16 L §6.2): whoever presents
        // the root -- the sandbox, a machine's agent, stage-0 -- mounts the
        // generation there. What it is the generation of is recorded beside
        // the root's other xlings state; a /usr link from before is replaced.
        if (fs::is_symlink(usr, ec)) {
            fs::remove(usr, ec);
            if (ec) return std::unexpected(std::format("cannot replace the link {}: {}", usr.string(), ec.message()));
        }
        // A /usr with content is a generation mounted there already when the
        // root records one (stage-0 again after `boot --now`, a refresh of a
        // running machine): what is mounted next goes over it.
        const bool mounted = fs::is_regular_file(root / std::string(kUsrRecord), ec);
        if (!fs::exists(fs::symlink_status(usr, ec))) {
            fs::create_directory(usr, ec);
            if (ec) return std::unexpected(std::format("cannot make {}: {}", usr.string(), ec.message()));
        } else if (!fs::is_directory(fs::symlink_status(usr, ec)) || (!mounted && !fs::is_empty(usr, ec))) {
            return std::unexpected(std::format("{} has content of its own; it is left alone", usr.string()));
        }
        auto etc = machine->ensure_directory("etc/xlings");
        if (!etc) return std::unexpected(etc.error());
        if (!*etc) return std::unexpected("root directory is blocked by a user file: " + (root / "etc/xlings").string());
        try {
            luban::platform::write_file_atomic((root / std::string(kUsrRecord)).string(), usr_target.generic_string() + "\n");
        } catch (const std::exception& error) {
            return std::unexpected(std::format("cannot record {}: {}", (root / std::string(kUsrRecord)).string(), error.what()));
        }
    } else if (fs::is_directory(fs::symlink_status(usr, ec)) && fs::is_empty(usr, ec)) {
        // A root laid out for mounting, exported for an init that does not
        // mount (a tar, WSL): its /usr becomes the link again.
        fs::remove(usr, ec);
        fs::create_directory_symlink(usr_target, usr, ec);
        if (ec) return std::unexpected(std::format("cannot link {}: {}", usr.string(), ec.message()));
    } else if (fs::is_symlink(usr, ec)) {
        if (fs::read_symlink(usr, ec) != usr_target) {
            auto scratch = OwnedStage::create(root);
            if (!scratch) return std::unexpected(scratch.error());
            const auto staged = scratch->path() / "usr";
            fs::create_directory_symlink(usr_target, staged, ec);
            if (!ec) fs::rename(staged, usr, ec);
            if (ec) return std::unexpected(std::format("cannot repoint {}: {}", usr.string(), ec.message()));
        }
    } else if (!fs::exists(usr, ec)) {
        fs::create_directory_symlink(usr_target, usr, ec);
        if (ec) return std::unexpected(std::format("cannot link {}: {}", usr.string(), ec.message()));
    } else if (form == UsrForm::Link) {
        return std::unexpected(std::format("{} is a directory, not a projection; it is left alone",
                                           usr.string()));
    }
    // A linked /usr says what it presents itself; a record of a mount it is
    // not (copied with a machine's /etc) would only mislead a reader.
    if (form == UsrForm::Link) fs::remove(root / std::string(kUsrRecord), ec);

    for (auto [name, target] : {std::pair{"bin", "usr/bin"}, std::pair{"sbin", "usr/bin"},
                                std::pair{"lib", "usr/lib"}, std::pair{"lib64", "usr/lib64"}}) {
        const auto at = root / name;
        const auto status = fs::symlink_status(at, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            return std::unexpected("cannot inspect root entry: " + ec.message());
        if (!fs::exists(status)) {
            fs::create_directory_symlink(target, at, ec);
            if (ec) return std::unexpected("cannot create merged-usr link: " + ec.message());
        }
    }
    for (auto d : {"etc", "var/tmp", "var/log", "var/lib", "var/cache", "home", "srv", "tmp", "proc",
                   "sys", "dev", "run", "mnt", "opt", "root"}) {
        std::optional<unsigned> mode;
        if (std::string_view(d) == "root") mode = 0700;
        else if (std::string_view(d) == "tmp" || std::string_view(d) == "var/tmp") mode = 01777;
        auto directory = machine->ensure_directory(d, mode);
        if (!directory) return std::unexpected(directory.error());
        if (!*directory) return std::unexpected("root directory is blocked by a user file: " + (root / d).string());
    }
    if (!home.empty()) {
        auto directory = machine->ensure_directory(home.relative_path());
        if (!directory) return std::unexpected(directory.error());
        if (!*directory) return std::unexpected("system home mount point is blocked by a user file: " + home.string());
    }
    return {};
}

int layout_of(const fs::path& root) {
    std::error_code ec;
    const auto usr = fs::symlink_status(root / "usr", ec);
    if (ec || !fs::exists(usr)) return 0;
    if (fs::is_symlink(usr)) return 1;
    return fs::is_directory(usr) ? kLayout : 0;
}

std::optional<fs::path> usr_target_of(const fs::path& root) {
    std::error_code ec;
    if (fs::is_symlink(root / "usr", ec)) {
        auto target = fs::read_symlink(root / "usr", ec);
        if (!ec) return target;
    }
    std::ifstream in(root / std::string(kUsrRecord));
    std::string line;
    if (in && std::getline(in, line) && !line.empty()) return fs::path(line);
    return std::nullopt;
}

fs::path presented_usr(const fs::path& root) {
    std::error_code ec;
    const auto usr = root / "usr";
    if (fs::is_symlink(usr, ec)) return usr;
    if (fs::is_directory(usr, ec) && !fs::is_empty(usr, ec)) return usr;
    if (root.filename() == kTree) return usr_of(root.parent_path());
    return usr;
}

std::expected<void, std::string> mount_usr(const fs::path& root, const fs::path& subos) {
    std::error_code ec;
    const auto usr = root / "usr";
    if (fs::is_symlink(usr, ec)) return {};   // a root laid out as a link: nothing to mount
    const auto generation = fs::canonical(usr_of(subos), ec);
    if (ec) return std::unexpected(std::format("{}: no current generation: {}", subos.string(), ec.message()));
    if (!luban::platform::bind_mount(generation, usr))
        return std::unexpected(std::format("cannot mount {} on {}", generation.string(), usr.string()));
    for (const auto& [rel, target] : mounts_of(generation.parent_path())) {
        const auto source = fs::canonical(target, ec);
        if (ec) return std::unexpected(std::format("{}: {}", target.string(), ec.message()));
        if (!luban::platform::bind_mount(source, root / rel))
            return std::unexpected(std::format("cannot mount {} on {}", source.string(), (root / rel).string()));
    }
    return {};
}

fs::path in_root(const fs::path& root, const fs::path& absolute) {
    const auto rel = absolute.relative_path();
    if (rel.empty()) return root;
    auto it = rel.begin();
    const auto first = it->string();
    fs::path rest;
    for (++it; it != rel.end(); ++it) rest /= *it;
    if (first == "usr") return presented_usr(root) / rest;
    if (first == "bin" || first == "sbin") return presented_usr(root) / "bin" / rest;
    if (first == "lib" || first == "lib64") return presented_usr(root) / first / rest;
    return root / rel;
}

std::optional<std::string> host_of(const fs::path& root, const fs::path& home) {
    const auto recorded = usr_target_of(root);
    if (!recorded) return std::nullopt;
    const auto target = *recorded;
    // <home>/subos/<name>/root/usr
    const auto rel = target.lexically_relative(luban::subos::HomeView{home}.subos_root());
    auto it = rel.begin();
    if (rel.empty() || it == rel.end() || it->string() == "..") return std::nullopt;
    const auto name = it->string();
    if (++it == rel.end() || it->string() != kPointer) return std::nullopt;
    if (++it == rel.end() || it->string() != "usr" || ++it != rel.end()) return std::nullopt;
    return name;
}

std::optional<int> running_projection(const fs::path& root, const fs::path& scope) {
    std::error_code ec;
    if (!fs::is_symlink(root / "usr", ec)) {
        // A mounted /usr: the generation it is, by identity (a bind mount is
        // the same directory).
        for (const int generation : generations(scope)) {
            ec.clear();
            if (fs::equivalent(root / "usr", generation_dir(scope, generation) / "usr", ec) && !ec)
                return generation;
        }
        return std::nullopt;
    }
    const auto target = luban::platform::read_symlink(root / "usr", ec);
    if (ec || !target.is_absolute() || target.filename() != "usr") return std::nullopt;
    const auto parent = target.parent_path();
    fs::path owner;
    if (parent.filename() == kPointer) owner = parent.parent_path();
    else if (parent.parent_path().filename() == kGenerations) {
        const auto text = parent.filename().string();
        int generation = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), generation);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || generation <= 0)
            return std::nullopt;
        owner = parent.parent_path().parent_path();
    } else return std::nullopt;
    if (owner != scope && (!fs::equivalent(owner, scope, ec) || ec)) return std::nullopt;
    for (const int generation : generations(scope)) {
        ec.clear();
        if (fs::equivalent(root / "usr", generation_dir(scope, generation) / "usr", ec) && !ec)
            return generation;
    }
    return std::nullopt;
}

std::optional<fs::path> payload_root(const fs::path& p) {
    fs::path root;
    int after = -1;
    for (const auto& part : p) {
        root /= part;
        if (after >= 0 && ++after == 2) return root;
        if (after < 0 && part == "xpkgs") after = 0;
    }
    return std::nullopt;
}

}  // namespace luban::subos::rootfs
