export module xlings.subos.door;

import std;
export import luban.hostdoor;
import mcpplibs.os;
import luban.subos.home_view;
import luban.subos.ports;
import xlings.subos.tools;
import luban.platform;

// xlings' use of the host door (design 2026-12-12-host-door-design.md, HD7): the client this
// program asks -- the host's provider in this process on a native build (luban.hostdoor.host),
// the native program XLINGS_DOOR names over a channel in an image -- with the verbs the SubOS
// environment adds to it (the external programs' table), and xlings' policy on whether a person
// may be asked (never in agent mode). Callers use the typed calls; "unavailable" is answered as
// the portable result.
export namespace xlings::subos::door {

namespace fs = std::filesystem;

// The environment's verbs (`tool`, `tool_hint`) added to `provider'.
void add_environment_verbs(luban::hostdoor::Provider& provider, const luban::subos::Ports& ports);

// The door this process asks: the host's provider (and, for the door program, the environment's
// verbs) in a native build, XLINGS_DOOR over a channel in an image.
luban::hostdoor::Client& client();

struct Identity {
    std::string user;
    std::optional<std::uint32_t> uid, gid;
    bool admin = false;
    fs::path home;
    // Who asked, where this program runs as the administrator through sudo.
    struct Invoker {
        std::string user;
        std::uint32_t uid = 0, gid = 0;
        fs::path home;
    };
    std::optional<Invoker> invoker;
};
std::optional<Identity> identity();
bool is_admin();
// The ids a sandbox maps its processes to: this program's, from the identity (euid 0 for the
// administrator); zeros where the door has none.
luban::platform::UserIds user_ids();
std::optional<std::uint32_t> owner(const fs::path& p);
bool own(const fs::path& p, std::uint32_t uid, std::uint32_t gid, bool tree);
bool writable(const fs::path& p);
std::optional<fs::path> home_of(std::string_view user);

// The home a user's files belong in (shell profiles, ~/.xlings): the invoker's under sudo, this
// program's own otherwise; empty when the door cannot say.
fs::path target_home();
// What a run under sudo made, given back to the user who asked (and everything under it with
// `tree'), so their later runs are not locked out; nothing elsewhere.
void give_to_invoker(const fs::path& p, bool tree = true);

// Whether a question of administrator rights reaches a person: xlings' policy (not in agent
// mode) and the terminal's facts (the door's `can_ask').
bool can_ask();
// Administrator rights held, or granted by the system without a question (sudo -n).
bool rights_without_question();
// `argv' with administrator rights, recorded in <home>/logs/elevation.ndjson; 77 when nobody
// can be asked and no right is held without a question, or when the door cannot answer.
inline constexpr int kNobodyToAsk = 77;
int elevate(const luban::subos::HomeView& home, const std::vector<std::string>& argv, std::string_view purpose);

// Every candidate for an external program, in the table's order (the environment's `tool'). The
// caller's `ports' answer whether a found program is another home's shim; in an image the door
// program answers with its own.
std::vector<tools::Found> tool(std::string_view name, const luban::subos::HomeView& home, const luban::subos::Ports& ports);
std::optional<tools::Found> first_tool(std::string_view name, const luban::subos::HomeView& home, const luban::subos::Ports& ports);

// One line for a caller to print when `elevate' returned kNobodyToAsk: what needed the rights,
// and that it has to be run where it can ask.
std::string nobody_to_ask(std::string_view purpose, std::string_view command);

// A program this one did not start, by its identifier (a keeper an older xlings left): asked to
// end, ended when it has not within `grace'. Whether it is gone.
bool end_program(std::uint64_t id, std::chrono::milliseconds grace = std::chrono::seconds(2));
// The machine's init asked to hand user space over to its next entry; the reason when it could
// not be asked.
std::optional<std::string> restart_user_space();

// The host's devices of a kind an environment is given (`devices`, H2): their nodes and the
// views beside them, bound as they are; empty lists where this machine has none. The reason
// where devices are not given here (a system whose sandboxes bind no node).
struct Devices {
    std::vector<std::string> nodes;
    std::vector<std::string> views;
};
std::expected<Devices, std::string> devices(std::string_view kind);

// A hook worker the host door's program starts confined for this program (an image's; session
// family design S2c): the door holds its unit, its proxy relay and its audits, and hands back the
// exchange's two pipes (requests written, answers read).
struct ConfineStart {
    std::vector<std::string> argv;
    std::map<std::string, std::string> env;
    std::vector<std::string> pasta;   // net=nat: pasta's command without its target
    std::string proxy_url;            // net=proxy
    bool trace = false;               // the exec and network trace
    fs::path audit_log;               // where the audits are recorded
    bool audit_required = false;      // a record that cannot be written ends the worker
};
std::expected<std::pair<mcpplibs::os::channel::stream, mcpplibs::os::channel::stream>, std::string>
confine_start(const ConfineStart& request);

}  // namespace xlings::subos::door
