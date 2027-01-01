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
using Command = luban::subos::session::Command;

std::optional<Info> find(const luban::subos::HomeView& home, std::string_view instance);
std::vector<Info> list(const luban::subos::HomeView& home);
bool stop(const luban::subos::HomeView& home, std::string_view instance);

// The commands that run in an instance's session, whose end would end them. Nothing where it is not known: the
// session was started by an xlings that did not tell.
std::optional<std::vector<Command>> who(const luban::subos::HomeView& home, std::string_view instance);
// A command as a person is told of it: the program and its first words. The words from the first option or
// assignment on are left out, as they may hold a secret.
std::string told(const Command& command);
// What the end of these would end: `3 programs`, `1 program`, `every program running in it` where it is not known.
std::string ended(const std::optional<std::vector<Command>>& commands);

// Started by an xlings before this one's session format: its isolation digest is not `sha256:`.
bool older(const Info& info);

}  // namespace xlings::subos::sessions
