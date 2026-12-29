export module xlings.core.xvm.types;

import std;

export namespace xlings::xvm {

struct BindingGroupRef {
    std::string provider;
    std::string providerVersion;
    std::string group;
    std::string rootTarget;
    std::string rootVersion;
    bool operator==(const BindingGroupRef&) const = default;
};

struct HeaderAsset {
    std::string sourceDir;
    std::string destinationPrefix;
    bool operator==(const HeaderAsset&) const = default;
};

struct BindingIntegrityIssue {
    std::string code;
    std::string path;
    bool operator==(const BindingIntegrityIssue&) const = default;
};

// A command a runner package declares for a format (`runs`, libxpkg 0.0.70; design 2026-12-11 §7.2):
// `program` is one of the package's programs, `command` the argv with `${program}`, `${file}` and
// `${argv0}` in its words. Recorded on that program's registration, so a runner is chosen from the
// records alone.
struct RunsCommand {
    std::string program;
    std::vector<std::string> command;
    bool operator==(const RunsCommand&) const = default;
};

struct VData {
    std::string path;
    std::string sourceHome;  // borrowed registration provenance; empty means this home
    std::string sourceScope;
    std::string layerMetadata;  // retain unknown provenance keys on load/save
    // The mark of the system's record this was made from (home_config's `release_mark`): another mark there now, and
    // what is registered here is out of date (docs/specs/derived-state.md). Empty where an earlier client borrowed it.
    std::string sourceRecord;
    bool sourceConfigured { false };  // registered by its recipe here, not taken over from the system's
    std::string kind;
    std::string sourceName;
    std::string destinationName;
    std::string includedir;  // source header directory (e.g., xpkgs/openssl/3.1.5/include)
    std::string libdir;      // source library directory (e.g., xpkgs/glibc/2.39/lib64)

    // kind = "files": one asset the package places into the subos.
    //
    // Both ends are relative and must stay that way. A payload is shared
    // between subos and reference-counted, so an absolute destination
    // recorded against it would be right for the subos that installed it and
    // wrong for every other one. `fileSrc` is relative to the payload root,
    // `fileDst` to the subos root.
    std::string fileSrc;
    std::string fileDst;
    std::vector<std::string> alias;

    // How the program starts (design 2026-12-11 §7.2): `file` relative to the payload root, `${arch}`
    // expanded by the client (empty: the registered program itself); `format` its program format
    // (empty or `native`: the kernel's); `runner` the runner's package with an optional version
    // condition in the deps grammar (`xim:okrun>=0.7.1`, `xim:okrun@0.7.3`).
    std::string file;
    std::string format;
    std::string runner;
    // The formats this program runs, when its package declares `runs` for it.
    std::map<std::string, RunsCommand> runs;
    // The flavor the release registered this version under (libxpkg 0.0.79, xpkg §7.2): the version
    // key is then `<version>-<flavor>`. Empty for a version with none, and for every version an
    // older xlings registered, its flavor spelled into the key.
    std::string flavor;

    std::map<std::string, std::string> envs;
    std::optional<BindingGroupRef> bindingGroup;
    std::map<std::string, std::string> bindingMembers;
    std::vector<HeaderAsset> bindingHeaders;
    bool bindingMembersDeclared { false };
    bool bindingHeadersDeclared { false };
    std::vector<BindingIntegrityIssue> bindingIntegrityIssues;

    // Verbatim JSON text of every top-level binding field this build could
    // not read, keyed by field name.
    //
    // A field we failed to parse is a field we cannot re-emit from the parsed
    // model: rewriting the entry from `bindingGroup` / `bindingMembers` /
    // `bindingHeaders` alone silently drops whatever did not fit. Keeping the
    // original text makes load/save lossless even for a corrupt entry, which
    // is the precondition for offering to discard it -- a discard the user
    // asked for is a repair, the same discard as a side effect of saving is
    // data loss.
    //
    // Text rather than a JSON object so this stays a plain value type with no
    // dependency on the JSON library.
    std::map<std::string, std::string> bindingUnreadable;

    VData();
    ~VData();
    VData(const VData&);
    VData& operator=(const VData&);
    VData(VData&&);
    VData& operator=(VData&&);
    bool operator==(const VData&) const = default;
};

struct VInfo {
    std::string type;      // "program" | "lib"
    std::string filename;
    std::map<std::string, VData> versions;
    std::map<std::string, std::map<std::string, std::string>> bindings;

