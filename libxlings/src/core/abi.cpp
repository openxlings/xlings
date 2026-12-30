module xlings.core.abi;

import std;
import nlohmann.json;
import luban.platform;
import mcpplibs.os;
import luban.journal;
import xlings.core.version_order;
import xlings.core.home;
import xlings.core.home_config;
import xlings.core.home_identity;
import xlings.core.home.domain_producer_source;

namespace xlings::abi {

namespace {

// `<ns>-x-<name>` store directories of the runtime packages.
std::optional<std::string> runtime_package_of_(const std::string& storeName) {
    for (const auto* p : {"glibc", "musl", "gcc-runtime"})
        if (storeName.ends_with(std::string("-x-") + p)) return std::string(p);
    return std::nullopt;
}

// "<namespace>:<name>@<version>" of a record: {"<namespace>:<name>", "<name>", "<version>"}.
struct Identity { std::string identity, name, version; };
Identity identity_of_(std::string_view recorded) {
    Identity out;
    const auto at = recorded.rfind('@');
    out.identity = std::string(recorded.substr(0, at));
    if (at != std::string_view::npos) out.version = std::string(recorded.substr(at + 1));
    const auto colon = out.identity.find(':');
    out.name = colon == std::string::npos ? out.identity : out.identity.substr(colon + 1);
    return out;
}

nlohmann::json record_at_(const fs::path& payload) {
    const auto text = luban::platform::read_file(payload / ".xlings-resolution.json");
    if (!text) return nlohmann::json::object();
    auto doc = nlohmann::json::parse(*text, nullptr, false);
    return doc.is_object() ? doc : nlohmann::json::object();
}

// The family a payload's record states it provides.
std::optional<Family> stated_family_(const fs::path& payload) {
    std::error_code ec;
    if (fs::exists(payload / ".xlings-failed", ec)) return std::nullopt;
    const auto record = record_at_(payload);
    const auto runtime = record.find("runtime");
    if (runtime == record.end() || !runtime->is_object()) return std::nullopt;
    const auto of = identity_of_(record.value("package", std::string{}));
    const auto word = runtime->value("abi", std::string{});
    if (of.name.empty() || !states_family(of.name, word)) return std::nullopt;
    const auto dirs = runtime->value("libdirs", std::vector<std::string>{});
    const auto libdir = payload / (dirs.empty() ? std::string("lib") : dirs.front());
    if (!fs::is_directory(libdir, ec)) return std::nullopt;
    return Family{word, {of.name, of.version, payload, {}, libdir.lexically_normal(), of.identity}, std::nullopt, true};
}

bool newer_(const Provider& a, const Provider& b) {
    return version_order::compare(a.version, b.version) == std::strong_ordering::greater;
}

// Which of a family's providers: the pinned package, at its pinned version; else the one the home is bound to
// (`current`, so that installing another never switches it); else the official index's package before
// another's, then the first by identity. Its newest version.
const Family& chosen_(const std::vector<Family>& providers, const std::map<std::string, std::string>& pinned,
                      std::string_view current) {
    const auto rank = [&](const Family& f) {
        const auto pin = pinned.find(f.libc.package);
        const int order = pin != pinned.end() ? (pin->second == f.libc.version ? 0 : 1)
                        : f.libc.identity == current ? 2
                        : f.libc.identity.starts_with("xim:") ? 3 : 4;
        return std::pair{order, std::string_view(f.libc.identity)};
    };
    return *std::ranges::min_element(providers, [&](const Family& a, const Family& b) {
        const auto left = rank(a), right = rank(b);
        if (left != right) return left < right;
        return newer_(a.libc, b.libc);
    });
}

nlohmann::json previous_families_(const fs::path& home) {
    nlohmann::json previous = nlohmann::json::object();
    if (std::ifstream in(home / "abi.json"); in) {
        auto doc = nlohmann::json::parse(in, nullptr, false);
        if (doc.is_object() && doc.contains("families")) previous = doc["families"];
    }
    return previous;
}

std::string arch_of_loader_(std::string_view name) {
    // ld-linux-x86-64.so.2 / ld-linux-aarch64.so.1 / ld-musl-x86_64.so.1
    if (name.find("x86-64") != std::string_view::npos || name.find("x86_64") != std::string_view::npos) return "x86_64";
    if (name.find("aarch64") != std::string_view::npos) return "aarch64";
    return {};
}

}  // namespace

bool is_cxx_runtime(std::string_view package) { return package == "gcc-runtime"; }
bool is_runtime(std::string_view package) {
    return package == "glibc" || package == "musl" || is_cxx_runtime(package);
}

bool states_family(std::string_view package, std::string_view word) {
    if (word.empty() || word.front() == '.' || is_runtime(package)) return false;
    if (word.starts_with("linux-") && (word.ends_with("-glibc") || word.ends_with("-musl"))) return false;
    return std::ranges::all_of(word, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '+';
    });
}

