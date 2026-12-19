// The store group (design 2026-12-18 §5.1): collecting what nothing holds, the upstream homes a
// home borrows payloads from, and the payloads it holds a second copy of. The machine interface's
// `collect_store`, `store_upstreams`, `set_store_upstreams`, `store_duplicates` and
// `link_to_upstream` and libxlings::store are these functions, so the records are one.
export module xlings.core.xim.store_ops;

import std;
import xlings.runtime;
import xlings.core.config;

export namespace xlings::xim::store_ops {

// `xlings self clean`'s collection, with record `store_collected`: `dry_run`, `removed` (each
// `name`, `version`, `path`, `bytes`) and `bytes`. A refusal (a shared store whose ownership cannot
// be proved, a SubOS's state that cannot be read) removes nothing and is an error.
int cmd_collect(bool dryRun, EventStream& stream);

// Record `store_upstreams`: `upstreams`, each `home`, `store` and `namespaces`, as the home's
// configuration states them.
int cmd_upstreams(EventStream& stream);

// Replaces the home's upstreams (its `.xlings.json`, under the configuration lock); an empty list
// removes the key. Record `store_upstreams` with the list now in force and `changed`.
int cmd_set_upstreams(std::span<const Upstream> upstreams, EventStream& stream);

// Record `store_duplicates`: `duplicates`, each `local` (a payload of this home's stores) and
// `upstream` (the same name, version and packaging revision in an upstream's store), the first
// upstream that has it. A link, an empty directory and a payload without an install stamp are
// not duplicates.
int cmd_duplicates(EventStream& stream);

// Puts a link to `upstream` in the place of `local`, exchanged in one step, and removes the copy.
// Refused unless the two are a duplicate of this home as `cmd_duplicates` finds them. Record
// `store_linked`: `local`, `upstream`.
int cmd_link_to_upstream(const std::filesystem::path& local, const std::filesystem::path& upstream,
                         EventStream& stream);

}  // namespace xlings::xim::store_ops

module :private;

import nlohmann.json;
import mcpplibs.os;
import xlings.core.home_config;
import xlings.core.profile;
import xlings.core.xself.clean;
import xlings.core.xim.payload;

