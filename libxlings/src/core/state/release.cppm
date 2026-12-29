// The record of one release: what a package at one version provides (design 2026-12-29 D266).
//
// A home and a project keep one file per release, `<data>/releases/<store name>@<version>.json`. The version
// records the rest of xlings reads (xvm::VersionDB) are made of them, and the form earlier clients read, one map of
// every target of the home, is written from them (`join`) and read into them (`split`).
//
// What a record leaves out is what being in one record says: which release an entry is of, its group's root and
// members, the directory of its payload. `encode` reads its own result back; a release whose entries do not come back
// exactly as they were is written entry by entry instead, so no shape an earlier client wrote is lost.
export module xlings.core.state.release;

import std;
import nlohmann.json;

export namespace xlings::state {

struct ReleaseId {
    std::string package;   // `xim:glib`; `unowned:<target>` for a registration no package made
    std::string version;
    auto operator<=>(const ReleaseId&) const = default;
};

// The name of its record: the two components of its payload's path, as a root of the store is named
// (docs/specs/store-roots.md §2), every byte a file name cannot hold on some system written `%XX`.
std::string file_name(const ReleaseId& id);
// The release a record's name says it is of: for one whose text cannot be read.
ReleaseId release_named(std::string_view file);

// One version of one target, as a version record writes it.
struct Entry {
    std::string target;
    std::string key;                            // the version key, spelled as it was first registered
    std::string type;                           // the target's, as this release states it
    std::string filename;
    nlohmann::json data;                        // the version's record, whole
    std::map<std::string, std::string> edges;   // the pairwise bindings earlier clients read: peer -> its key
    bool operator==(const Entry&) const = default;
};

struct Release {
    ReleaseId id;
    std::vector<Entry> entries;   // by target, then key
    bool operator==(const Release&) const = default;
};

// Whose record an entry is: its payload's package and version, else the release its group names.
ReleaseId release_of(std::string_view target, std::string_view key, const nlohmann::json& data);

// The format a document of the state says it is of; 0 where it says none.
int format_of(const nlohmann::json& document);

// The record's text form. `home` is the home whose store the payloads lie in: a path beneath it is not written.
nlohmann::json encode(const Release& release, std::string_view home);
// Says why where the document is no record of this format, whatever it holds instead.
std::expected<Release, std::string> decode(const nlohmann::json& record, std::string_view home);

// The releases of a map of version records (`versions` of a home's or a project's configuration), and that map again.
std::map<ReleaseId, Release> split(const nlohmann::json& versions);
nlohmann::json join(std::span<const Release* const> releases);

}  // namespace xlings::state
