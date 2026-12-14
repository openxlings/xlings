module xlings.core.xvm.graph;

import std;
import nlohmann.json;
import xlings.core.semver;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;

namespace xlings::xvm::graph {

namespace {

std::string bare(std::string_view name) {
    const auto colon = name.find(':');
    return std::string(colon == std::string_view::npos ? name : name.substr(colon + 1));
}

// "<name>@<version>" of a record's identity, its package part bare.
std::pair<std::string, std::string> split_identity(std::string_view identity) {
    const auto at = identity.rfind('@');
    if (at == std::string_view::npos) return {bare(identity), {}};
    return {bare(identity.substr(0, at)), std::string(identity.substr(at + 1))};
}

bool within(std::string_view version, std::string_view range) {
    return range.empty() || semver::satisfies_expr(version, range);
}

}  // namespace

std::vector<const Edge*> Graph::into(std::string_view package) const {
    std::vector<const Edge*> out;
    for (const auto& edge : edges)
        if (edge.to == package) out.push_back(&edge);
    return out;
}

void add_record(Graph& graph, const nlohmann::json& record) {
    if (!record.is_object() || !record.contains("package") || !record["package"].is_string()) return;
    const auto [package, version] = split_identity(record["package"].get<std::string>());
    if (package.empty() || version.empty()) return;
    const auto deps = record.find("deps");
    if (deps == record.end() || !deps->is_array()) return;
    for (const auto& dep : *deps) {
        if (!dep.is_object()) continue;
        const auto spec = dep.value("spec", std::string());
        Edge edge;
        edge.from = package + "@" + version;
        // The package part of the spec: before '@', or before a comparison written without one.
        const auto cut = spec.find_first_of("@<>=^~");
        edge.to = bare(spec.substr(0, cut));
        if (edge.to.empty()) edge.to = dep.value("name", std::string());
        if (cut != std::string::npos) edge.range = spec.substr(spec[cut] == '@' ? cut + 1 : cut);
        edge.resolved = dep.value("version", std::string());
        edge.kind = dep.value("bind", std::string("bound")) == "follow" ? Kind::follow : Kind::bound;
        if (!edge.to.empty()) graph.edges.push_back(std::move(edge));
    }
}

void apply_bindings(Graph& graph, const std::map<std::string, std::string>& bindings) {
    if (bindings.empty()) return;
    for (auto& edge : graph.edges) {
        const auto key = split_identity(edge.from).first + "." + edge.to;
        if (const auto it = bindings.find(key); it != bindings.end())
            edge.kind = it->second == "follow" ? Kind::follow : Kind::bound;
    }
}

Graph read(const std::filesystem::path& store) {
    namespace fs = std::filesystem;
    Graph graph;
    std::error_code ec;
    for (fs::directory_iterator package(store, fs::directory_options::skip_permission_denied, ec);
         !ec && package != fs::directory_iterator(); package.increment(ec)) {
        std::error_code inner;
        for (fs::directory_iterator version(package->path(), fs::directory_options::skip_permission_denied, inner);
             !inner && version != fs::directory_iterator(); version.increment(inner)) {
            const auto file = version->path() / ".xlings-resolution.json";
            std::ifstream in(file);
            if (!in) continue;
            // A record that cannot be read is no edge: the graph is derived, and doctor reports the record.
            add_record(graph, nlohmann::json::parse(in, nullptr, false));
        }
    }
    return graph;
}

Graph read(std::span<const std::filesystem::path> stores) {
    Graph graph;
    for (const auto& store : stores) {
        auto part = read(store);
        graph.edges.insert(graph.edges.end(), std::make_move_iterator(part.edges.begin()),
                           std::make_move_iterator(part.edges.end()));
    }
    return graph;
}

namespace {

// The reachable set: the active versions and what their `bound` edges resolved to, repeated.
std::set<std::pair<std::string, std::string>> reachable_of(const Graph& graph, std::span<const Node> active) {
    std::set<std::pair<std::string, std::string>> reachable;
    std::vector<std::pair<std::string, std::string>> frontier;
    for (const auto& node : active)
        if (reachable.insert({node.package, node.version}).second) frontier.push_back({node.package, node.version});
    while (!frontier.empty()) {
        const auto [package, version] = frontier.back();
        frontier.pop_back();
        for (const auto& edge : graph.edges) {
            if (edge.from != package + "@" + version || edge.kind != Kind::bound || edge.resolved.empty()) continue;
            if (reachable.insert({edge.to, edge.resolved}).second) frontier.push_back({edge.to, edge.resolved});
        }
    }
    return reachable;
}

}  // namespace

std::vector<Breaks> outside(const Graph& graph, std::span<const Node> active,
                            const std::map<std::string, std::vector<std::string>>& installed) {
    const auto reachable = reachable_of(graph, active);
    std::vector<Breaks> out;
    for (const auto& edge : graph.edges) {
        if (edge.kind != Kind::follow) continue;
        const auto [package, version] = split_identity(edge.from);
        if (!reachable.contains({package, version})) continue;
        const auto now = std::ranges::find(active, edge.to, &Node::package);
        if (now == active.end() || within(now->version, edge.range)) continue;
        std::vector<std::string> allowed;
        if (const auto have = installed.find(edge.to); have != installed.end())
            for (const auto& candidate : have->second)
                if (within(candidate, edge.range)) allowed.push_back(candidate);
        std::ranges::sort(allowed, [](const std::string& a, const std::string& b) { return semver::compare(a, b) > 0; });
        out.push_back({{package, version}, edge.to, edge.range, std::move(allowed)});
    }
    return out;
}

Verdict check_use(const Graph& graph, std::span<const Node> active, std::span<const Move> moves) {
    const auto reachable = reachable_of(graph, active);

    Verdict verdict;
    for (const auto& move : moves) {
        std::vector<const Edge*> follows;
        for (const auto* edge : graph.into(move.package)) {
            const auto [package, version] = split_identity(edge->from);
            if (!reachable.contains({package, version})) continue;
            // The package being moved does not depend on itself.
            if (package == move.package) continue;
            if (edge->kind == Kind::follow) follows.push_back(edge);
        }
        // The installed versions every `follow` range at once allows: the offer of a refusal.
        std::vector<std::string> allowed;
        for (const auto& version : move.installed)
            if (std::ranges::all_of(follows, [&](const Edge* e) { return within(version, e->range); })) allowed.push_back(version);
        std::ranges::sort(allowed, [](const std::string& a, const std::string& b) { return semver::compare(a, b) > 0; });

        std::set<std::string> told;
        for (const auto* edge : graph.into(move.package)) {
            const auto [package, version] = split_identity(edge->from);
            if (!reachable.contains({package, version}) || package == move.package) continue;
            if (within(move.to, edge->range)) continue;
            if (edge->kind == Kind::follow) {
                verdict.refusals.push_back({{package, version}, move.package, edge->range, allowed});
            } else if (edge->resolved != move.to && told.insert(edge->from).second) {
                verdict.notices.push_back({{package, version}, move.package, edge->range, edge->resolved, move.to});
            }
        }
    }
    return verdict;
}

std::string package_of(const VData& data) {
    if (data.bindingGroup && !data.bindingGroup->provider.empty()) return bare(data.bindingGroup->provider);
    if (const auto coordinate = coordinate_from_payload_path(data.path)) return coordinate->package;
    return {};
}

std::vector<Node> plane_of(const VersionDB& db, const Workspace& workspace) {
    std::vector<Node> plane;
    for (const auto& [target, key] : workspace) {
        const auto info = db.find(target);
        if (info == db.end()) continue;
        const auto data = info->second.versions.find(key);
        if (data == info->second.versions.end()) continue;
        Node node{package_of(data->second), strip_namespace(key)};
        if (!node.package.empty() && std::ranges::find(plane, node) == plane.end()) plane.push_back(std::move(node));
    }
    return plane;
}

}  // namespace xlings::xvm::graph
