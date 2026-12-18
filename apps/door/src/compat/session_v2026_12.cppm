// COMPAT(2026.12.5 -> drop in 2027.4): a session an xlings before 2026.12 started outlives the update
// of its client (design 2026-12-17 D148, C2). Its supervisor listens at the instance's exec.sock and
// takes one JSON object a datagram; an image client has no local sockets, so it asks this native
// door: `__session-compat answers|stop <home> <instance>`. Dropped with base's session compat.
export module xlings.door.compat.v2026_12;

import std;

export namespace xlings::door::compat::v2026_12 {

// 0: the older supervisor answers (answers), or was asked to stop and was heard (stop); 1: nobody
// listens; 2: a usage error.
int session_compat(std::string_view op, const std::filesystem::path& home, std::string_view instance);

}  // namespace xlings::door::compat::v2026_12
