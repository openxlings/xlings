export module xlings.entry.exec;

import std;
import nlohmann.json;

// The interactive program an image asks the native entry to become (design supplement six N2/N3):
// an image cannot replace its process image. A native supervisor starts the image, reads this
// request and execs it in the supervisor's own process, keeping the caller's PID and terminal.
export namespace xlings::entry::exec {

namespace fs = std::filesystem;

struct Request {
    fs::path cwd;
    std::vector<std::string> argv;
    std::vector<std::pair<std::string, std::string>> env;
};

// The request path the entry named at the image's start; empty when none was named.
void set_handoff(fs::path file);
fs::path handoff();

// Image side: write `request` to the named path; false when no path was named or it could not be
// written.
bool request_handoff(const Request& request);

// Entry side: read and remove the request, if there is one.
std::optional<Request> take_handoff(const fs::path& file);

}  // namespace xlings::entry::exec