    VInfo();
    ~VInfo();
    VInfo(const VInfo&);
    VInfo& operator=(const VInfo&);
    VInfo(VInfo&&);
    VInfo& operator=(VInfo&&);
    bool operator==(const VInfo&) const = default;
};

using VersionDB = std::map<std::string, VInfo>;
using Workspace = std::map<std::string, std::string>;  // target -> active version

// Per-subos installed-version sets, sibling to Workspace.
//
// Workspace answers "which version is currently active for target T?"
// WorkspaceInstalled answers "which versions has this subos opted into for T?"
//
// The two maps are kept side-by-side rather than fused into one struct so
// that every existing reader of `Workspace` (shim dispatch, project-mode
// resolution, list/use, GC's by-target check) continues to compile and
// behave identically — `installed[]` is an additive concept that only
// surfaces in subos-aware code paths.
//
// Project-mode workspace (the user-authored .xlings.json under a project
// root) intentionally does NOT carry an installed[] set: project files
// declare intent ("we want gcc 15.1.0" / "{linux: ..., windows: ...}"),
// not runtime state. Only subos workspace files carry WorkspaceInstalled.
using WorkspaceInstalled = std::map<std::string, std::vector<std::string>>;

// Bundle for the subos `.xlings.json` workspace section: active version
// per target plus installed[] per target. Used by subos_workspace_from_json
// / subos_workspace_to_json. Kept distinct from Workspace so that callers
// that only ever needed the active version do not see the new field.
struct SubosWorkspace {
    Workspace active;
    WorkspaceInstalled installed;
    // Packages whose config() has run in this subos, keyed
    // "<ns>:<name>@<version>", valued by the recipe revision it ran at
    // (#632). Stored as a top-level sibling of `workspace` in the subos file,
    // never inside it: an older client reads every key of `workspace` as a
    // target name. Read and written by Config, not by the workspace codec.
    std::map<std::string, int> configured;
    // The host facts a configuration depends on (xpkg `host_facts`), keyed
    // like `configured`: each declared host file, and the digest of its
    // contents when that package's config() ran in this subos
    // ("sha256:<hex>", "absent", or "unreadable"). The configuration carries
    // the fact it was derived from, so a use site can check it without
    // loading the recipe. A top-level sibling of `configured` (`host_facts`),
    // which older clients keep and do not read.
    std::map<std::string, std::map<std::string, std::string>> hostFacts;
    // The alias a package was asked for by in this subos (`node@lts`,
    // design 2026-11-27 §7.3), keyed by its canonical name: `update` moves
    // it along that alias. A top-level sibling of `configured` (`aliases`),
    // which older clients keep and do not read.
    std::map<std::string, std::string> aliases;
};

// How an entry is actually materialized, once defaults are applied.
//
// Three fields decide it, and each has a fallback the entry may rely on:
//
//   kind             VData::kind, else the target-level VInfo::type. Entries
//                    written before 0.4.70 have no per-version kind at all --
//                    on a real installation every one of 372 entries was
//                    missing it -- so the target-level fallback is not a
//                    nicety, it is the only thing that types legacy state.
//   sourceName       what to read out of the payload directory
//   destinationName  what to call it in the sysroot
//
// These live here, next to the types they read, because two subsystems have
// to agree on them exactly: registration writes entries and the switch
// planner materializes them. They used to exist only inside registration's
// detail namespace, so the planner could not see them -- which is part of why
// libraries were registered correctly and then never switched.
std::string effective_kind(const VInfo& info, const VData& data);

std::string effective_source_name(const std::string& target,
                                  const VInfo& info,
                                  const VData& data,
                                  std::string_view kind);

std::string effective_destination_name(const std::string& target,
                                       const VData& data,
                                       std::string_view kind,
                                       std::string_view sourceName);

// effective_kind for a (target, version) resolved out of the database.
//
// Several call sites that decide "does this name own a shim" read
// `VInfo::type` directly. That is the FALLBACK, not the authority: a
// per-version `kind` overrides it, and entries written before 0.4.70 have no
// per-version kind at all -- which is why the fallback exists and why reading
// it where the authority is available gets the answer wrong in exactly the
// cases the two disagree. A `lib` or `files` entry could be handed a shim it
// can never dispatch, and a `program` could be denied one.
std::string effective_kind_of(const VersionDB& db,
                              const std::string& target,
                              const std::string& version);

// Can a member of this kind be "left behind" in a way the user can observe?
//
// Only `group` cannot. It materializes nothing: effective_source_name and
// effective_destination_name above return empty for it, the shim loop skips
// it, and neither a library nor a file placement is emitted. The name exists
// so a release has something to bind to; there is nothing behind it, so
// "still on the old release" cannot describe anything.
//
// Deliberately NOT the same predicate as registration's `namesAnArtifact`
// (`kind != "group" && kind != "files"`). A `files` entry carries no source or
// destination *name*, which is what that one is about -- but it does put a
// file into the subos, so it can be left there, and it counts here.
//
// A blacklist rather than a whitelist: a missing kind (entries written before
// 0.4.70 fall back to VInfo::type, which a damaged home can leave empty) is
// treated as "counts". Missing a real program is the failure this whole report
// exists to end; naming one unknown kind too many is only noise.
bool kind_can_strand(std::string_view kind);

// Whether ANY version of this target materializes as a program.
//
// For the checks that start from a shim FILE and have no version in hand. A
// shim belongs to whichever version is active, and widening to "any version"
// is the conservative direction here: it can only make a check report fewer
// orphans, never fabricate one.
bool has_program_kind(const VersionDB& db, const std::string& target);

} // namespace xlings::xvm

// Out-of-line special members to work around GCC module boundary issues
xlings::xvm::VData::VData() = default;
xlings::xvm::VData::~VData() = default;
xlings::xvm::VData::VData(const VData&) = default;
xlings::xvm::VData& xlings::xvm::VData::operator=(const VData&) = default;
xlings::xvm::VData::VData(VData&&) = default;
xlings::xvm::VData& xlings::xvm::VData::operator=(VData&&) = default;

xlings::xvm::VInfo::VInfo() = default;
xlings::xvm::VInfo::~VInfo() = default;
xlings::xvm::VInfo::VInfo(const VInfo&) = default;
xlings::xvm::VInfo& xlings::xvm::VInfo::operator=(const VInfo&) = default;
xlings::xvm::VInfo::VInfo(VInfo&&) = default;
xlings::xvm::VInfo& xlings::xvm::VInfo::operator=(VInfo&&) = default;
