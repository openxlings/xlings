// The running sessions of a home as xlings sees them (design 2026-12-17 D148): the subsystem's sessions
// (luban.subos.session), and a session an older xlings started that an image client meets after an
// update. A session started by an older xlings is seen and stopped, never joined: its isolation cannot
// be compared with what this call asks for.
export module xlings.core.subos.sessions;

import std;
import luban.subos.home_view;
import luban.subos.session;

export namespace xlings::subos::sessions {

using Info = luban::subos::session::Info;

std::optional<Info> find(const luban::subos::HomeView& home, std::string_view instance);
std::vector<Info> list(const luban::subos::HomeView& home);
bool stop(const luban::subos::HomeView& home, std::string_view instance);

// Started by an xlings before this one's session format: its isolation digest is not `sha256:`.
bool older(const Info& info);

}  // namespace xlings::subos::sessions
