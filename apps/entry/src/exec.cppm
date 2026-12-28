export module xlings.entry.exec;

import std;
import nlohmann.json;
import mcpplibs.os;

// The program an image asks the native entry to become (design supplement six N2/N3): an image cannot
// replace its process image. The entry starts the image, reads this request and execs it in its own
// process, which keeps what the caller gave it: the process number, the terminal, and every open
// descriptor. An image hands a program its three streams alone, and what is started by a shim is given
// more: `diff <(a) <(b)` names two pipes, and make's jobserver is a pipe its children inherit.
export namespace xlings::entry::exec {

namespace fs = std::filesystem;

struct Request {
    fs::path cwd;                       // empty: the entry's own
    std::vector<std::string> argv;      // empty: nothing to become, the entry runs the image itself
    std::vector<std::pair<std::string, std::string>> env;
};

// What the entry reads: `env' says what is different from the environment both had at the start, a name
// without a value being gone; with `whole' it is the environment.
struct Taken {
    fs::path cwd;
    std::vector<std::string> argv;
    std::vector<std::pair<std::string, std::optional<std::string>>> env;
    bool whole = false;
};

// openkal hands a program directories it holds open in these variables: their descriptors and names, and what they
// carry, each value for one process number (openkal-linux, fs.cpp). xlings takes them at its first look at a file and
// keeps the descriptors to itself, so a process that replaces itself removes both first: what it becomes keeps the
// number, and would believe a list whose descriptors are gone (#805).
inline constexpr std::array<std::string_view, 2> kGivenDirectories{"KAL_PREOPENS", "KAL_GRANT_RIGHTS"};

// Where an image leaves its request, made by the entry before it starts one: memory with no name (openkal clause
// 7.23), which Linux names by this process and its descriptor. It takes no directory, so a home that is only read has
// no part in it (#817), it is the entry's own user's, and a start that was cut off leaves nothing behind. Elsewhere,
// and where there is no /proc, a file in the home, its name unique among the machines
// and containers that share it.
struct Place {
    mcpplibs::os::file memory;   // held for as long as the request may come
    fs::path name;
};
Place place_of_request(const fs::path& home);

// The name an image is given for `named'.
// COMPAT(2026.12.28.2 -> drop in 2027.6): an image of 2026.12.27.1 to 2026.12.28.1 writes beside its name and renames,
// which memory does not take: it is given a file in the home, and the entry is told to look there.
fs::path name_for(const fs::path& home, const fs::path& named, bool renames);

// The request path the entry named at the image's start; empty when none was named.
void set_handoff(fs::path file);
fs::path handoff();

// Image side: write `request` to the named path; false when no path was named or it could not be
// written.
bool request_handoff(const Request& request);

// Entry side: read and remove the request, if there is one.
std::optional<Taken> take_handoff(const fs::path& file);

}  // namespace xlings::entry::exec