std::vector<Family> stated_by(std::span<const fs::path> payloads) {
    std::map<std::string, Family> found;
    const auto take = [&](const fs::path& payload) {
        auto family = stated_family_(payload);
        if (!family) return;
        const auto [it, fresh] = found.try_emplace(family->tag, *family);
        if (!fresh && newer_(family->libc, it->second.libc)) it->second = std::move(*family);
    };
    for (const auto& payload : payloads) {
        take(payload);
        const auto record = record_at_(payload);
        if (const auto deps = record.find("deps"); deps != record.end() && deps->is_array())
            for (const auto& d : *deps)
                if (d.is_object() && d.value("source", std::string{}) == "scope")
                    take(d.value("install_dir", std::string{}));
    }
    std::vector<Family> out;
    for (auto& [tag, family] : found) out.push_back(std::move(family));
    return out;
}

bool provides_family(const fs::path& home, std::string_view package) {
    const auto text = luban::platform::read_file(home / "abi.json");
    if (!text) return false;
    const auto doc = nlohmann::json::parse(*text, nullptr, false);
    if (!doc.is_object() || !doc.contains("families") || !doc["families"].is_object()) return false;
    return std::ranges::any_of(doc["families"], [&](const nlohmann::json& family) {
        return family.is_object() && identity_of_(family.value("provider", std::string{})).name == package;
    });
}

std::optional<Provider> provider_at(std::string_view package, std::string_view version, const fs::path& payload) {
    if (!is_runtime(package)) return std::nullopt;
    Provider p{std::string(package), std::string(version), payload, {}, {}};
    std::error_code ec;
    for (const auto* sub : {"lib64", "lib"}) {
        const auto dir = payload / sub;
        if (!fs::is_directory(dir, ec)) continue;
        if (is_cxx_runtime(package)) {
            if (fs::exists(dir / "libstdc++.so.6", ec) || fs::exists(dir / "libgcc_s.so.1", ec)) {
                p.libdir = dir;
                return p;
            }
            continue;
        }
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().string();
            if ((name.starts_with("ld-linux") || name.starts_with("ld-musl")) && name.find(".so") != std::string::npos) {
                p.loader = it->path();
                p.libdir = dir;
                return p;
            }
        }
    }
    return std::nullopt;
}

std::optional<Family> family_of(const Provider& libc) {
    if (libc.loader.empty()) return std::nullopt;
    const auto name = libc.loader.filename().string();
    const auto arch = arch_of_loader_(name);
    if (arch.empty()) return std::nullopt;
    return Family{std::format("linux-{}-{}", arch, libc.package), libc, std::nullopt};
}

fs::path dir(const fs::path& logicalHome, std::string_view tag) { return logicalHome / "abi" / tag; }
fs::path loader_path(const fs::path& logicalHome, std::string_view tag, const fs::path& loaderName) {
    return dir(logicalHome, tag) / loaderName.filename();
}

std::map<std::string, std::string> pins(const fs::path& home) {
    std::map<std::string, std::string> out;
    const auto read = home_config_capture(home_config_path(home), HomeCaptureMode::AbortAtVersions);
    if (!read || !read->ok) return out;
    const auto& doc = read->json;
    if (auto r = doc.find("runtime"); r != doc.end() && r->is_object())
        for (auto it = r->begin(); it != r->end(); ++it)
            if (it.value().is_string() && it.value().get<std::string>() != "latest") out[it.key()] = it.value().get<std::string>();
    return out;
}

