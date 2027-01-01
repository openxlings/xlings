module xlings.core.view.declaration;

import std;
import nlohmann.json;
import tomlplusplus;
import xlings.core.semver;

namespace xlings::view {

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

// A file of the project in merge order: what it is built on first, the file last.
struct Item {
    fs::path file;
    Declaration declaration;
};

int line_of_(const fs::path& file, std::string_view table, std::string_view key) {
    try {
        const auto root = toml::parse_file(file.string());
        const auto* t = root.get_as<toml::table>(table);
        const auto* node = t ? t->get(key) : nullptr;
        return node ? static_cast<int>(node->source().begin.line) : 0;
    } catch (...) {
        return 0;
    }
}

std::string shown_(const Json& value) { return value.is_string() ? value.get<std::string>() : value.dump(); }

// `<file>:<line>: <what>` for the place a conflict is reported at (the later of the two).
ReadError conflict_(const fs::path& at, int line, std::string key, std::string text) {
    auto message = line > 0 ? std::format("{}:{}: {}", at.string(), line, text) : std::format("{}: {}", at.string(), text);
    return {.code = "env.dependency_conflict", .message = std::move(message), .text = std::move(text),
            .file = at.string(), .line = line, .key = std::move(key)};
}

std::string place_(const fs::path& file, int line) {
    return line > 0 ? std::format("{}:{}", file.filename().string(), line) : file.filename().string();
}

std::map<std::string, std::string> by_platform_(const Json& value) {
    std::map<std::string, std::string> out;
    if (value.is_string()) out["default"] = value.get<std::string>();
    else if (value.is_object()) for (auto it = value.begin(); it != value.end(); ++it) out[it.key()] = it.value().get<std::string>();
    return out;
}

// Two declarations of a package as one: per platform, the constraints joined; `default` applies to a platform
// the other names nothing for.
std::optional<Json> join_dependency_(const Json& a, const Json& b) {
    const auto pa = by_platform_(a), pb = by_platform_(b);
    std::set<std::string> keys;
    for (const auto& [p, _] : pa) keys.insert(p);
    for (const auto& [p, _] : pb) keys.insert(p);
    const auto value = [](const std::map<std::string, std::string>& m, const std::string& p) -> std::optional<std::string> {
        if (const auto it = m.find(p); it != m.end()) return it->second;
        if (p != "default") if (const auto it = m.find("default"); it != m.end()) return it->second;
        return std::nullopt;
    };
    std::map<std::string, std::string> joined;
    for (const auto& p : keys) {
        const auto va = value(pa, p), vb = value(pb, p);
        if (va && vb) {
            const auto j = join_constraints(*va, *vb);
            if (!j) return std::nullopt;
            joined[p] = *j;
        } else joined[p] = va ? *va : *vb;
    }
    if (joined.size() == 1 && joined.contains("default")) return Json(joined["default"]);
    Json out = Json::object();
    for (const auto& [p, v] : joined) out[p] = v;
    return out;
}

// What the files say of one name, to be reported when two of them differ.
struct Place { fs::path file; int line; Json value; };

// A table whose entries are single values (`[envs]`, `[runners]`, `[bindings]`): the file's own wins; two
// SubOSes it is built on that differ about one, with nothing of its own to say, are the file's to settle.
std::expected<Json, ReadError> merge_flat_(const std::vector<Item>& items, const char* table, std::string_view toml_table) {
    Json out = Json::object();
    std::map<std::string, Place> from;
    const auto& own = items.back();
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& settings = items[i].declaration.settings;
        const auto t = settings.find(table);
        if (t == settings.end() || !t->is_object()) continue;
        for (auto it = t->begin(); it != t->end(); ++it) {
            const auto prev = from.find(it.key());
            const bool is_own = i + 1 == items.size();
            if (prev != from.end() && !is_own && prev->second.value != it.value()
                && !own.declaration.settings.value(table, Json::object()).contains(it.key())) {
                const auto line = line_of_(items[i].file, toml_table, it.key());
                return std::unexpected(conflict_(own.file, 0, it.key(), std::format(
                    "{} is {} in {} and {} in {}; set it in {} to say which holds", it.key(), shown_(prev->second.value),
                    place_(prev->second.file, prev->second.line), shown_(it.value()), place_(items[i].file, line), own.file.filename().string())));
            }
            out[it.key()] = it.value();
            from[it.key()] = {items[i].file, line_of_(items[i].file, toml_table, it.key()), it.value()};
        }
    }
    return out;
}

