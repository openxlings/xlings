// The first command of a new client on a home: the upgrade, done once.
//
// What other package managers and long-lived tools converge on (Debian's
// maintainer scripts, Android's onUpgrade, database migrations): the new
// version brings its own ordered, idempotent steps; they run by themselves
// the first time it meets old state; they are recorded; and what cannot be
// done by itself is said once, with the exact command, never as "something
// is wrong, run the doctor". Each step is its own failure domain: one that
// fails becomes a pending item and stops nothing else -- neither the other
// steps nor the command the user asked for.
//
// Design and spec: .agents/docs/2026-10-12-seamless-upgrade-design.md,
// docs/specs/upgrade-and-compatibility.md.
export module xlings.core.xself.upgrade;

import std;
import xlings.home.format;

export namespace xlings::xself::upgrade {

struct Pending {
    std::string what;
    std::string command;
    std::string group;      // one root cause; several items can share it
};

struct Outcome {
    std::string from;
    std::string to;
    // This client is OLDER than the one that last upgraded the home: nothing
    // is changed, and the way back to the newer one is said.
    bool downgrade { false };
    std::vector<Pending> pending;
    // The version it came from is still installed, so `xlings use xlings
    // <from>` goes back to it.
    bool canGoBack { false };
    // The home carried no upgrade record: `from` is the oldest version it
    // names, and what is pending was already there -- not something this
    // upgrade did or could not do.
    bool firstRecord { false };
    // Where the files the steps rewrote were kept, if any were.
    std::filesystem::path backup;
    // Distinct root causes among `pending`.
    std::size_t problems() const {
        std::set<std::string> groups;
        for (const auto& p : pending) groups.insert(p.group.empty() ? p.what : p.group);
        return groups.size();
    }
};

// nullopt when there is nothing to do or say: the home was already upgraded
// to this version, it is a fresh home, or this runs inside a SubOS session
// (the owner's home is the owner's to upgrade). Never throws.
std::optional<Outcome> on_first_command();

// `self update`'s last step, in the version it switched to (`xlings __upgrade-finish`): runs the
// upgrade and says it in one line, then each pending item with its command. 0 unless the upgrade
// could not run at all.
int finish();

// The steps that bring an older home to this client's format (xlings.home.
// format runs them): the upgrade's second step, and `self doctor --fix`.
std::span<const home::format::Step> format_steps();

}  // namespace xlings::xself::upgrade
