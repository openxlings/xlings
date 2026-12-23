// What a file in a subos bin directory IS -- the one answer.
//
// A shim used to be "ours" when it was the same file object as the entry
// binary, and "current" for the same reason. POSIX shims are symlinks to the
// entry's PATH, so both answers were right there by accident. Windows shims
// are hard links to the entry's FILE OBJECT, and every upgrade replaces that
// object on purpose (a running image cannot be overwritten in place) -- so
// after `self update` every shim in the home was, at once, "not ours" and left
// running the previous client forever (#615).
//
// The two questions are answered from two different facts here:
//
//   is it ours     the file IS an entry of xlings, and says so: it carries
//                  one of the statements below, or (builds before them) the
//                  legacy fingerprint. What it links to is irrelevant.
//   is it current  it is the entry's file object, or byte-identical to it
//                  (the copy fallback, on a filesystem without hard links).
//
// A file that cannot be read is Unknown, never Stale: "could not read" is not
// evidence of anything, and a Stale file is one xlings will replace.
//
// Pure of Config on purpose, like shim_table: the whole decision is reachable
// from a unit test with a temp directory.
//
// See .agents/docs/2026-09-26-issue615-shim-identity-design.md.
export module xlings.core.xvm.shim_identity;

import std;

import luban.platform;

export namespace xlings::xvm {

namespace fs = std::filesystem;

// WHAT AN ENTRY STATES ABOUT ITSELF, by the exact bytes in its file. Two kinds
// of file have been a home's entry, and the shims are links to it:
//
//   the xlings program   (`src/main.cpp`) starts by handing off to the home's
//                        entry, so a stale copy of it runs the entry's code;
//   the door             (`apps/door`, the entry of every release since
//                        2026.12.17.1) starts what the home selects by the
//                        loader it carries: a stale copy keeps that loader.
//
// Both carry `xlings.entry.resolve`'s kMulticallMarker, the door since
// 2026.12.23.1; an earlier door is known by its loader protocol. Until this was
// looked for, a door read as somebody else's file, and on Windows no shim
// followed an upgrade (#800).
//
// ONLY AN ENTRY CARRIES A STATEMENT. This library is linked into programs that
// are none (mcpp), so it puts the text together when it looks for it: a
// person's build of such a program in a bin directory is that person's.
std::string multicall_statement();
std::string door_statement();

enum class ShimState {
    Current,   // the entry binary's file object, or byte-identical to it
    Stale,     // an xlings build, but not the entry's -- runs older code
    Foreign,   // not an xlings build: somebody's real program; never touched
    Unknown,   // could not be read; never touched, reported
};

// Which entry a file is, for one that is xlings' and not the home's now.
enum class EntryKind {
    None,
    Legacy,    // a build before the statements: runs its own (old) code
    Door,      // starts what its home selects, by the loader it carries
    Program,   // hands off to the home's entry
};

struct ShimIdentity {
    ShimState state { ShimState::Foreign };
    EntryKind kind { EntryKind::None };   // Stale only

    // Running it runs the entry's code anyway. False for a door and for a legacy
    // build, which run their own -- the state #615 and #800 reported.
    [[nodiscard]] bool hands_off() const { return kind == EntryKind::Program; }
    // It says what it is and starts xlings for the home it is in: what a domain takes as its dispatcher.
    [[nodiscard]] bool dispatches() const { return kind == EntryKind::Program || kind == EntryKind::Door; }
};

// One classification pass. Holds a cache keyed by FILE OBJECT, not by path:
// a home's stale shims are typically forty hard links to one old file, and
// reading that file forty times is the cost this avoids.
class ShimClassifier {
public:
    // `formerEntries`: the programs a home's names were links to (or copies of, where the system
    // makes no link) before the entry they have now: its xlings program before the entry became a
    // runner (design 2026-12-18 X7), and the runner's other versions the home holds (a home that
    // takes a newer runner; mcpp-community/mcpp design 2026-12-21 D17). A link to one, or a copy of
    // one, is one this home wrote, and stale: the names follow the entry the home has now.
    explicit ShimClassifier(fs::path entryBinary, std::vector<fs::path> formerEntries = {});

    ShimIdentity classify(const fs::path& path);

    [[nodiscard]] const fs::path& entry() const { return entry_; }

private:
    // What the file says it is; none where it cannot be read.
    std::optional<EntryKind> kind_of_(const fs::path& path, const luban::platform::FileIdentity& id);
    bool same_bytes_as_entry_(const fs::path& path,
                              const luban::platform::FileIdentity& id);

    fs::path entry_;
    std::vector<fs::path> formers_;
    std::optional<luban::platform::FileIdentity> entryId_;
    std::uintmax_t entrySize_ { 0 };
    std::map<luban::platform::FileIdentity, std::optional<EntryKind>> kind_;
    std::map<luban::platform::FileIdentity, bool> sameAsEntry_;
};

// Byte-for-byte equality of two regular files. False when either cannot be
// read -- a caller deciding whether to skip a write must not skip it on a
// read error.
bool same_bytes(const fs::path& a, const fs::path& b);

} // namespace xlings::xvm
