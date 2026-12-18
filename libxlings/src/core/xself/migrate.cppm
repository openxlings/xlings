export module xlings.core.xself.migrate;

import std;

namespace xlings::xself {

// `xlings self migrate`: brings this home to this client's format now -- the steps an upgrade runs on
// its first command (each kept and put back on failure), then every instance's command routes
// (design 2026-12-17 D155). `dry_run` names the steps due and the files they would rewrite.
export int cmd_migrate(bool dry_run);

} // namespace xlings::xself
