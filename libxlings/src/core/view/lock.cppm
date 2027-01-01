export module xlings.core.view.declaration:lock;

import std;
import xlings.core.platforms;

// `xlings.lock`: the resolution an environment's declaration led to (design 2026-12-15 D117, the
// specification docs/specs/xlings-lock.md). One row per package and platform; a command writes it, a
// person commits it and never edits it. This module is the file and the rows' arithmetic; the install
// reads and writes it through them.
export namespace xlings::view::lock {

// The namespace of the default index: `xim:gcc` and `gcc` are one package.
inline constexpr std::string_view kDefaultIndex = "xim";

// `xim:gcc` and `gcc` as one spelling.
std::string normalize(std::string_view id);

struct Row {
    std::string id;                          // `xim:gcc`, as the install record names it
    std::string version;                     // exact
    std::string platform;                    // `linux-x86_64`
    std::string index;                       // the source and its snapshot: `xim@2026.12.14.2`; empty when not known
    std::string sha256;                      // of the archive the recipe gave for this platform; empty when it gave none
    std::vector<std::string> dependency_of;  // the declared packages whose closure holds this one; a declared package is not its own
    std::string declared_as;                 // the declaration's spelling of it, when that is not its `id`: a bare name another index's package answered
    bool operator==(const Row&) const = default;
};

struct Lock {
    int version { 1 };
    std::vector<Row> rows;                   // sorted by id, then platform
    bool operator==(const Lock&) const = default;
};

// The file, read; an absent file is an empty lock; one that cannot be read is why, with its line.
std::expected<Lock, std::string> read(const std::filesystem::path& file);

// The text of a lock: fixed form, sorted, one change of a row changes only its lines.
std::string render(const Lock& lock);

// The file written when its text differs (atomically); whether it was written.
std::expected<bool, std::string> write(const std::filesystem::path& file, const Lock& lock);

// A row is of one platform; what is asked is asked for a machine, whose packages may be taken from several: the row of
// the first of them that has one answers.
using platforms::Here;
const Row* find(const Lock& lock, std::string_view id, const Here& here);
// The version a row holds, as a record of that machine has it: `23.1.3+openkal` for an image.
std::string version_of(const Row& row, const Here& here);

// The row of a declared package by the key the declaration has for it. A bare key is the default index's package,
// unless a row says it was declared so: the lock keeps the package the name led to, whatever the indexes publish since.
const Row* declared_row(const Lock& lock, std::string_view key, const Here& here);

// A package of an install and the packages it needs, as the install records state them.
struct Node {
    std::string id;
    std::string version;
    std::string index;
    std::string sha256;
    std::vector<std::string> deps;           // ids of the nodes it needs
    std::string platform {};                 // the one it was taken from; empty: the machine's own
};

// A declared package's closure on a platform replaces what the lock held for it: the rows only it
// needed go, the rows others need stay, and its nodes are rows with it among their `dependency_of`.
// `closure[0]` is the declared package; `declared` is every package the declaration names (the
// declared ones are rows even when nothing else needs them); `key` is the one of them that led to it.
void record(Lock& lock, const Here& here, std::span<const Node> closure, std::span<const std::string> declared,
            std::string_view key = {});

// A declared package leaves the declaration (`declared` is what remains): its contribution is dropped
// as above, and with it the row of its own that nothing else needs.
void forget(Lock& lock, const Here& here, std::string_view declared_id, std::span<const std::string> declared);

struct Delta {
    int added { 0 };
    int removed { 0 };
    int changed { 0 };
    bool empty() const { return added + removed + changed == 0; }
};
Delta diff(const Lock& before, const Lock& after);

// What a declaration says of a package: its id as the table spells it, and its constraint on this platform.
struct Declared {
    std::string key;
    std::string constraint;
};

struct Problem {
    enum class Kind { NoRow, Unsatisfied, NoPlatform };
    Kind kind { Kind::NoRow };
    std::string key;
    std::string why;                         // `declaration changed: gcc` and the like, as a diagnostic says it
};

// Whether the lock satisfies the declaration on a platform: each declared package has a row on it whose
// version meets the constraint. A lock with rows only for other platforms is `NoPlatform`.
std::vector<Problem> check(const Lock& lock, const Here& here, std::span<const Declared> declared);

// The version the lock gives a declared package on a platform when it still meets the constraint.
std::optional<std::string> pinned(const Lock& lock, const Here& here, const Declared& declared);

// The packages the lock gives a version for on a platform, by `normalize`d id: what a resolver is told to keep. Two
// packages of one name are two entries, and neither's version is the other's.
std::map<std::string, std::string> pins(const Lock& lock, const Here& here);

// What a declaration asks an install for on a platform: each package with its constraint (`intel:duo@^3`), a key the
// lock bound to another index's package as that package.
std::vector<std::string> targets(const Lock& lock, const Here& here, std::span<const Declared> declared);

}  // namespace xlings::view::lock
