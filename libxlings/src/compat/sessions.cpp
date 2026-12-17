// COMPAT(2026.12.5 -> drop in 2027.4): see sessions.cppm.
module xlings.compat.sessions;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.door;
import luban.subos.session.wire;

namespace xlings::compat::sessions::v2026_12 {

namespace {

int ask_door_(std::string_view op, const luban::subos::HomeView& home, std::string_view instance) {
    const auto door = luban::subos::door::program();
    if (door.empty()) return 1;
    return luban::platform::run_argv({door.string(), "__session-compat", std::string(op), home.home.string(),
                                      std::string(instance)});
}

}  // namespace

std::optional<luban::subos::session::Info> find(const luban::subos::HomeView& home, std::string_view instance) {
    namespace fs = std::filesystem;
    const auto path = luban::subos::session::wire::info_path(home, instance);
    std::error_code ec;
    if (!fs::exists(path, ec)) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    const auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    auto info = luban::subos::session::info_from_json(j);
    // Alive, and answering the older protocol: the answer is the proof the pid is still its.
    if (!luban::platform::is_process_alive(info.supervisor_pid)) return std::nullopt;
    if (ask_door_("answers", home, instance) != 0) return std::nullopt;
    if (info.instance.empty()) info.instance = std::string(instance);
    return info;
}

bool stop(const luban::subos::HomeView& home, std::string_view instance, const luban::subos::session::Info& info) {
    using namespace std::chrono_literals;
    // Running while its supervisor lives and its session file is there (it removes the file as it ends).
    const auto running = [&] {
        std::error_code ec;
        return luban::platform::is_process_alive(info.supervisor_pid)
            && std::filesystem::exists(luban::subos::session::wire::info_path(home, instance), ec);
    };
    (void)ask_door_("stop", home, instance);
    for (int i = 0; i < 100 && running(); ++i) std::this_thread::sleep_for(50ms);
    if (running() && info.sandbox_pid > 0) {
        (void)luban::subos::door::end_program(static_cast<std::uint64_t>(info.sandbox_pid), 0ms);
        for (int i = 0; i < 40 && running(); ++i) std::this_thread::sleep_for(50ms);
    }
    return !running();
}

}  // namespace xlings::compat::sessions::v2026_12
