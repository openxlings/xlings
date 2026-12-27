export module xlings.core.xvm.registration;

import std;

import xlings.core.xvm.types;
import xlings.core.xvm.bindings;

export namespace xlings::xvm {

struct RegistrationBinding {
    std::string rootTarget;
    std::string rootVersion;
    std::string group;
};

struct RegistrationNode {
    std::string target;
    std::string version;
    std::string path;
    std::string kind;
    std::string sourceName;
    std::string destinationName;
    // kind = "files" only; see VData for why both ends are relative.
    std::string fileSrc;
    std::string fileDst;
    std::vector<std::string> alias;
    std::map<std::string, std::string> envs;
    // How the program starts and what it runs (VData).
    std::string file;
    std::string format;
    std::string runner;
    std::map<std::string, RunsCommand> runs;
    // The flavor the version is registered under (VData).
    std::string flavor;
    std::optional<RegistrationBinding> binding;
    // Is there actually a command behind this name?
    //
    // A virtual root -- registered only so a release has something to bind to
    // -- is indistinguishable from a real program in this struct and in the
    // database: `path` is filled in from the package's install dir either way,
    // `kind` defaults to "program", and `sourceName`/`destinationName` are
    // auto-derived from the target. The measured #452 anchor
    // (`xim-anchor-root`, registered with no bindir at all) carries exactly
    // the same fields as `node`. Only the payload can tell them apart, and
    // this module does not touch the filesystem by design -- so the caller
    // that materialised the payload answers the question and passes it here.
    //
    // Defaults to true, which is what every existing caller and test means:
    // "assume there is a command". It is read on ONE path, where being wrong
    // in the optimistic direction would resurrect #452.
    bool runnable { true };
};

struct RegistrationHeader {
    std::string sourceDir;
    std::string destinationPrefix;
    std::string group;
};

struct RegistrationBatch {
    std::string provider;
    std::string providerVersion;
    // The package's own target name. Used only to decide which group owns a
    // header that does not name one: headers shipped by package `p` belong
    // with `p`. Empty means "no hint", which is not an error -- it just
    // leaves an ungrouped header ambiguous when there is more than one
    // candidate group.
    std::string primaryTarget;
    std::vector<RegistrationNode> nodes;
    std::vector<RegistrationHeader> headers;
    bool useAfterInstall { false };
    // The commands something served before the running install. One that another index's package took since, in the
    // same install, goes to the default index's package that provides it too (design 2026-12-27 §9.3, D248): which of
    // the two registers first is the order of a plan, not a choice. Not stated: a command stays with who holds it.
    std::optional<std::set<std::string>> servedBefore;
};

struct RegisteredMember {
    std::string target;
    std::string version;
    std::string kind;
    // Set when this member took over an OWNER-LESS entry whose contents
    // differed -- a registration written by a client that predates ownership.
    // Reported rather than applied silently: the payload behind a name just
    // changed, and the user is entitled to know which field moved.
    bool        adoptedLegacy { false };
    std::string adoptedLegacyField;
};

enum class RegistrationErrorKind {
    InvalidBatchIdentity,
    InvalidNodeIdentity,
    InvalidNodePayload,
    InvalidBindingIdentity,
    DuplicateNode,
    RootNotInBatch,
    SelfBinding,
    GroupConflict,
    // Same target, same bare version, different spelling of the version key
    // (bare vs. namespaced). One release registered twice, not two roots.
    VersionKeySpellingConflict,
    TargetVersionConflict,
    OwnershipConflict,
    // Unreachable since the owner-less adoption change: an entry nobody owns
    // is now taken over in place rather than refused (#422). Kept so the code
    // and its message stay decodable in older logs -- do not reintroduce it as
    // a refusal without an exit the user can actually take.
    LegacyPayloadMismatch,
    IncompleteLegacyComponent,
    IncompleteOwnedGroup,
    InvalidHeader,
    HeaderGroupNotFound,
    HeaderAmbiguous,
    BindingValidationFailed,
};

struct RegistrationError {
    RegistrationErrorKind kind {
        RegistrationErrorKind::InvalidBatchIdentity
    };
    std::string path;
    std::string target;
    std::string version;
    std::string message;
};

// A legacy component member this batch left behind rather than refused over.
// See the IncompleteLegacyComponent comment in the implementation.
struct DetachedLegacyMember {
    std::string target;
    std::string version;
};

std::expected<std::vector<RegisteredMember>, RegistrationError>
apply_registration_batch(
    VersionDB& db,
    Workspace& workspace,
    WorkspaceInstalled& installed,
    const RegistrationBatch& batch,
    std::vector<DetachedLegacyMember>* detached = nullptr);

// The members of a release's registration that a batch of the SAME release
// leaves out: for each node the batch names that this release already owns,
// the other members of that node's group (#754). A reinstall registers what
// its config() registers now, so these are withdrawn before the batch is
// applied (xim's apply_xpkg_xvm_metadata_batch); apply_registration_batch
// still refuses them as IncompleteOwnedGroup for any batch that has not.
std::vector<std::pair<std::string, std::string>>
members_left_out(const VersionDB& db, const RegistrationBatch& batch);

}  // namespace xlings::xvm

namespace xlings::xvm::detail_ {

using RegistrationExactKey = std::pair<std::string, std::string>;
using RegistrationGroupIdentity = std::tuple<
    std::string,
    std::string,
    std::string,
    std::string,
    std::string>;

struct RegistrationGroup {
    std::string label;
    RegistrationExactKey root;
    RegistrationExactKey identityNode;
    std::string identityPath;
    std::map<std::string, std::string> members;
    std::vector<HeaderAsset> headers;
};

}  // namespace xlings::xvm::detail_

namespace xlings::xvm {

std::expected<std::vector<RegisteredMember>, RegistrationError>
apply_registration_batch(
    VersionDB& db,
    Workspace& workspace,
    WorkspaceInstalled& installed,
    const RegistrationBatch& batch,
    std::vector<DetachedLegacyMember>* detached);

}  // namespace xlings::xvm
