export module xlings.entry.exec;

import std;
import nlohmann.json;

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

// The request path the entry named at the image's start; empty when none was named.
void set_handoff(fs::path file);
fs::path handoff();

// Image side: write `request` to the named path; false when no path was named or it could not be
// written.
bool request_handoff(const Request& request);

// Entry side: read and remove the request, if there is one.
std::optional<Taken> take_handoff(const fs::path& file);

}  // namespace xlings::entry::exec
