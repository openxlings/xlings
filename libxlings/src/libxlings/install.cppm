// Putting packages into a scope: what an install would do, and doing it. The plan is a value a
// caller may show, store or send; applying it asks nothing (the caller already decided).
export module libxlings.install;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::install {

// What an install may be asked beyond the packages.
struct Options {
    bool activate{false};       // make an installed version the active one even when another is
    bool reconfigure{false};    // run each package's configuration again, even where it is current
    // Select no version in the scope, not even the first of a program: the payload, its version record and
    // its configuration only, used by its path (feature `install_keep_selection`; mcpp's scope).
    bool keep_selection{false};
    // A directory `store::download` wrote: its archives are taken before any other source and its
    // index snapshots resolve the request, for this call only (feature `store_bundle`). Empty: none.
    std::filesystem::path bundle;
};

// One package the install would put in place, dependencies included.
struct Step {
    PackageRef package;         // namespace, name and version, all stated
    std::string note;           // why it is done again, when it is ("reinstall: recipe revision 1, installed revision 0"); else empty
    int revision{};             // the packaging revision the recipe declares
};

// What an install would do, as a value: the request and the steps it resolves to.
struct Plan {
    std::vector<PackageRef> requested;      // what was asked
    std::vector<Step> steps;                // in install order; empty when everything asked is in place
    Options options;
    [[nodiscard]] bool empty() const { return steps.empty(); }
};

// What installing `packages` into `scope` would do. Changes nothing and fetches no payload.
[[nodiscard]] Result<Plan> plan(const Scope& scope, std::span<const PackageRef> packages,
                                const Options& options = {}, const Call& call = {});

// Does what the plan names. The plan's requests are resolved again as this runs: an index that
// moved in between is the index's answer, and the observer hears each step.
[[nodiscard]] Result<Change> apply(const Scope& scope, const Plan& plan, const Call& call = {});

// Makes a project scope (Home::project) what its declaration asks on this machine, as `xlings install`
// with no package does: the packages it and the files it is built on declare, resolved with the
// versions their locks keep first; its [envs] and [policy] taken into the scope's state. Neither the
// declaration nor a lock is written: the commands write them. A lock that does not satisfy the
// declaration is `scope.lock_stale`, a declaration that cannot be used its own code, and nothing is
// installed. A scope that is no project's is `libxlings.invalid_input`. `options.bundle` and
// `options.reconfigure` apply; the declaration decides the rest. Feature `install_declared`.
[[nodiscard]] Result<Change> declared(const Scope& scope, const Options& options = {}, const Call& call = {});

}  // namespace libxlings::install
