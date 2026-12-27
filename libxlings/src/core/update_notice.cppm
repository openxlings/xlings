export module xlings.core.update_notice;

import std;

// A newer xlings than this one (#425, design 2026-11-27 §9.2), and what the index says of this one
// (design 2026-12-17 D151, D152): the pointer names the newest client and the advisories of the
// clients a known defect concerns; the sync that read it offers them here. `update` says the newer
// version every time it is run; another command whose sync read it says it at its end, in a
// terminal, at most once in seven days, unless the home turned it off; an advisory is said once a
// day until this client is past it, whatever the setting.
export namespace xlings::update_notice {

// The sync found `version`, newer than this client. The last offer wins.
void offer(std::string version);

// What was offered and advised is not said: the command that read it updates xlings itself.
void withdraw();

// What was offered in this process, if anything.
std::optional<std::string> pending();

// A defect the index publisher names for a range of clients (`client_advisories` of the pointer).
struct Advisory {
    std::string id;
    std::string level;      // "warn" | "critical"
    std::string summary;
    std::string fixed_in;   // the first version without it
};

// The advisories that concern this client, from the pointer this process read.
void advise(std::vector<Advisory> advisories);
std::vector<Advisory> advisories();

// Whether `version` meets every constraint of `range`: words separated by spaces or commas, each a
// version with an optional operator (`>=`, `<=`, `>`, `<`, `=`); versions compare part by part.
bool in_range(std::string_view version, std::string_view range);

// Whether the newer-xlings line is said now: always when `update` asked; otherwise when it was last
// said (`said`: `<YYYY-MM-DD>`, or an older client's `<version>@<YYYY-MM-DD>`) seven days or more
// before `today`, or never, or on a day that cannot be read.
bool notice_due(std::string_view said, std::chrono::sys_days today, bool asked);

}  // namespace xlings::update_notice
