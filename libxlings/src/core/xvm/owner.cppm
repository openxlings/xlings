export module xlings.core.xvm.owner;

import std;

import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;

// Which PACKAGE does a versions-DB entry belong to?
//
// `self doctor` finds problems in terms of xvm TARGETS -- `nm@20.1.7`,
// `cc@15.1.0`, `VBoxHeadless@config:7.2.8`. Every remedy it can offer is in
// terms of PACKAGES -- `xlings install llvm@20.1.7`. The two are not the same
// thing and the gap is not cosmetic: `xlings install nm@20.1.7` is a command
// that cannot succeed, because no package is called `nm`. Handing a user
// twenty of those is worse than handing them nothing, because they will run
// them.
//
// Pure over (db, path strings): no filesystem, no catalog, no network, so the
// whole resolution order is reachable from unit tests. Confirming a candidate
// against the index is the CALLER's job -- that part does need the catalog --
// and this module deliberately produces candidates rather than answers.
export namespace xlings::xvm {

// Candidate owners for a (target, version), most trustworthy first.
//
// Returned as a list rather than an answer because "is this installable" can
// only be settled against the catalog, which this module has no business
// touching. The caller probes them in order and takes the first that resolves.
//
//   1. the recorded provider. Present on anything a current client wrote, and
//      authoritative when it is.
//   2. the payload path. Recorded by the installer (coordinate_from_payload_path,
//      xvm/db.cppm). Placed above the
//      target's own name because it is the only candidate that survives a
//      record written by another platform.
//   3. the target itself. The 0.4.69 anchor entries ARE package-named
//      (`llvm@20.1.7`, `linux-headers@5.11.1`).
//   4. a binding root reachable from here, for a member whose own name means
//      nothing to the index.
std::vector<InstallCoordinate>
owner_candidates(const VersionDB& db,
                 const std::string& target,
                 const std::string& version);

// The owner a RECORD proves, or nothing.
//
// `owner_candidates` ends with guesses -- the target's own name, a binding
// root -- because its caller confirms each one against the catalog before
// printing it. A caller that cannot (dispatch, `use`: the error path, no index
// loaded) must not print a guess as a command. Measured on a real home, 218 of
// 338 program names are not package names, and `xlings install g++` is what
// the guess produces for every one of them. This returns only what the
// installer WROTE -- the recorded provider, or the payload path it recorded --
// and nullopt otherwise, so the caller can offer `xlings search <name>`, which
// always runs, instead of a command that cannot.
std::optional<InstallCoordinate>
recorded_owner(const VersionDB& db,
               const std::string& target,
               const std::string& version);
// The same of a record in hand. Its path alone does not say it: a package registers a program in another's directory
// where it is a script the other's interpreter runs (`git-filter-repo`, in python's).
std::optional<InstallCoordinate> recorded_owner(const VData& data);

// The package a registered version is of, its namespace stated (`xim` where the record states none), and its version
// as the package numbers it -- the key of a flavored one is not that (`3.0.0-intel`). What the record proves; where it
// proves nothing, the program's own name, as records before the providers were written (design 2026-12-27 §9.2, D244).
InstallCoordinate package_of(const VersionDB& db, const std::string& target, const std::string& key);

// The key under which `package` (`ns:name`, or `name` of the default index) registered `target` at `version`; empty
// when it did not. Two packages may have registered the program, so the version alone does not say which key.
std::string key_of_package(const VersionDB& db, const std::string& target, std::string_view package,
                           std::string_view version);

// The registration a package's release is reached from: that of its own name, else the first of its commands
// (`tealdeer` registers `tldr`). Target and key; nullopt when it registered nothing.
std::optional<std::pair<std::string, std::string>>
registration_of_package(const VersionDB& db, std::string_view package, std::string_view version);

// A package by its name, and the versions of it that one scope took in.
struct NamedPackage {
    std::string id;                      // as `normalized_package` spells it: `duo`, `intel:duo`
    std::vector<std::string> versions;   // as the package numbers them, newest first
    std::string active;                  // the one that serves the command of its name; empty when none does
};

// The packages called `name` in a scope: `installed` and `active` are its workspace, `configured` the identities it
// recorded (`intel:duo@3.0.0`), which also hold a package without a command of its own name. The default index's first.
std::vector<NamedPackage> packages_named(const VersionDB& db, const WorkspaceInstalled& installed, const Workspace& active,
                                         std::span<const std::string> configured, const std::string& name);

// Which of them a bare name means (design 2026-12-27 §9.2, D245): the default index's, else the only one. nullptr when
// there is none, and when several other indexes' are there and the name does not choose.
const NamedPackage* bare_choice(std::span<const NamedPackage> packages);

// Does this payload path demonstrably belong to a DIFFERENT package?
//
// The versions DB is keyed by xvm TARGET -- a program name -- while every
// other answer to "is this installed" is keyed by package identity. A caller
// holding a DB entry and a package therefore has to ask whether the two are
// even about the same thing, and `coordinate_from_payload_path` is what can
// tell it: the installer wrote that path, so it carries the identity.
//
// POLARITY IS DELIBERATE, and the name says which way. This answers
// "can I PROVE this is someone else's", not "is this mine". A path that does
// not parse as a store coordinate -- a self-managed tool, a relocated payload,
// anything outside `xpkgs/` -- proves nothing and returns false, so a caller
// written against this predicate keeps its old behaviour everywhere except
// where ownership is actually contradicted. A `is_mine`-shaped predicate would
// have had to return false there too, and would have silently reclassified
// every unparseable path as a mismatch.
//
// Refs: mcpp#533, where a `compat:libdrm` install was skipped because
// `xim:libdrm` at the same upstream version was in the store.
[[nodiscard]] bool
payload_path_names_another_package(std::string_view payloadPath,
                                   std::string_view ns,
                                   std::string_view package);

}  // namespace xlings::xvm
