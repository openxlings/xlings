export module xlings.subos.door;

import std;
export import luban.hostdoor;
import xlings.subos.home_view;
import xlings.subos.ports;
import xlings.subos.tools;

// xlings' use of the host door (design 2026-12-12-host-door-design.md, HD7): the client this
// program asks -- the host's provider in this process on a native build (luban.hostdoor.host),
// the native program XLINGS_DOOR names over a channel in an image -- with the verbs the SubOS
// environment adds to it (the external programs' table), and xlings' policy on whether a person
// may be asked (never in agent mode). Callers use the typed calls; "unavailable" is answered as
// the portable result.
export namespace xlings::subos::door {

namespace fs = std::filesystem;

// The environment's verbs (`tool`, `tool_hint`) added to `provider'.
void add_environment_verbs(luban::hostdoor::Provider& provider, const Ports& ports);

// The door this process asks. `ports' serve the environment's verbs; the first call fixes them.
luban::hostdoor::Client& client(const Ports& ports = {});

struct Identity {
    std::string user;
    std::optional<std::uint32_t> uid, gid;
    bool admin = false;
    fs::path home;
};
std::optional<Identity> identity();
bool is_admin();
std::optional<std::uint32_t> owner(const fs::path& p);
bool own(const fs::path& p, std::uint32_t uid, std::uint32_t gid, bool tree);
bool writable(const fs::path& p);
std::optional<fs::path> home_of(std::string_view user);

// Whether a question of administrator rights reaches a person: xlings' policy (not in agent
// mode) and the terminal's facts (the door's `can_ask').
bool can_ask();
// `argv' with administrator rights, recorded in <home>/logs/elevation.ndjson; 77 when nobody
// can be asked and no right is held without a question, or when the door cannot answer.
inline constexpr int kNobodyToAsk = 77;
int elevate(const HomeView& home, const std::vector<std::string>& argv, std::string_view purpose);

// Every candidate for an external program, in the table's order (the environment's `tool').
std::vector<tools::Found> tool(std::string_view name, const HomeView& home);
std::optional<tools::Found> first_tool(std::string_view name, const HomeView& home);

}  // namespace xlings::subos::door