std::expected<Json, ReadError> merge_dependencies_(const std::vector<Item>& items) {
    Json out = Json::object();
    std::map<std::string, std::vector<Place>> from;
    for (const auto& item : items) {
        const auto t = item.declaration.settings.find("workspace");
        if (t == item.declaration.settings.end() || !t->is_object()) continue;
        for (auto it = t->begin(); it != t->end(); ++it) {
            const auto line = line_of_(item.file, "dependencies", it.key());
            if (!out.contains(it.key())) {
                out[it.key()] = it.value();
            } else if (const auto joined = join_dependency_(out[it.key()], it.value())) {
                out[it.key()] = *joined;
            } else {
                // The earlier file whose constraint cannot hold with this one is the one named.
                const auto& places = from[it.key()];
                auto culprit = std::ranges::find_if(places, [&](const Place& p) { return !join_dependency_(p.value, it.value()); });
                if (culprit == places.end()) culprit = places.begin();
                return std::unexpected(conflict_(item.file, line, it.key(), std::format(
                    "{} is {} in {} and {} in {}; no version satisfies both, so change one of them", it.key(),
                    shown_(culprit->value), place_(culprit->file, culprit->line), shown_(it.value()), place_(item.file, line))));
            }
            from[it.key()].push_back({item.file, line, it.value()});
        }
    }
    return out;
}

// The order packages are taken from: the file's own, else the one the SubOSes it is built on agree about.
std::expected<Json, ReadError> merge_platforms_(const std::vector<Item>& items) {
    const auto of = [](const Item& item) { return item.declaration.settings.value("platforms", Json::array()); };
    if (auto own = of(items.back()); !own.empty()) return own;
    const Item* first = nullptr;
    for (const auto& item : items) {
        if (of(item).empty()) continue;
        if (!first) { first = &item; continue; }
        if (of(*first) == of(item)) continue;
        return std::unexpected(conflict_(items.back().file, 0, "platforms", std::format(
            "platforms is {} in {} and {} in {}; set it in {} to say which holds", of(*first).dump(), first->file.filename().string(),
            of(item).dump(), item.file.filename().string(), items.back().file.filename().string())));
    }
    return first ? of(*first) : Json::array();
}

// `[[index]]`: a source by name; the file's own wins over what it is built on, and two that differ are the file's to settle.
std::expected<Json, ReadError> merge_indexes_(const std::vector<Item>& items) {
    Json out = Json::array();
    std::map<std::string, std::pair<std::size_t, fs::path>> at;
    const auto& own = items.back();
    std::set<std::string> own_names;
    if (const auto t = own.declaration.settings.find("index_repos"); t != own.declaration.settings.end() && t->is_array())
        for (const auto& e : *t) own_names.insert(e.value("name", e.dump()));
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto t = items[i].declaration.settings.find("index_repos");
        if (t == items[i].declaration.settings.end() || !t->is_array()) continue;
        for (const auto& entry : *t) {
            const auto name = entry.value("name", entry.dump());
            if (const auto prev = at.find(name); prev != at.end()) {
                if (out[prev->second.first] != entry && i + 1 != items.size() && !own_names.contains(name))
                    return std::unexpected(conflict_(own.file, 0, name, std::format(
                        "index {} is {} in {} and {} in {}; set it in {} to say which holds", name, out[prev->second.first].dump(),
                        prev->second.second.filename().string(), entry.dump(), items[i].file.filename().string(), own.file.filename().string())));
                out[prev->second.first] = entry;
                prev->second.second = items[i].file;
            } else {
                at[name] = {out.size(), items[i].file};
                out.push_back(entry);
            }
        }
    }
    return out;
}

