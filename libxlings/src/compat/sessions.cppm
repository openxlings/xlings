// A session an xlings before 2026.12 started, met by an image client after `self update` (design
// 2026-12-17 D148, C2): its supervisor does not listen at the current name, and the image, which has
// no local sockets, asks the native door (`__session-compat`). Dropped with base's session compat.
export module xlings.compat.sessions;

import std;
import luban.subos.home_view;
import luban.subos.session;

export namespace xlings::compat::sessions::v2026_12 {

// COMPAT(2026.12.5 -> drop in 2027.4)
// The older session of `instance`, when its supervisor is alive and answers the older protocol.
std::optional<luban::subos::session::Info> find(const luban::subos::HomeView& home, std::string_view instance);

// COMPAT(2026.12.5 -> drop in 2027.4)
// Asks it to stop through the door and waits for it; its sandbox is ended through the host door when
// the supervisor does not end it. True when it is gone.
bool stop(const luban::subos::HomeView& home, std::string_view instance, const luban::subos::session::Info& info);

}  // namespace xlings::compat::sessions::v2026_12
