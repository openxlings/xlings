module xlings.core.view.declaration;

import std;
import tomlplusplus;
import luban.platform;
import xlings.core.semver;

namespace xlings::view::lock {

namespace {

std::string quote(std::string_view v) {
    std::string out = "\"";
    for (const char c : v) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

bool less_row(const Row& a, const Row& b) { return std::tie(a.id, a.platform) < std::tie(b.id, b.platform); }

}  // namespace

std::string normalize(std::string_view id) {
    if (id.starts_with(kDefaultIndex) && id.size() > kDefaultIndex.size() && id[kDefaultIndex.size()] == ':')
        return std::string(id.substr(kDefaultIndex.size() + 1));
    return std::string(id);
}

std::expected<Lock, std::string> read(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return Lock{};
    std::string content;
    try {
        content = luban::platform::read_file_to_string(file.string());
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{} could not be read: {}", file.string(), e.what()));
    }
    toml::table root;
    try {
        root = toml::parse(content, file.string());
    } catch (const toml::parse_error& e) {
        return std::unexpected(std::format("{}:{} is not TOML: {}; delete the file and run `xlings install` to write it again",
                                           file.string(), e.source().begin.line, e.description()));
    }
    Lock lock;
    if (const auto v = root["version"].value<std::int64_t>()) {
        if (*v != 1)
            return std::unexpected(std::format("{} is lock version {}; this xlings reads version 1", file.string(), *v));
    }
    if (const auto* rows = root["package"].as_array()) {
        for (const auto& node : *rows) {
            const auto* t = node.as_table();
            if (!t) return std::unexpected(std::format("{}:{}: a [[package]] is a table", file.string(), node.source().begin.line));
            Row row;
            row.id = (*t)["id"].value_or(std::string());
            row.version = (*t)["version"].value_or(std::string());
            row.platform = (*t)["platform"].value_or(std::string());
            row.index = (*t)["index"].value_or(std::string());
            row.sha256 = (*t)["sha256"].value_or(std::string());
            row.declared_as = (*t)["declared_as"].value_or(std::string());
            if (const auto* d = (*t)["dependency_of"].as_array())
                for (const auto& e : *d)
                    if (const auto s = e.value<std::string>()) row.dependency_of.push_back(*s);
            if (row.id.empty() || row.version.empty() || row.platform.empty())
                return std::unexpected(std::format("{}:{}: a [[package]] needs id, version and platform", file.string(), node.source().begin.line));
            lock.rows.push_back(std::move(row));
        }
    }
    std::ranges::sort(lock.rows, less_row);
    return lock;
}

std::string render(const Lock& lock) {
    std::string out = "# Written by xlings; commit it with xlings.toml and do not edit it.\nversion = 1\n";
    auto rows = lock.rows;
    std::ranges::sort(rows, less_row);
    for (const auto& r : rows) {
        out += std::format("\n[[package]]\nid = {}\nversion = {}\nplatform = {}\n", quote(r.id), quote(r.version), quote(r.platform));
        if (!r.index.empty()) out += std::format("index = {}\n", quote(r.index));
        if (!r.sha256.empty()) out += std::format("sha256 = {}\n", quote(r.sha256));
        if (!r.declared_as.empty()) out += std::format("declared_as = {}\n", quote(r.declared_as));
        if (!r.dependency_of.empty()) {
            auto deps = r.dependency_of;
            std::ranges::sort(deps);
            out += "dependency_of = [";
            for (std::size_t i = 0; i < deps.size(); ++i) out += (i ? ", " : "") + quote(deps[i]);
            out += "]\n";
        }
    }
    return out;
}

std::expected<bool, std::string> write(const std::filesystem::path& file, const Lock& lock) {
    const auto text = render(lock);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        try {
            if (luban::platform::read_file_to_string(file.string()) == text) return false;
        } catch (...) {
        }
    }
    try {
        luban::platform::write_file_atomic(file.string(), text);
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{} could not be written: {}", file.string(), e.what()));
    }
    return true;
}

const Row* find(const Lock& lock, std::string_view id, std::string_view platform) {
    const auto want = normalize(id);
    for (const auto& r : lock.rows)
        if (r.platform == platform && normalize(r.id) == want) return &r;
    return nullptr;
}

const Row* declared_row(const Lock& lock, std::string_view key, std::string_view platform) {
    const auto want = normalize(key);
    for (const auto& r : lock.rows)
        if (r.platform == platform && !r.declared_as.empty() && r.declared_as == want) return &r;
    return find(lock, key, platform);
}

namespace {

// A row nothing declared needs: no declared package's closure holds it, and it is not declared itself.
void prune_(Lock& lock, std::string_view platform, std::span<const std::string> declared) {
    std::set<std::string> keep;
    for (const auto& d : declared) keep.insert(normalize(d));
    for (auto& r : lock.rows)
        if (r.platform == platform && (keep.contains(normalize(r.id)) || !keep.contains(r.declared_as))) r.declared_as.clear();
    std::erase_if(lock.rows, [&](const Row& r) {
        return r.platform == platform && r.dependency_of.empty() && r.declared_as.empty() && !keep.contains(normalize(r.id));
    });
}

void drop_(Lock& lock, std::string_view platform, std::string_view declared_id) {
    const auto gone = normalize(declared_id);
    for (auto& r : lock.rows)
        if (r.platform == platform)
            std::erase_if(r.dependency_of, [&](const std::string& d) { return normalize(d) == gone; });
}

}  // namespace

void forget(Lock& lock, std::string_view platform, std::string_view declared_id, std::span<const std::string> declared) {
    const auto* row = declared_row(lock, declared_id, platform);
    drop_(lock, platform, row ? std::string(row->id) : std::string(declared_id));
    prune_(lock, platform, declared);
}

void record(Lock& lock, std::string_view platform, std::span<const Node> closure, std::span<const std::string> declared,
            std::string_view key) {
    if (closure.empty()) return;
    const auto top = normalize(closure.front().id);
    // What the package contributed before is taken out; a row another declared package needs keeps its place.
    drop_(lock, platform, top);
    prune_(lock, platform, declared);
    // The closure: the ids reachable from the declared package.
    std::map<std::string, const Node*> byId;
    for (const auto& n : closure) byId[normalize(n.id)] = &n;
    std::set<std::string> reached{top};
    std::vector<std::string> queue{top};
    while (!queue.empty()) {
        const auto at = queue.back();
        queue.pop_back();
        const auto it = byId.find(at);
        if (it == byId.end()) continue;
        for (const auto& d : it->second->deps) {
            const auto n = normalize(d);
            if (reached.insert(n).second) queue.push_back(n);
        }
    }
    for (const auto& n : closure) {
        const auto id = normalize(n.id);
        if (!reached.contains(id)) continue;
        Row* row = nullptr;
        for (auto& r : lock.rows)
            if (r.platform == platform && normalize(r.id) == id) { row = &r; break; }
        if (!row) {
            lock.rows.push_back({});
            row = &lock.rows.back();
            row->platform = std::string(platform);
        }
        row->id = n.id;
        row->version = n.version;
        row->index = n.index;
        row->sha256 = n.sha256;
        if (id != top && std::ranges::none_of(row->dependency_of, [&](const std::string& d) { return normalize(d) == top; }))
            row->dependency_of.push_back(closure.front().id);
        // The key that led here, unless the declaration names the package itself.
        if (id == top && !key.empty() && normalize(key) != top
            && std::ranges::none_of(declared, [&](const std::string& d) { return normalize(d) == top; }))
            row->declared_as = normalize(key);
    }
    std::ranges::sort(lock.rows, less_row);
}

Delta diff(const Lock& before, const Lock& after) {
    Delta d;
    for (const auto& a : after.rows) {
        const auto* b = find(before, a.id, a.platform);
        if (!b) ++d.added;
        else if (!(*b == a)) ++d.changed;
    }
    for (const auto& b : before.rows)
        if (!find(after, b.id, b.platform)) ++d.removed;
    return d;
}

std::optional<std::string> pinned(const Lock& lock, std::string_view platform, const Declared& declared) {
    const auto* row = declared_row(lock, declared.key, platform);
    if (row && (declared.constraint.empty() || semver::satisfies_expr(row->version, declared.constraint))) return row->version;
    return std::nullopt;
}

std::vector<Problem> check(const Lock& lock, std::string_view platform, std::span<const Declared> declared) {
    std::vector<Problem> out;
    const bool anyPlatform = std::ranges::any_of(lock.rows, [&](const Row& r) { return r.platform == platform; });
    for (const auto& d : declared) {
        const auto* row = declared_row(lock, d.key, platform);
        if (!row) {
            out.push_back({!anyPlatform && !lock.rows.empty() ? Problem::Kind::NoPlatform : Problem::Kind::NoRow, d.key,
                           !anyPlatform && !lock.rows.empty() ? std::format("no rows for {}", platform)
                                                              : std::format("declaration changed: {}", d.key)});
        } else if (!d.constraint.empty() && !semver::satisfies_expr(row->version, d.constraint)) {
            out.push_back({Problem::Kind::Unsatisfied, d.key,
                           std::format("declaration changed: {} {} is locked at {}", d.key, d.constraint, row->version)});
        }
    }
    return out;
}

std::map<std::string, std::string> pins(const Lock& lock, std::string_view platform) {
    std::map<std::string, std::string> out;
    for (const auto& r : lock.rows)
        if (r.platform == platform) out[normalize(r.id)] = r.version;
    return out;
}

std::vector<std::string> targets(const Lock& lock, std::string_view platform, std::span<const Declared> declared) {
    std::vector<std::string> out;
    for (const auto& d : declared) {
        const auto* row = declared_row(lock, d.key, platform);
        const bool bound = row && !row->declared_as.empty() && row->declared_as == normalize(d.key);
        out.push_back((bound ? row->id : d.key) + (d.constraint.empty() ? "" : "@" + d.constraint));
    }
    return out;
}

}  // namespace xlings::view::lock