// The files a file is built on, depth first, the file last; a file met twice is placed once.
std::expected<void, ReadError> flatten_(const fs::path& file, std::vector<fs::path>& stack, std::set<fs::path>& done,
                                        std::vector<Item>& items, bool& implicit, bool top) {
    const auto id = fs::absolute(file).lexically_normal();
    if (std::ranges::find(stack, id) != stack.end()) {
        return std::unexpected(ReadError{
            .message = std::format("{}: {} is built on itself ({}); a SubOS is built on SubOSes below it", file.string(),
                                   file.filename().string(), stack.size() > 1 ? stack.back().filename().string() + " names it" : "it names itself"),
            .text = std::format("{} is built on itself", file.filename().string()), .file = file.string()});
    }
    auto read = view::read(file, Declares::Project);
    if (!read) return std::unexpected(read.error());
    stack.push_back(id);
    std::vector<std::pair<fs::path, int>> bases;
    for (const auto& b : read->bases) bases.push_back({file.parent_path() / b.file, b.line});
    const bool standalone = read->subos && read->subos->standalone;
    if (bases.empty() && !standalone && variant_of(file.filename().string()) && fs::is_regular_file(file.parent_path() / "xlings.toml")) {
        bases.push_back({file.parent_path() / "xlings.toml", 0});
        if (top) implicit = true;
    }
    for (const auto& [base, line] : bases) {
        std::error_code ec;
        if (!fs::is_regular_file(base, ec))
            return std::unexpected(ReadError{
                .message = std::format("{}:{}: {} is not here; a SubOS is built on a file beside this one", file.string(), line, base.filename().string()),
                .text = std::format("{} is not here", base.filename().string()), .file = file.string(), .line = line,
                .key = base.filename().string()});
        if (done.contains(fs::absolute(base).lexically_normal())) continue;
        if (auto below = flatten_(base, stack, done, items, implicit, false); !below) return std::unexpected(below.error());
    }
    stack.pop_back();
    done.insert(id);
    items.push_back({file, std::move(*read)});
    return {};
}

}  // namespace

std::vector<std::string> variants(const fs::path& root) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) { ec.clear(); continue; }
        if (const auto name = variant_of(it->path().filename().string())) out.push_back(*name);
    }
    std::ranges::sort(out);
    return out;
}

std::vector<lock::Declared> declared_on(const Json& workspace, const platforms::Here& here) {
    std::vector<lock::Declared> out;
    if (!workspace.is_object()) return out;
    const auto order = here.platforms();
    const auto machine = here.machine().substr(0, here.machine().find('-'));
    for (auto it = workspace.begin(); it != workspace.end(); ++it) {
        std::string constraint;
        if (it->is_string()) constraint = it->get<std::string>();
        else if (it->is_object()) {
            const auto of = [&](std::string_view key) -> std::optional<std::string> {
                const auto p = it->find(key);
                return p != it->end() && p->is_string() ? std::optional(p->get<std::string>()) : std::nullopt;
            };
            std::optional<std::string> found;
            for (const auto& platform : order)
                if (auto text = of(platform)) {
                    found = platform == machine ? std::move(*text) : platforms::with(*text, platform);
                    break;
                }
            if (!found) found = of("default");
            if (!found) continue;
            constraint = std::move(*found);
        }
        else continue;   // a person's .xlings.json may hold what declares nothing
        out.push_back({it.key(), constraint});
    }
    return out;
}

