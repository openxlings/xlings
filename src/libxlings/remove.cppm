// Taking packages out of a scope. What goes is decided first, as a value with its reasons;
// applying it asks nothing. A version a dependent is bound to is in use and stays (design
// 2026-12-14 D103); the plan says who it is bound by.
export module libxlings.remove;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::remove {

// Which versions of one package.
struct Selection {
    std::string package;        // the package's name, with or without its namespace; no version
    std::string older_than;     // empty: every version nothing uses; else those strictly older than this one
};

// One version a plan removes.
struct Going {
    PackageRef package;                         // namespace, name and version, all stated
    std::filesystem::path dir;                  // its payload
    std::uint64_t bytes{};
    std::uint64_t files{};
    std::vector<std::string> environments;      // every environment of the home it is installed in
};

// One version a plan keeps, and why.
struct Keeping {
    std::string version;
    std::string reason;         // active in an environment or a known project, the running program, bound by a dependent, unreadable record
};

// What a removal would do, as a value: what goes, what stays and why, what it frees.
struct Plan {
    Selection selection;
    std::string package;                        // the package, as the index names it, without index
    std::vector<Going> removing;
    std::vector<Keeping> keeping;
    std::vector<std::string> missing_projects;  // known projects whose directory is gone (the library forgets none)
    bool nothing_installed{false};              // no version of the package, or none older, is installed
    std::uint64_t bytes{};                      // what `removing` frees
    [[nodiscard]] bool empty() const { return removing.empty(); }
};

// What `selection` would remove and what it keeps. Changes nothing.
[[nodiscard]] Result<Plan> plan(const Scope& scope, const Selection& selection, const Call& call = {});

// Removes what the plan names, in every environment each version is installed in. A version the
// plan names that became in use since is not removed again: a refusal is the `Problem`.
[[nodiscard]] Result<void> apply(const Scope& scope, const Plan& plan, const Call& call = {});

struct VersionOptions {
    bool force{false};      // remove although a dependent is bound to it
};

// One named version, in this scope. The removal check of the plan applies; `force` breaks it.
[[nodiscard]] Result<Change> version(const Scope& scope, const PackageRef& package, const VersionOptions& options = {},
                                     const Call& call = {});

}  // namespace libxlings::remove