namespace xlings::xim::store_ops {

namespace {

namespace fs = std::filesystem;

nlohmann::json upstreams_json_(std::span<const Upstream> list) {
    auto rows = nlohmann::json::array();
    for (const auto& u : list) {
        nlohmann::json row{{"home", u.home.generic_string()}};
        if (!u.store.empty()) row["store"] = u.store.generic_string();
        if (!u.namespaces.empty()) row["namespaces"] = u.namespaces;
        rows.push_back(std::move(row));
    }
    return rows;
}

struct Duplicate {
    fs::path local;
    fs::path upstream;
};

// The namespace of a store directory's name: `xim-x-gcc` is `xim`; a bare name has none.
std::string namespace_of_(std::string_view storeName) {
    const auto at = storeName.find("-x-");
    return at == std::string_view::npos ? std::string{} : std::string(storeName.substr(0, at));
}

std::vector<Duplicate> duplicates_() {
    std::vector<Duplicate> out;
    const auto& upstreams = Config::upstreams();
    if (upstreams.empty()) return out;
    std::error_code ec;
    for (const auto& store : Config::stores()) {
        for (const auto& package : fs::directory_iterator(store, ec)) {
            if (package.is_symlink(ec) || !package.is_directory(ec)) continue;
            const auto name = package.path().filename().string();
            const auto ns = namespace_of_(name);
            for (const auto& version : fs::directory_iterator(package.path(), ec)) {
                const auto dir = version.path();
                if (fs::is_symlink(dir, ec) || !fs::is_directory(dir, ec) || fs::is_empty(dir, ec)) continue;
                const auto mine = stamped_revision(dir);
                if (mine == kRevisionUnrecorded) continue;
                const auto found = std::ranges::find_if(upstreams, [&](const Upstream& u) {
                    if (!u.namespaces.empty() && std::ranges::find(u.namespaces, ns) == u.namespaces.end()) return false;
                    const auto candidate = (u.store.empty() ? u.home / "data" / "xpkgs" : u.store) / name / dir.filename();
                    return fs::is_directory(candidate, ec) && !fs::is_empty(candidate, ec)
                        && stamped_revision(candidate) == mine;
                });
                if (found != upstreams.end())
                    out.push_back({dir, (found->store.empty() ? found->home / "data" / "xpkgs" : found->store) / name / dir.filename()});
            }
        }
    }
    return out;
}

}  // namespace

int cmd_collect(bool dryRun, EventStream& stream) {
    std::vector<profile::Collected> collected;
    if (xself::cmd_clean(dryRun, &collected) != 0) {
        stream.emit(ErrorEvent{.code = ErrorCode::Internal,
                               .message = "the collection was refused and removed nothing; the log says why",
                               .recoverable = true, .hint = "xlings self doctor --fix"});
        return 1;
    }
    auto removed = nlohmann::json::array();
    std::uintmax_t bytes = 0;
    for (const auto& c : collected) {
        removed.push_back({{"name", c.name}, {"version", c.version}, {"path", c.path.string()}, {"bytes", c.bytes}});
        bytes += c.bytes;
    }
    stream.emit(DataEvent{"store_collected", nlohmann::json{
        {"dry_run", dryRun}, {"removed", std::move(removed)}, {"bytes", bytes}}.dump()});
    return 0;
}

int cmd_upstreams(EventStream& stream) {
    stream.emit(DataEvent{"store_upstreams", nlohmann::json{{"upstreams", upstreams_json_(Config::upstreams())}}.dump()});
    return 0;
}

int cmd_set_upstreams(std::span<const Upstream> upstreams, EventStream& stream) {
    for (const auto& u : upstreams)
        if (!u.home.is_absolute()) {
            stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                                   .message = "an upstream names its home by an absolute path", .recoverable = false});
            return 2;
        }
    const auto list = upstreams_json_(upstreams);
    auto committed = update_home_config(Config::paths().homeDir, [&](nlohmann::json& j) {
        if (list.empty() ? !j.contains("upstreams") : (j.contains("upstreams") && j["upstreams"] == list)) return false;
        if (list.empty()) j.erase("upstreams");
        else j["upstreams"] = list;
        return true;
    });
    if (!committed) {
        stream.emit(ErrorEvent{.code = ErrorCode::Permission, .message = committed.error(), .recoverable = true});
        return 1;
    }
    Config::reload_state();
    stream.emit(DataEvent{"store_upstreams", nlohmann::json{{"upstreams", list}, {"changed", *committed}}.dump()});
    return 0;
}

int cmd_duplicates(EventStream& stream) {
    auto rows = nlohmann::json::array();
    for (const auto& d : duplicates_()) rows.push_back({{"local", d.local.string()}, {"upstream", d.upstream.string()}});
    stream.emit(DataEvent{"store_duplicates", nlohmann::json{{"duplicates", std::move(rows)}}.dump()});
    return 0;
}

int cmd_link_to_upstream(const fs::path& local, const fs::path& upstream, EventStream& stream) {
    const auto all = duplicates_();
    const bool known = std::ranges::any_of(all, [&](const Duplicate& d) {
        return d.local.lexically_normal() == local.lexically_normal()
            && d.upstream.lexically_normal() == upstream.lexically_normal();
    });
    if (!known) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = std::format("{} is no copy of {} this home holds", local.string(), upstream.string()),
                               .recoverable = false});
        return 2;
    }
    std::error_code ec;
    auto link = local;
    link += std::format(".link-{:x}", std::random_device{}());
    if (!mcpplibs::os::fs::create_link(upstream, link, true).has_value()) {
        stream.emit(ErrorEvent{.code = ErrorCode::Permission,
                               .message = std::format("cannot link {} to {}", link.string(), upstream.string()),
                               .recoverable = true});
        return 1;
    }
    if (auto swapped = mcpplibs::os::fs::exchange(link, local); !swapped) {
        fs::remove(link, ec);
        stream.emit(ErrorEvent{.code = ErrorCode::Permission, .message = swapped.error().message(), .recoverable = true});
        return 1;
    }
    // The copy this home held, now under the scratch name.
    fs::remove_all(link, ec);
    stream.emit(DataEvent{"store_linked", nlohmann::json{{"local", local.string()}, {"upstream", upstream.string()}}.dump()});
    return 0;
}

}  // namespace xlings::xim::store_ops