// Where runtime payloads are: this home's, then the machine's system layer
// a user's home borrows from (deployment M) -- a payload bound through
// <home>/abi may be the layer's.
std::vector<fs::path> roots_(const fs::path& home) {
    std::vector<fs::path> roots{home / "data" / "xpkgs"};
    if (auto layer = xlings::home::read_system_layer(); layer && *layer) {
        std::error_code ec;
        if (!fs::equivalent(**layer, home, ec))
            if (auto physical = xlings::home::domain_producer_source::persisted_home(**layer))
                roots.push_back(*physical / "data" / "xpkgs");
    }
    return roots;
}

std::vector<fs::path> entries_(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
    return out;
}

// The directory of every installed version of every package: the home's own, then the system layer's.
std::vector<fs::path> payloads_(const fs::path& home) {
    std::vector<fs::path> stores, out;
    for (const auto& root : roots_(home)) std::ranges::copy(entries_(root), std::back_inserter(stores));
    std::error_code ec;
    for (const auto& store : stores)
        for (auto& version : entries_(store))
            if (!version.filename().string().starts_with('.') && fs::is_directory(version, ec))
                out.push_back(std::move(version));
    return out;
}

std::vector<Family> select(const fs::path& home, const std::map<std::string, std::string>& pinned) {
    // Every installed runtime payload, by package; a version the home has
    // itself is the home's.
    std::map<std::string, std::vector<Provider>> found;
    const auto payloads = payloads_(home);
    for (const auto& payload : payloads) {
        const auto package = runtime_package_of_(payload.parent_path().filename().string());
        if (!package) continue;
        const auto version = payload.filename().string();
        std::error_code ec;
        if (fs::exists(payload / ".xlings-failed", ec)) continue;
        if (std::ranges::any_of(found[*package], [&](const Provider& p) { return p.version == version; })) continue;
        if (auto p = provider_at(*package, version, payload)) found[*package].push_back(std::move(*p));
    }
    const auto choose = [&](const std::string& package) -> std::optional<Provider> {
        auto it = found.find(package);
        if (it == found.end() || it->second.empty()) return std::nullopt;
        auto& all = it->second;
        if (auto pin = pinned.find(package); pin != pinned.end())
            for (const auto& p : all)
                if (p.version == pin->second) return p;
        return *std::ranges::max_element(all, [](const Provider& a, const Provider& b) {
            return version_order::compare(a.version, b.version) == std::strong_ordering::less;
        });
    };
    std::vector<Family> out;
    for (const auto* libc : {"glibc", "musl"}) {
        auto chosen = choose(libc);
        if (!chosen) continue;
        auto family = family_of(*chosen);
        if (!family) continue;
        if (std::string_view(libc) == "glibc") family->cxx = choose("gcc-runtime");
        out.push_back(std::move(*family));
    }
    // The families packages state: every installed payload whose record says it provides one.
    std::map<std::string, std::vector<Family>> stated;
    std::set<std::pair<std::string, std::string>> seen;   // a version the home has itself is the home's
    for (const auto& payload : payloads)
        if (auto family = stated_family_(payload);
            family && seen.emplace(family->libc.identity, family->libc.version).second)
            stated[family->tag].push_back(std::move(*family));
    const auto previous = previous_families_(home);
    for (const auto& [tag, providers] : stated) {
        const auto was = previous.find(tag);
        const auto bound = was != previous.end() && was->is_object() ? was->value("provider", std::string{}) : std::string{};
        out.push_back(chosen_(providers, pinned, std::string_view(bound).substr(0, bound.rfind('@'))));
    }
    return out;
}

