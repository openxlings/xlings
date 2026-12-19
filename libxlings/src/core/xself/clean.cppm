export module xlings.core.xself.clean;

import std;
import xlings.core.profile;


namespace xlings::xself {

// `xlings self clean [--dry-run]` — remove the cache directory and run
// the profile-level GC of orphaned packages.
// `collected`, when given, receives each payload the collection removed (or would, in a dry run).
export int cmd_clean(bool dryRun, std::vector<profile::Collected>* collected = nullptr);

} // namespace xlings::xself
