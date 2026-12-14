// What a package reference means on this machine, without installing anything: which package and
// version it resolves to, where its payload is, and whether that payload is there, whole and
// current. Reads the index copy on disk; fetches nothing.
export module libxlings.resolve;

import std;
import libxlings.events;
import libxlings.home;
import libxlings.package;

export namespace libxlings::resolve {

enum class Origin {
    absent,     // not in any store this home reads
    local,      // in the home's own store
    upstream,   // in a read-only upstream store
};

// What one reference resolved to and what its payload is here.
// What one package reference means on this machine.
struct Payload {
    PackageRef request;                     // as asked
    std::optional<PackageRef> package;      // as resolved; empty when the reference did not resolve
    std::string unresolved;                 // why it did not resolve (set exactly when `package` is empty)
    std::filesystem::path dir;              // where its payload is, or would be
    Origin origin{Origin::absent};
    int revision{};                         // the recipe's packaging revision
    int installed_revision{};               // the one on disk
    bool complete{false};                   // the payload is whole (integrity only)
    bool usable{false};                     // an installed revision at or above the recipe's floor: enough to use it
    bool current{false};                    // the installed revision is the recipe's: no reinstall is due
};

// One answer per reference, in the order given. A reference that does not resolve is an answer
// (`unresolved`), not a failure of the call.
[[nodiscard]] Result<std::vector<Payload>> payloads(const Scope& scope, std::span<const PackageRef> packages,
                                                    const Call& call = {});

}  // namespace libxlings::resolve
