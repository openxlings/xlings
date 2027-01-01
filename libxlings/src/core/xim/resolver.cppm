export module xlings.core.xim.resolver;

import std;
import mcpplibs.xpkg;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.index;
import xlings.core.xim.catalog;
import xlings.core.xim.install_state;
import xlings.core.config;
import xlings.core.xim.compatibility;
import xlings.core.xim.hook_tools;
import luban.platform;

export namespace xlings::xim {

// Color for cycle detection (white/gray/black DFS)
enum class Color_ { White, Gray, Black };

// Parse a target like "gcc@15" into (name, version_hint)
std::pair<std::string, std::string> parse_target_(const std::string& target);

std::string node_key_(std::string_view canonicalName, std::string_view version);

std::string node_key_(const PackageMatch& match);

// An installation tool orders the remaining graph after its own dependency
// closure. These Build edges do not become payload runtime dependencies.
std::expected<void, std::string> require_install_tool(InstallPlan& plan,
                                                     std::string_view toolKey);

// What version of `package` THIS SUBOS is pinned to, if any: the package's own
// version, for the name as the target writes it (`xim:gcc`, `gcc`, `intel:duo`).
// Another index's package of the same name is another package, whatever is
// active under that name (design 2026-12-27 §9.2, D244).
//
// Deliberately not called "active": the caller answers from a precedence, and
// the top tier is what the subos DECLARES rather than what happens to be
// installed. A declared runtime is a decision; an active version is an
// accident of install order. See the comment on the pin function below.
//
// Injected rather than read here so the resolver stays free of Config/xvm.
using SubosVersionFn = std::function<std::string(const std::string& package)>;

// Rewrite a target so this subos's own answer wins over the index's newest.
//
// "No version given" means "any version will do", not "give me the latest".
// The two only look alike when nothing is installed yet; once something is,
// the difference is whether installing a small tool silently replaces the
// toolchain underneath it. So a target whose constraint the subos's version
// already satisfies is pinned to that version, which makes it resolve as
// already-installed and drop out of the plan.
//
// THE MECHANISM IS INDIFFERENT TO WHICH TIER ANSWERED, and that is the point.
// It used to be fed "what is active", which cannot speak before the first
// install -- so on a fresh home the runtime a subos declares lost to whatever
// a `>=` dependency resolved to, and the subos ended up running a libc it did
// not declare. Fixing that needed no change here: the same pin, asked a
// better question. `subosVersionOf` is where the precedence lives.
//
// Constraint satisfaction is semver::satisfies_expr -- the same grammar
// catalog.cppm selects with -- so `@3`, `@^1.2` and `>=1.0 <2.0` mean here
// exactly what they mean there. Returns `target` unchanged when the subos has
// no answer or that answer does not satisfy: a pin never produces a version
// the target excluded, so a package demanding a libc this subos does not have
// still resolves normally and is caught downstream by runtime_status().
//
// `exactKey(target)` says the target's version is a key of its index entries
// (design 2026-11-27 §7.1, Exact): then only that version answers it -- an
// active 2.44.3 does not stand in for the entry 2.44 (#739). A range (`~2.44`,
// `2`) is still met by what is active.
using ExactKeyFn = std::function<bool(const std::string& target)>;
std::string pin_target_to_subos(const std::string& target,
                                const SubosVersionFn& subosVersionOf,
                                const ExactKeyFn& exactKey = {});

// Resolve targets into a full install plan.
//
// platform: the one everything is taken from, `linux` or `openkal`; empty is the scope's order
// (Config::platforms), which is what a command asks. Each node has the one it was taken from.
//
// `subosVersionOf` is what makes dependency expansion aware of the workspace it is
// expanding into. Without it every unpinned dependency resolves to the
// index's newest version, so installing anything that depends on a toolchain
// re-installs that toolchain. Optional so the resolver stays unit-testable
// without a home directory. `kind` propagates from parent: a Runtime
// parent's runtime_deps stay Runtime; a Runtime parent's build_deps become
// Build; once a subtree is Build every transitive dep stays Build (it is
// only present to serve an upstream consumer's build, not the user's active
// workspace).
std::expected<InstallPlan, std::string>
resolve(PackageCatalog& catalog,
        std::span<const std::string> targets,
        const std::string& platform,
        const SubosVersionFn& subosVersionOf = {},
        const std::string& hostArch = host_architecture(),
        // Whether a dependency at an earlier revision is replaced too, and not only what `targets` name.
        bool renew = false,
        // A package whose programs the hooks run by, put before every other one the plan installs where one of their
        // recipes may start a shell. Where no index has it the plan is as it is without.
        const std::string& hookTools = hook_tools::wanted());

// Where a usable payload is not at the index's revision, the node is described by the recipe the payload keeps: what it
// exports and configures is what is there, and not what the index's newer recipe would have made (design 2026-12-29
// D275). The index's recipe describes one that kept none.
void describe_by_payload(PlanNode& node, const std::filesystem::path& payload);

} // namespace xlings::xim