std::vector<std::pair<fs::path, fs::path>> links(const std::vector<Family>& families) {
    std::vector<std::pair<fs::path, fs::path>> out;
    for (const auto& f : families) {
        if (f.stated) {
            out.emplace_back(f.tag, f.libc.libdir);   // the directory as a whole
            continue;
        }
        std::set<std::string> taken;
        const auto add_dir = [&](const fs::path& libdir) {
            std::error_code ec;
            std::vector<fs::path> entries;
            for (fs::directory_iterator it(libdir, ec), end; !ec && it != end; it.increment(ec)) entries.push_back(it->path());
            std::ranges::sort(entries);
            for (const auto& e : entries) {
                const auto name = e.filename().string();
                if (name.find(".so") == std::string::npos) continue;   // shared objects and the loader
                if (!taken.insert(name).second) continue;              // the libc's own wins
                out.emplace_back(fs::path(f.tag) / name, e);
            }
        };
        add_dir(f.libc.libdir);
        if (f.cxx) add_dir(f.cxx->libdir);
        // The loader reads `<its directory>/../etc/ld.so.cache`: from
        // <home>/abi/<family>/ that is this link, to the cache beside the
        // payload's own loader (host_cache).
        std::error_code ec;
        if (f.libc.package == "glibc" && fs::is_regular_file(cache_of(f.libc.payload), ec))
            out.emplace_back(fs::path("etc") / "ld.so.cache", cache_of(f.libc.payload));
    }
    return out;
}

namespace {

// What each family of the set is made of, and in `what` those whose provider changed.
nlohmann::json described_(const std::vector<Family>& families, const nlohmann::json& previous,
                          std::vector<std::string>& what) {
    nlohmann::json now = nlohmann::json::object();
    for (const auto& f : families) {
        const std::string key = f.stated ? "provider" : "libc";
        const auto provider = (f.stated ? f.libc.identity : f.libc.package) + "@" + f.libc.version;
        now[f.tag] = {{key, provider}, {"payload", f.libc.payload.generic_string()}};
        if (f.cxx) now[f.tag]["cxx"] = f.cxx->package + "@" + f.cxx->version;
        const auto before = previous.contains(f.tag) ? previous[f.tag].value(key, std::string("none")) : std::string("none");
        if (before != provider) what.push_back(std::format("{} {} -> {}", f.tag, before, provider));
    }
    return now;
}

void record_(const fs::path& home, std::string_view reason, nlohmann::json state, const nlohmann::json& previous) {
    const nlohmann::json now = state["families"];
    luban::platform::write_file_atomic((home / "abi.json").string(), state.dump(2) + "\n");
    state.erase("families");
    state.update({{"ts", luban::journal::utc_now()}, {"reason", std::string(reason)}, {"before", previous}, {"after", now}});
    luban::journal::append_json(home / "logs" / "abi.ndjson", state);
}

// Windows: `<home>/abi` is a directory, and each stated family a junction in it, given its new target in place:
// an ordinary user, and no moment without the directory.
std::expected<Switched, std::string> refresh_junctions_(const fs::path& home, const std::vector<Family>& families,
                                                        std::string_view reason) {
    Switched result;
    const auto previous = previous_families_(home);
    std::error_code ec;
    std::set<std::string> wanted;
    bool moved = false;
    for (const auto& f : families) {
        if (!f.stated) continue;
        wanted.insert(f.tag);
        const auto link = home / "abi" / f.tag;
        if (const auto target = luban::platform::dir_link_target(link);
            target && target->lexically_normal() == f.libc.libdir.lexically_normal()) continue;
        fs::create_directories(link.parent_path(), ec);
        if (ec) return std::unexpected(std::format("cannot write {}: {}", link.parent_path().string(), ec.message()));
        std::string error;
        // Made anew: a junction whose target is gone, which cannot be given another, and any link by an image, whose
        // system interface makes links and gives none another target.
        if (fs::exists(fs::symlink_status(link, ec)) && (mcpplibs::os::is_image || !fs::exists(link, ec))) fs::remove(link, ec);
        if (!luban::platform::create_dir_link(f.libc.libdir, link, error))
            return std::unexpected(std::format("cannot switch {}: {}", link.string(), error));
        moved = true;
    }
    for (auto it = previous.begin(); it != previous.end(); ++it)
        if (const auto link = home / "abi" / it.key(); !wanted.contains(it.key()) && luban::platform::dir_link_target(link)) {
            fs::remove(link, ec);
            moved = true;
        }
    if (!moved) return result;
    result.changed = true;
    record_(home, reason, {{"families", described_(families, previous, result.what)}}, previous);
    return result;
}

}  // namespace

