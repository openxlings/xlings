// The host door's provider on a host system (design 2026-12-12-host-door-design.md §3, HD7).
// The verbs are the protocol's; what a system answers each with is one unit per system
// (posix.cpp, windows.cpp; none.cpp where there is no host), chosen by the manifest.
export module luban.hostdoor.host;

import std;
export import luban.hostdoor;

export namespace luban::hostdoor::host {

// identity, home_of, owner, own, writable, can_ask, elevate, devices: each offered where this system
// answers it, and declined with the reason where it does not. An environment adds its own
// verbs to the provider it is given (the external programs' table is SubOS's).
hostdoor::Provider provider();

// The user behind a program started through the system's way of asking (sudo): the account
// files a user owns (shell profiles, a home's tree) are given back to, and whose home they
// are in. Read from SUDO_UID, SUDO_GID and SUDO_USER; both numbers are needed, the name is not.
struct Invoker {
    std::uint32_t uid = 0;
    std::uint32_t gid = 0;
    std::string user;
};
std::optional<Invoker> parse_sudo(std::string_view uid, std::string_view gid, std::string_view user);

// THE HOST'S DEVICES GIVEN TO AN ENVIRONMENT (`devices', H2 of the openkal layered design):
// where a sandbox or a root is given a device by binding its node (Linux), the nodes of a kind
// this machine has -- for `gpu': NVIDIA's control, UVM and modeset nodes and one per GPU, the DRM
// directory (every vendor's render and card nodes), WSL's /dev/dxg -- and the views the driver
// reads beside them (/sys, read-only). Nothing of the kind here is an answer: an empty list.
// `exists' is the filesystem's question, a seam for the tests.
struct DeviceNodes {
    std::vector<std::string> nodes;
    std::vector<std::string> views;
};
std::optional<DeviceNodes> device_nodes(std::string_view kind, const std::function<bool(const std::string&)>& exists);

// What `elevate' answers when nobody can be asked and no right is held without a question
// (sysexits' EX_NOPERM): the command was not run.
inline constexpr int kNobodyToAsk = 77;

}  // namespace luban::hostdoor::host

// What each system answers (module linkage: defined by the system's unit).
namespace luban::hostdoor::host::system {

struct Who {
    std::string user;
    std::optional<std::uint32_t> uid, gid;
    bool admin = false;
    std::filesystem::path home;
    // Where this program runs with administrator rights it was given through sudo: who asked.
    std::optional<Invoker> invoker;
    std::filesystem::path invoker_home;
};
Who who();
// Empty where the user database has no such user.
std::filesystem::path home_of(std::string_view user);
// Nothing where owners are not numbers (Windows) or the file cannot be read.
std::optional<std::uint32_t> owner(const std::filesystem::path& p);
// `p' (and, with `tree', everything under it, links not followed) owned by uid:gid; the first
// path that could not be, with its reason.
std::optional<std::string> own(const std::filesystem::path& p, std::uint32_t uid, std::uint32_t gid, bool tree);
bool writable(const std::filesystem::path& p);
// Administrator rights this process holds, or that the system grants without a question.
bool rights_without_question();
// `argv' with administrator rights: as it is when held, else through the system's way of
// asking (sudo, UAC). Its exit status; 127 when it cannot be found, 126 when refused.
int run_with_rights(const std::vector<std::string>& argv);
// A program this one did not start, named by its identifier: asked to end, ended by force when it
// has not within `grace'. Whether it is gone.
bool end_program(std::uint64_t id, std::chrono::milliseconds grace);
// The machine's init asked to hand user space over to its next entry (busybox init re-runs its
// restart action); the reason when it could not be asked.
std::optional<std::string> restart_user_space();
// Why a verb is not answered here, or nothing.
std::optional<std::string> unanswered(std::string_view verb);

}  // namespace luban::hostdoor::host::system