std::optional<std::string> join_constraints(std::string_view a, std::string_view b) {
    if (a == b) return std::string(a);
    // A platform that one of them states is what both are for; two that differ are no one release's.
    if (const auto pa = platforms::split(a), pb = platforms::split(b); !pa.platform.empty() || !pb.platform.empty()) {
        if (!pa.platform.empty() && !pb.platform.empty() && pa.platform != pb.platform) return std::nullopt;
        const auto joined = join_constraints(pa.version, pb.version);
        return joined.transform([&](const std::string& text) { return platforms::with(text, platforms::word(!pa.platform.empty() ? a : b)); });
    }
    const auto ra = semver::parse_range(a), rb = semver::parse_range(b);
    if (!ra || !rb) return std::nullopt;   // a name the index keys, and another: nothing holds for both
    const auto exact = [](const semver::Range& r) -> const semver::Constraint* {
        return r.constraints.size() == 1 && r.constraints.front().op == semver::Op::Eq ? &r.constraints.front() : nullptr;
    };
    if (const auto* e = exact(*ra)) return semver::satisfies(e->ver, *rb) ? std::optional(std::string(a)) : std::nullopt;
    if (const auto* e = exact(*rb)) return semver::satisfies(e->ver, *ra) ? std::optional(std::string(b)) : std::nullopt;
    const semver::Constraint* lower = nullptr;
    const semver::Constraint* upper = nullptr;
    for (const auto* range : {&*ra, &*rb}) {
        for (const auto& c : range->constraints) {
            const bool is_lower = c.op == semver::Op::Gt || c.op == semver::Op::Gte;
            auto*& slot = is_lower ? lower : upper;
            if (!slot) { slot = &c; continue; }
            const auto order = semver::compare_versions(c.ver, slot->ver);
            // The tighter bound: the higher lower one, the lower upper one; at the same version the strict one.
            const bool tighter = is_lower ? order > 0 : order < 0;
            const bool stricter = order == 0 && (c.op == semver::Op::Gt || c.op == semver::Op::Lt);
            if (tighter || stricter) slot = &c;
        }
    }
    if (lower && upper) {
        const auto order = semver::compare_versions(lower->ver, upper->ver);
        const bool open = lower->op == semver::Op::Gt || upper->op == semver::Op::Lt;
        if (order > 0 || (order == 0 && open)) return std::nullopt;
    }
    // A version as written; a bound the grammar made (`^16`'s upper one) carries its numbers and no text.
    const auto shown = [](const semver::Version& v) {
        if (!v.raw.empty()) return v.raw;
        std::string out;
        for (const auto& s : v.segs) out += (out.empty() ? "" : ".") + (s.isNum ? std::to_string(s.num) : s.text);
        return out;
    };
    const auto text = [&](const semver::Constraint& c) {
        const char* op = c.op == semver::Op::Gt ? ">" : c.op == semver::Op::Gte ? ">=" : c.op == semver::Op::Lt ? "<" : "<=";
        return std::format("{}{}", op, shown(c.ver));
    };
    std::string out;
    if (lower) out = text(*lower);
    if (upper) out += (out.empty() ? "" : " ") + text(*upper);
    return out;
}

std::expected<Composed, ReadError> compose(const fs::path& file) {
    std::vector<Item> items;
    std::vector<fs::path> stack;
    std::set<fs::path> done;
    bool implicit = false;
    if (auto flat = flatten_(file, stack, done, items, implicit, true); !flat) return std::unexpected(flat.error());
    Composed out;
    out.implicit = implicit;
    out.declaration = items.back().declaration;
    out.settings = Json::object();
    auto dependencies = merge_dependencies_(items);
    if (!dependencies) return std::unexpected(dependencies.error());
    out.settings["workspace"] = std::move(*dependencies);
    for (const auto& [table, toml_table] : {std::pair{"envs", "envs"}, std::pair{"runners", "runners"}, std::pair{"bindings", "bindings"}}) {
        auto merged = merge_flat_(items, table, toml_table);
        if (!merged) return std::unexpected(merged.error());
        if (!merged->empty() || out.declaration.settings.contains(table)) out.settings[table] = std::move(*merged);
    }
    if (std::ranges::any_of(items, [](const Item& i) { return i.declaration.settings.contains("index_repos"); })) {
        auto indexes = merge_indexes_(items);
        if (!indexes) return std::unexpected(indexes.error());
        out.settings["index_repos"] = std::move(*indexes);
    }
    if (auto platforms = merge_platforms_(items); !platforms) return std::unexpected(platforms.error());
    else if (!platforms->empty()) out.settings["platforms"] = std::move(*platforms);
    // The boundary is the file's own (D124): a SubOS it is built on does not loosen or tighten it.
    if (const auto p = out.declaration.settings.find("policy"); p != out.declaration.settings.end()) out.settings["policy"] = *p;
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        out.files.push_back(it->file);
        if (it != items.rbegin()) out.bases.push_back(variant_of(it->file.filename().string()).value_or(std::string{}));
    }
    return out;
}

}  // namespace xlings::view
