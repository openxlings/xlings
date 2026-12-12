// No host system (an image): this kit answers nothing of its own. An image reaches a host's
// provider over a channel (hostdoor::start).
module luban.hostdoor.host;

import std;

namespace luban::hostdoor::host::system {

namespace {
constexpr std::string_view kWhy = "no host system here: an image asks a host's door over a channel";
}

Who who() { return {}; }
std::filesystem::path home_of(std::string_view) { return {}; }
std::optional<std::uint32_t> owner(const std::filesystem::path&) { return std::nullopt; }
std::optional<std::string> own(const std::filesystem::path&, std::uint32_t, std::uint32_t, bool) { return std::string(kWhy); }
bool writable(const std::filesystem::path&) { return false; }
bool rights_without_question() { return false; }
int run_with_rights(const std::vector<std::string>&) { return 126; }
bool end_program(std::uint64_t, std::chrono::milliseconds) { return false; }
std::optional<std::string> restart_user_space() { return std::string(kWhy); }
std::optional<std::string> unanswered(std::string_view verb) {
    if (verb == "writable" || verb == "can_ask") return std::nullopt;
    return std::string(kWhy);
}

}  // namespace luban::hostdoor::host::system
