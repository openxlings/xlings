// The version graph of a home (design 2026-12-14, E1, E5): its packages and versions as nodes, and
// the edges a dependent version recorded when it was installed -- to a package, with the range
// it wrote and how it is bound -- from which the question of a switch is answered.
//
// An edge goes from a version of one package to another package, not to one of its versions: the
// range is part of the edge, so a new version of the dependency needs no rewrite. A scope's state
// is a plane over the graph: each package has at most one active version, and the versions its
// bound edges resolved to are reachable from it. `use` asks what moving a package does to the
// versions that depend on it, one step out: switching X changes no dependent's version, so a
// dependent of a dependent is not affected.
//
// The graph is read from what the installs wrote (`.xlings-resolution.json` of each payload), by
// a scan of small files; nothing here holds state that could disagree with them.
export module xlings.core.xvm.graph;

import std;
import nlohmann.json;
import xlings.core.semver;
import xlings.core.xvm.types;

export namespace xlings::xvm::graph {

enum class Kind { bound, follow };

struct Edge {
    std::string from;       // the dependent: "<package>@<version>"
    std::string to;         // the package depended on, by its bare name ("glibc")
    std::string range;      // the constraint written after '@', empty when none
    std::string resolved;   // the version the dependency resolved to when the dependent was installed
    Kind kind{Kind::bound};
};

struct Graph {
    std::vector<Edge> edges;
    // The edges that end at `package` (a bare name).
    [[nodiscard]] std::vector<const Edge*> into(std::string_view package) const;
};

// A package at a version, in a scope's plane (the packages the scope has active).
struct Node {
    std::string package;
    std::string version;
    bool operator==(const Node&) const = default;
};

// The scope's `[bindings]` over the edges the recipes wrote: `<package>.<dependency>` to `bound` or
// `follow` (XT-30). An edge a key does not name keeps its kind.
void apply_bindings(Graph& graph, const std::map<std::string, std::string>& bindings);

// The edges one payload's resolution record states (nothing for a record that is not one).
void add_record(Graph& graph, const nlohmann::json& record);

// The graph of the payloads under a store root (`<home>/data/xpkgs`): every
// `<payload>/<version>/.xlings-resolution.json`.
Graph read(const std::filesystem::path& store);

// The graph of every store a scope reads.
Graph read(std::span<const std::filesystem::path> stores);

// A package moved to a version, with the versions installed of it (what a refusal offers).
struct Move {
    std::string package;
    std::string to;
    std::vector<std::string> installed;
};

// A `follow` edge a move would break: the dependent, its range, and the installed versions that
// would satisfy every `follow` range that ends at the package.
struct Breaks {
    Node dependent;
    std::string package;
    std::string range;
    std::vector<std::string> allowed;
};

// A `bound` edge whose range the new active version is outside of: the dependent keeps the version
// it was bound to, and is told once.
struct Notice {
    Node dependent;
    std::string package;
    std::string range;
    std::string boundTo;
    std::string now;
};

struct Verdict {
    std::vector<Breaks> refusals;
    std::vector<Notice> notices;
};

// What moving `moves` does to the dependents in the reachable set of `active`: the active
// versions, and the versions their `bound` edges resolved to, repeated.
Verdict check_use(const Graph& graph, std::span<const Node> active, std::span<const Move> moves);

// The `follow` edges of the reachable versions whose package is active at a version outside the
// range: what `use --force`, or an install that moved a version, left behind. `installed` names the
// versions of each package this scope has (what a repair offers).
std::vector<Breaks> outside(const Graph& graph, std::span<const Node> active,
                            const std::map<std::string, std::vector<std::string>>& installed);

// The package a registration belongs to, by its recorded provider or the store path of its payload
// ("" when neither names one).
std::string package_of(const VData& data);

// The plane of a scope: the package and version of every active registration.
std::vector<Node> plane_of(const VersionDB& db, const Workspace& workspace);

}  // namespace xlings::xvm::graph
