// The releases a home or a project has registered, one file each, and the map of version records earlier clients read
// (design 2026-12-29 §3, §5, §10).
//
//   <data>/releases/<store name>@<version>.json   the record of a release (xlings.core.state.release)
//   <data>/releases.index                         every record in one file, so that reading them opens one; a cache
//   <exported>                                    what the configuration's `versions` said when this client last wrote
//                                                 it: the file's stat, and a digest of each release
//
// A record is the authority, the index a copy that may go at any time. The `versions` of the configuration are written
// from the records once per command for the clients that read nothing else (drop in 2027.7), and read back when the
// file is not the one that was written: a release that differs there from what was written is an earlier client's
// change, one that is missing there is its removal, and one it never saw is kept.
export module xlings.core.state.store;

import std;
import nlohmann.json;
import xlings.core.state.release;

export namespace xlings::state {

namespace fs = std::filesystem;

// Where one set of releases is kept.
struct Place {
    fs::path records;       // the directory of the records
    fs::path index;
    fs::path configuration; // the file whose `versions` earlier clients read and write
    fs::path exported;
    std::string home;       // the home whose store the payloads lie in
};
Place place_of_home(const fs::path& home);
// A project's own, beside its state file; its payloads are the home's.
Place place_of_project(const fs::path& stateFile, const fs::path& home);

struct Records {
    std::map<std::string, nlohmann::json> files;          // by file name
    std::map<std::string, std::string> unreadable;        // file name: why
    // An earlier client changed the configuration since: its changes are in `files` and not yet in the directory.
    std::set<std::string> adopted;                        // file names written or removed by it
    bool restated { false };                              // the configuration is not the file this client wrote
};

// Nothing where no records are kept yet: the configuration's `versions` are what there is.
// `configured` reads those (nothing: they cannot be read); it is asked only when the file is not the one exported.
using Configured = std::function<std::optional<nlohmann::json>()>;
std::optional<Records> read(const Place& place, const Configured& configured);

// The records of a map of version records, and that map.
std::map<std::string, nlohmann::json> records_of(const nlohmann::json& versions, std::string_view home);
nlohmann::json versions_of(const Records& records, std::string_view home);

// One record written, or removed where it says nothing. The index goes first: what is there when the directory changes
// must not be taken for a copy of it.
void put(const Place& place, const std::string& file, const nlohmann::json& record);
void drop(const Place& place, const std::string& file);
// One record of the directory, and every one of them; nothing where there is none or it cannot be read.
std::optional<nlohmann::json> record(const Place& place, const std::string& file);
std::map<std::string, nlohmann::json> records(const Place& place);
// The records that are not what the index says while it is taken for current: one was edited in its place.
std::set<std::string> edited(const Place& place);
// The index of what the directory holds now.
void index(const Place& place, const Records& records);

// What the configuration's `versions` say, for the next reader to compare: called after the file was written, or once what
// another wrote there is in the records. Only a file of this client's own holds its keys in the order one reads it by.
enum class By { This, Another };
void exported(const Place& place, const nlohmann::json& versions, By by);
// The configuration was rewritten: with the same `versions`, it stays the one that was exported.
void restated(const Place& place, const nlohmann::json& versions);
// "<size>:<time>" of a file, empty where there is none; and a mark by which one text is told from another, the same in
// every build and on every machine.
std::string stat_of(const fs::path& file);
std::string digest(const nlohmann::json& record);

// The stat of the configuration this client wrote last, read from the head of the file.
std::optional<std::string> exported_stat(const Place& place);

}  // namespace xlings::state
