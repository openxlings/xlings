export module xlings.core.subos.root;

import std;
import nlohmann.json;
import xlings.core.xvm.types;
import luban.subos.rootfs;
import luban.subos.roles;

// The adapter between a SubOS's workspace and its root projection (design
// part 2 §6): xvm's entries and the payloads they live in, turned into
// `rootfs::Inputs`; the generation written; the instance's root tree laid
// out with its machine state. Also what the SubOS is (its declared kind) and
// what it is to the running machine (its role).
//
// Called by `xself::sync_shim_tables` -- the one function every workspace
// change goes through -- so an install, a use or a remove in a rootfs SubOS
// produces a new generation the same way it rebuilds a view's shims.
export namespace xlings::subos_root {

namespace fs = std::filesystem;
namespace rl = luban::subos::roles;

// Declared at `subos new --rootfs`, in config/subos/<n>/instance.json (owner-
// written, read-only inside, like the policy). Absent is a view: every SubOS
// made before part 2 keeps behaving as one.
rl::Kind kind_of(const fs::path& home, std::string_view name);
// Decision paths must refuse invalid present metadata instead of downgrading
// a rootfs to a view. Only missing legacy metadata defaults to a view.
std::expected<rl::Kind, std::string> read_kind(const fs::path& home, std::string_view name);
std::expected<void, std::string> declare_kind(const fs::path& home, std::string_view name,
                                              rl::Kind kind);

// The SubOS that is `/` of the running machine, when this home is that
// machine's system home (deployment R: /etc/xlings/root.json names it and
// /usr is its projection).
std::optional<std::string> running_host(const fs::path& home);
std::expected<std::optional<std::string>, std::string> read_running_host(const fs::path& home);
rl::Role role_of(const fs::path& home, std::string_view name);
std::expected<rl::Role, std::string> read_role(const fs::path& home, std::string_view name);
// Where a SubOS's root tree is: `/` for the running host, else <subos>/rootfs.
fs::path tree_of(const fs::path& home, std::string_view name);

luban::subos::rootfs::Inputs inputs(const fs::path& home, const fs::path& subos_dir,
                             const xvm::Workspace& workspace, const xvm::VersionDB& db);

// What a SubOS has selected, by target, put back; its settings stay.
std::expected<void, std::string> restore_selection(const fs::path& home, const fs::path& dir, const nlohmann::json& workspace,
                                                   const nlohmann::json* facts = nullptr);

// Brings what lies beside a system's generation in effect to it: its /etc and its own directories, and the SubOS's
// selection, with the form earlier clients read. For a generation that has its facts (design 2026-12-31 D327).
std::expected<void, std::string> follow_generation(const fs::path& home, const fs::path& dir);

// What a generation holds besides its packages: the edition it is of (the owner file's `edition`) and what its template
// declares (the SubOS's manifest without the scope's own keys). They go back with it.
nlohmann::json edition_of(const fs::path& home, const fs::path& dir);

// The packages a generation was built from (its `workspace`), recorded beside
// it (generations/<N>.workspace.json) so that going back to it stays: the
// next entry rebuilds the root from them. Restores that record into the
// SubOS; false when the generation predates the record.
std::expected<bool, std::string> restore_packages(const fs::path& home, std::string_view name, int generation);

}  // namespace xlings::subos_root