std::expected<Switched, std::string> refresh(const fs::path& reached, std::string_view reason) {
    Switched result;
    // The links of a generation outlive this run: they name the home as it
    // names itself, not as this run reached it (home_identity::own_name).
    const fs::path home = home_identity::own_name(reached);
    auto families = select(home, pins(home));
    // The libc families are Linux's.
    if (!luban::platform::on_linux()) std::erase_if(families, [](const Family& f) { return !f.stated; });
    if (luban::platform::on_windows()) return refresh_junctions_(home, families, reason);
    const auto wanted = links(families);
    // What the current generation holds, to tell whether anything changes.
    const auto current = home / "abi";
    std::error_code ec;
    std::set<std::pair<std::string, std::string>> have, want;
    for (const auto& [rel, target] : wanted) want.emplace(rel.generic_string(), target.generic_string());
    if (fs::is_directory(current, ec))
        for (fs::recursive_directory_iterator it(current, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_symlink(ec))
                have.emplace(it->path().lexically_relative(current).generic_string(),
                             fs::read_symlink(it->path(), ec).generic_string());
    // An unchanged runtime writes nothing -- unless there is no link yet on
    // Linux: <home>/abi always exists there once asked for, if only as an empty
    // generation, so a root has somewhere to see its own runtime.
    if (have == want && (fs::exists(fs::symlink_status(current, ec)) || (!luban::platform::on_linux() && want.empty())))
        return result;

    // Before / after, per family, for the record.
    const auto previous = previous_families_(home);
    const auto now = described_(families, previous, result.what);

    const auto gens = home / "abi.gen";
    fs::create_directories(gens, ec);
    if (ec) return std::unexpected(std::format("cannot write {}: {}", gens.string(), ec.message()));
    int next = 1;
    for (fs::directory_iterator it(gens, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!name.empty() && std::ranges::all_of(name, [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
            next = std::max(next, std::stoi(name) + 1);
    }
    const auto gen = gens / std::to_string(next);
    fs::remove_all(gen, ec);  // a half-written one from an interrupted run
    for (const auto& [rel, target] : wanted) {
        const auto at = gen / rel;
        fs::create_directories(at.parent_path(), ec);
        fs::create_symlink(target, at, ec);
        if (ec) return std::unexpected(std::format("cannot link {}: {}", at.string(), ec.message()));
    }
    fs::create_directories(gen, ec);
    // One rename: a process resolves the old runtime or the new, never neither.
    const auto staged = home / ".abi.new";
    fs::remove(staged, ec);
    fs::create_symlink(fs::path("abi.gen") / std::to_string(next), staged, ec);
    if (ec) return std::unexpected(std::format("cannot stage {}: {}", staged.string(), ec.message()));
    if (fs::is_directory(fs::symlink_status(current, ec)) && !fs::is_symlink(fs::symlink_status(current, ec)))
        return std::unexpected(std::format("{} is a directory, not the runtime link; nothing switched", current.string()));
    fs::rename(staged, current, ec);
    if (ec) return std::unexpected(std::format("cannot switch {}: {}", current.string(), ec.message()));
    result.changed = true;
    record_(home, reason, {{"generation", next}, {"families", now}}, previous);
    // The three newest stay, for a rollback by pin.
    std::vector<int> all;
    for (fs::directory_iterator it(gens, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!name.empty() && std::ranges::all_of(name, [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
            all.push_back(std::stoi(name));
    }
    std::ranges::sort(all, std::greater<>{});
    for (std::size_t i = 3; i < all.size(); ++i) fs::remove_all(gens / std::to_string(all[i]), ec);
    return result;
}

}  // namespace xlings::abi
