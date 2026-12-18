// The runtime loader's cache (design 2026-12-18, D165-D167): what a home
// declares through `exports.runtime.host_libdirs`, written into the cache each
// glibc payload's loader reads beside itself. The interface and its contract
// are in abi.cppm.
module xlings.core.abi;

import std;
import nlohmann.json;
import luban.platform;
import luban.platform.stream;
import xlings.core.version_order;
import xlings.core.home_identity;

namespace xlings::abi {

namespace {

using Json = nlohmann::json;

std::optional<Json> read_json_(const fs::path& file) {
    const auto text = luban::platform::read_file(file);
    if (!text) return std::nullopt;
    auto doc = Json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    return doc;
}

// "xim:glibc" -> "glibc"; "xim:glibc@2.44.3" -> "glibc".
std::string bare_(std::string_view name) {
    name = name.substr(0, name.find('@'));
    if (const auto colon = name.find(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
    return std::string(name);
}

// "<ns>:<name>@<version>" -> {"<ns>:<name>", "<version>"}.
std::pair<std::string, std::string> split_identity_(std::string_view identity) {
    const auto at = identity.rfind('@');
    if (at == std::string_view::npos) return {std::string(identity), {}};
    return {std::string(identity.substr(0, at)), std::string(identity.substr(at + 1))};
}

// The record of the cache a payload has, beside it: what it was made from.
fs::path record_of_(const fs::path& cache) { return fs::path(cache).concat(".xlings"); }

// What makes a cache out of date: its directories, and when each last changed
// (a host link package replaces its links when the driver changes, and the
// sonames of a driver's private libraries carry its version).
Json stamp_(const HostLibs& libs) {
    Json dirs = Json::array();
    Json changed = Json::array();
    for (const auto& d : libs.dirs) {
        dirs.push_back(d.generic_string());
        std::error_code ec;
        const auto t = fs::last_write_time(d, ec);
        changed.push_back(ec ? 0 : static_cast<long long>(t.time_since_epoch().count()));
    }
    return Json{{"dirs", std::move(dirs)}, {"changed", std::move(changed)}, {"declarers", libs.declarers}};
}

// The glibc payloads of the home's own store (a system layer's are written by
// that layer's home).
std::vector<fs::path> own_glibc_payloads_(const fs::path& home) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator s(home / "data" / "xpkgs", ec), end; !ec && s != end; s.increment(ec)) {
        if (!s->path().filename().string().ends_with("-x-glibc")) continue;
        std::error_code vec;
        for (fs::directory_iterator v(s->path(), vec), vend; !vec && v != vend; v.increment(vec)) {
            const auto version = v->path().filename().string();
            if (version.starts_with('.') || !v->is_directory(vec)) continue;
            if (fs::exists(v->path() / ".xlings-failed", vec)) continue;
            if (provider_at("glibc", version, v->path())) out.push_back(v->path());
        }
    }
    std::ranges::sort(out);
    return out;
}

}  // namespace

fs::path cache_of(const fs::path& libcPayload) { return libcPayload / "etc" / "ld.so.cache"; }

HostLibs host_libs(const fs::path& reached) {
    HostLibs out;
    const fs::path home = home_identity::own_name(reached);

    // Each declaring package at its newest installed version, by name: a map,
    // so the order of the cache does not depend on the order of a directory.
    struct Declarer { std::string identity, version; fs::path payload; Json record; };
    std::map<std::string, Declarer> newest;
    std::error_code ec;
    for (fs::directory_iterator s(home / "data" / "xpkgs", ec), end; !ec && s != end; s.increment(ec)) {
        std::error_code vec;
        if (!s->is_directory(vec)) continue;
        for (fs::directory_iterator v(s->path(), vec), vend; !vec && v != vend; v.increment(vec)) {
            std::error_code fec;
            const auto file = v->path() / ".xlings-resolution.json";
            if (!fs::is_regular_file(file, fec) || fs::exists(v->path() / ".xlings-failed", fec)) continue;
            const auto text = luban::platform::read_file(file);
            if (!text || text->find("\"host_libdirs\"") == std::string::npos) continue;
            auto doc = Json::parse(*text, nullptr, false);
            if (doc.is_discarded() || !doc.is_object()) continue;
            const auto dirs = doc.find("host_libdirs");
            if (dirs == doc.end() || !dirs->is_array() || dirs->empty()) continue;
            const auto identity = doc.value("package", std::string{});
            auto [name, version] = split_identity_(identity);
            if (name.empty()) continue;
            auto& slot = newest[name];
            if (slot.identity.empty() || version_order::compare(slot.version, version) == std::strong_ordering::less)
                slot = Declarer{identity, version, v->path(), std::move(doc)};
        }
    }

    std::set<std::string> taken;
    const auto add = [&](const fs::path& dir) {
        std::error_code dec;
        const auto d = dir.lexically_normal();
        if (!fs::is_directory(d, dec)) return;
        if (taken.insert(d.generic_string()).second) out.dirs.push_back(d);
    };
    // The host directories first: a driver's own libraries before anything
    // of ours that shares a name with them.
    for (const auto& [name, d] : newest) {
        out.declarers.push_back(d.identity);
        for (const auto& dir : d.record["host_libdirs"])
            if (dir.is_string()) add(dir.get<std::string>());
    }
    // Then each declarer's runtime closure, breadth first, from the records
    // its dependencies' installs wrote. The runtime is not part of it: each
    // payload's ldconfig adds its own libraries, and a home may bind another.
    for (const auto& [name, d] : newest) {
        std::deque<Json> queue{d.record};
        std::set<std::string> visited{d.payload.generic_string()};
        bool direct = true;
        while (!queue.empty()) {
            const auto record = std::move(queue.front());
            queue.pop_front();
            const auto deps = record.find("deps");
            if (deps == record.end() || !deps->is_array()) { direct = false; continue; }
            for (const auto& dep : *deps) {
                if (!dep.is_object()) continue;
                const auto package = bare_(dep.value("name", std::string{}));
                if (is_runtime(package)) {
                    if (direct) {
                        const auto spec = dep.value("spec", std::string{});
                        const auto at = spec.find('@');
                        out.requirements.push_back({d.identity, package,
                                                 at == std::string::npos ? std::string{} : spec.substr(at + 1)});
                    }
                    continue;
                }
                if (dep.value("source", std::string{}) == "scope") continue;
                if (const auto libdirs = dep.find("libdirs"); libdirs != dep.end() && libdirs->is_array())
                    for (const auto& l : *libdirs)
                        if (l.is_string()) add(l.get<std::string>());
                const auto dir = dep.value("install_dir", std::string{});
                if (dir.empty() || !visited.insert(fs::path(dir).generic_string()).second) continue;
                if (auto next = read_json_(fs::path(dir) / ".xlings-resolution.json")) queue.push_back(std::move(*next));
            }
            direct = false;
        }
    }
    return out;
}

CacheReport host_cache(const fs::path& reached, std::string_view reason, bool write) {
    CacheReport report;
    if (!luban::platform::on_linux()) return report;
    const fs::path home = home_identity::own_name(reached);
    const auto libs = host_libs(home);
    const auto want = stamp_(libs);

    for (const auto& payload : own_glibc_payloads_(home)) {
        const auto cache = cache_of(payload);
        const auto record = record_of_(cache);
        std::error_code ec;
        const auto have = read_json_(record);
        if (libs.dirs.empty()) {
            // Nothing declared: a cache this layer made goes, and with it the
            // generation's link; one it did not make is not its to remove.
            if (!have) continue;
            if (!write) { report.stale.push_back(cache); continue; }
            fs::remove(cache, ec);
            fs::remove(record, ec);
            report.changed = true;
            report.what.push_back(std::format("{}: removed (nothing declares host libraries)", cache.string()));
            continue;
        }
        if (have && have->value("dirs", Json::array()) == want["dirs"]
            && have->value("changed", Json::array()) == want["changed"] && fs::is_regular_file(cache, ec))
            continue;
        if (!write) { report.stale.push_back(cache); continue; }

        const auto ldconfig = payload / "sbin" / "ldconfig";
        if (!fs::is_regular_file(ldconfig, ec)) {
            report.findings.push_back(std::format("{}: no sbin/ldconfig, so no cache for its loader", payload.string()));
            continue;
        }
        fs::create_directories(cache.parent_path(), ec);
        const auto staged = cache.parent_path() / ".ld.so.cache.new";
        fs::remove(staged, ec);
        // -X: no link in the directories is touched; -f /dev/null: no
        // configuration file is read; -C: only this file is written.
        std::vector<std::string> argv{ldconfig.string(), "-X", "-f", "/dev/null", "-C", staged.string()};
        for (const auto& d : libs.dirs) argv.push_back(d.string());
        std::string said;
        const int rc = luban::platform::stream::run(argv, [&](std::string_view, std::string_view chunk) {
            if (said.size() < 1024) said.append(chunk);
        });
        if (rc != 0 || !fs::is_regular_file(staged, ec)) {
            while (!said.empty() && std::isspace(static_cast<unsigned char>(said.back()))) said.pop_back();
            report.findings.push_back(std::format("{}: ldconfig exited {}{}", payload.string(), rc,
                                                  said.empty() ? std::string{} : ": " + said));
            fs::remove(staged, ec);
            continue;
        }
        fs::rename(staged, cache, ec);
        if (ec) {
            report.findings.push_back(std::format("{}: {}", cache.string(), ec.message()));
            fs::remove(staged, ec);
            continue;
        }
        try {
            luban::platform::write_file_atomic(record.string(), want.dump(2) + "\n");
        } catch (const std::exception& error) {
            report.findings.push_back(std::format("{}: {}", record.string(), error.what()));
        }
        report.changed = true;
        report.what.push_back(std::format("{}: {} directories for {}", cache.string(), libs.dirs.size(),
                                          libs.declarers.size() == 1 ? libs.declarers.front()
                                              : std::format("{} packages", libs.declarers.size())));
    }
    // The generation's link follows the bound payload's cache.
    if (write) {
        if (auto moved = refresh(home, reason); !moved)
            report.findings.push_back(moved.error());
        else
            for (auto& w : moved->what) report.what.push_back(std::move(w));
    }
    return report;
}

}  // namespace xlings::abi
