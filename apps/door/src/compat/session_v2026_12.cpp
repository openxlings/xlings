// COMPAT(2026.12.5 -> drop in 2027.4): see session_v2026_12.cppm.
module xlings.door.compat.v2026_12;

import std;
import luban.platform;
import luban.subos.home_view;
import luban.subos.session.wire;

namespace xlings::door::compat::v2026_12 {

int session_compat(std::string_view op, const std::filesystem::path& home, std::string_view instance) {
    if (op != "answers" && op != "stop") return 2;
    const int fd = luban::platform::unix_connect(
        luban::subos::session::wire::compat_socket(luban::subos::HomeView{home}, instance));
    if (fd < 0) return 1;
    if (op == "stop") {
        (void)luban::platform::send_message(fd, R"({"op":"stop"})", {});
        luban::platform::PollFd p{fd};
        (void)luban::platform::poll_fds(std::span(&p, 1), 5000);
    }
    luban::platform::close_fd(fd);
    return 0;
}

}  // namespace xlings::door::compat::v2026_12
