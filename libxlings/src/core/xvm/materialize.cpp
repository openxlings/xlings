module xlings.core.xvm.materialize;

import std;
import nlohmann.json;
import luban.journal;
import luban.platform;
import xlings.core.log;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;
import xlings.core.xvm.switch_plan;

namespace xlings::xvm::materialize {
namespace {
fs::path normal_(const fs::path& path) {
    std::error_code ec;
    auto absolute = fs::absolute(path, ec);
    auto normalized = (ec ? path : absolute).lexically_normal();
    while (normalized != normalized.root_path() && normalized.filename().empty())
        normalized = normalized.parent_path();
    return normalized;
}
// Said where an entry is in the way and is not provably xlings' own: what it
// is, and what to do -- the entry is kept, so the next step is the user's.
constexpr const char* unobserved_ =
    "user-owned or unobserved entry preserved (neither recorded nor a link to a "
    "registered package file); move it aside and retry";
bool below_(const fs::path& root, const fs::path& path) {
    auto r = root.begin(), p = path.begin();
    for (; r != root.end(); ++r, ++p) if (p == path.end() || *r != *p) return false;
    return p != path.end();
}
std::expected<bool, std::string> present_(const fs::path& path) {
    std::error_code ec;
    auto status = fs::symlink_status(path, ec);
    if (status.type() == fs::file_type::not_found &&
        (!ec || ec == std::errc::no_such_file_or_directory)) return false;
    if (ec) return std::unexpected(path.string() + ": " + ec.message());
    return true;
}
// ── The record of placed files ──────────────────────────────────────────
//
// A file placed by copying (platform::place_file: no link reaches its source
// -- another volume, a filesystem without links, #755) proves nothing by
// itself: it is neither a link to the source nor the same file object, and
// equal bytes do not prove whose a file is. Neither does a Windows hard link
// once its package is reinstalled: the payload's file is a new object, and
// the link holds the old one. The root keeps a record of the files it was
// given that way (`.placed-files.json`): every copy, and every file on
// Windows -- the destination, the source, and the size and time the file had.
// Such a file is xlings' own while it is as recorded; one whose size or time
// changed is someone's edit and is kept, as any entry not proven ours is. The
// record is written before the file is published and leaves with it, so a
// crash leaves a record without a file (nothing), never a file without a
// record (a user's file in the way).
struct Copy {
    fs::path source;
    std::uintmax_t size { 0 };
    std::int64_t time { 0 };         // the copy's last write, in the file clock's ticks
    std::int64_t sourceTime { 0 };   // the source's, when it was copied
    bool operator==(const Copy&) const = default;
};
struct Copies {
    fs::path root;
    std::map<std::string, std::vector<Copy>> at;   // destination, relative to the root
    std::string unreadable;                        // a record there that could not be read
};
constexpr std::string_view copies_file_ = ".placed-files.json";

std::optional<std::pair<std::uintmax_t, std::int64_t>> stat_(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (ec || !fs::is_regular_file(status)) return std::nullopt;
    const auto size = fs::file_size(path, ec);
    if (ec) return std::nullopt;
    const auto time = fs::last_write_time(path, ec);
    if (ec) return std::nullopt;
    return std::pair{size, static_cast<std::int64_t>(time.time_since_epoch().count())};
}
// A source as a copy of it was made: through its links (a payload's
// libfoo.so -> libfoo.so.1 is copied as the file it names).
std::optional<std::pair<std::uintmax_t, std::int64_t>> source_stat_(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) return std::nullopt;
    const auto size = fs::file_size(path, ec);
    if (ec) return std::nullopt;
    const auto time = fs::last_write_time(path, ec);
    if (ec) return std::nullopt;
    return std::pair{size, static_cast<std::int64_t>(time.time_since_epoch().count())};
}
std::string key_(const Copies& copies, const fs::path& destination) {
    if (copies.root.empty()) return {};
    const auto relative = normal_(destination).lexically_relative(copies.root);
    if (relative.empty() || *relative.begin() == "..") return {};
    return relative.generic_string();
}
// The record proving `path` -- the entry at `original`, or that entry parked
// aside -- is the copy of `source` placed there, unchanged.
const Copy* copy_of_(const Copies& copies, const fs::path& path, const fs::path& source, const fs::path& original) {
    const auto found = copies.at.find(key_(copies, original));
    if (found == copies.at.end()) return nullptr;
    const auto now = stat_(path);
    if (!now) return nullptr;
    const auto wanted = normal_(source);
    for (const auto& copy : found->second)
        if (copy.source == wanted && copy.size == now->first && copy.time == now->second) return &copy;
    return nullptr;
}
Copies read_copies_(const fs::path& root) {
    Copies copies{.root = normal_(root)};
    const auto file = copies.root / copies_file_;
    if (auto there = present_(file); there && !*there) return copies;
    std::ifstream in(file, std::ios::binary);
    const auto doc = in ? nlohmann::json::parse(std::string(std::istreambuf_iterator<char>(in), {}), nullptr, false)
                        : nlohmann::json();
    if (!doc.is_object() || !doc.contains("copies") || !doc["copies"].is_object()) {
        copies.unreadable = file.string() + ": the record of copied files cannot be read";
        return copies;
    }
    const auto& recorded = doc["copies"];
    for (auto entry = recorded.begin(); entry != recorded.end(); ++entry) {
        const auto& records = entry.value();
        if (!records.is_array()) continue;
        for (const auto& record : records) {
            if (!record.is_object() || !record.contains("source") || !record["source"].is_string()) continue;
            copies.at[entry.key()].push_back({
                .source = normal_(fs::path(record["source"].get<std::string>())),
                .size = record.value("size", std::uintmax_t{0}),
                .time = record.value("time", std::int64_t{0}),
                .sourceTime = record.value("source_time", std::int64_t{0}),
            });
        }
    }
    return copies;
}
std::expected<void, std::string> write_copies_(const Copies& copies) {
    if (!copies.unreadable.empty())
        return std::unexpected(copies.unreadable + "; remove it and retry (a copy it named is placed again)");
    const auto file = copies.root / copies_file_;
    std::error_code ec;
    if (copies.at.empty()) {
        if (!fs::remove(file, ec) && ec) return std::unexpected(file.string() + ": cannot remove: " + ec.message());
        return {};
    }
    auto doc = nlohmann::json::object();
    auto& at = doc["copies"] = nlohmann::json::object();
    for (const auto& [destination, records] : copies.at) {
        auto& list = at[destination] = nlohmann::json::array();
        for (const auto& copy : records)
            list.push_back({{"source", copy.source.string()}, {"size", copy.size},
                            {"time", copy.time}, {"source_time", copy.sourceTime}});
    }
    try {
        luban::platform::write_file_atomic(file.string(), doc.dump(2) + "\n");
    } catch (const std::exception& error) {
        return std::unexpected(file.string() + ": cannot write the record of copied files: " + error.what());
    }
    return {};
}

bool refers_(const fs::path& path, const fs::path& source, const fs::path& original, const Copies& copies) {
    std::error_code ec;
    const auto target = luban::platform::read_symlink(path, ec);
    if (!ec) {
        if (normal_(target.is_absolute() ? target : original.parent_path() / target) == normal_(source)) return true;
        if (!luban::platform::on_windows()) return false;
    }
    if (normal_(source) == original) return false;
    ec.clear();
    // File object identity proves a hard link or directory junction. Byte
    // equality of an unknown regular file does not prove ownership: a copy
    // is proven by its record.
    if (fs::equivalent(path, source, ec) && !ec) return true;
    return copy_of_(copies, path, source, original) != nullptr;
}
// Placed from `source` and still what `source` is: a link, the same file, or
// a copy made from the source as it is now. A copy of a source that changed
// since (a package reinstalled in place) is ours and out of date.
bool current_(const fs::path& path, const fs::path& source, const fs::path& original, const Copies& copies) {
    if (!refers_(path, source, original, copies)) return false;
    std::error_code ec;
    if (!luban::platform::read_symlink(path, ec).empty() && !ec) return true;
    ec.clear();
    if (fs::equivalent(path, source, ec) && !ec) return true;
    const auto* copy = copy_of_(copies, path, source, original);
    const auto now = source_stat_(source);
    return copy && now && now->first == copy->size && now->second == copy->sourceTime;
}
// THE CLAIMS, ASKED BY PLACE. A home claims a place for every version it ever registered, and a change asks of each entry
// it touches whose it is. Read from the first claim to the last for each, a package of 409 entries took 55 s in a home of
// 6,000 versions: the answer is at the place itself, or at a directory above it.
class Places_ {
public:
    explicit Places_(std::span<const AssetClaim> claims) : claims_(claims) {
        for (std::size_t i = 0; i < claims.size(); ++i) at_[normal_(claims[i].destination).native()].push_back(i);
    }
    // The claims to `place`, and those to a directory above it that take what is below; in the order they were given.
    std::vector<const AssetClaim*> over(const fs::path& place) const {
        std::vector<std::size_t> found;
        if (const auto here = at_.find(place.native()); here != at_.end()) found = here->second;
        for (auto above = place.parent_path(); above.has_relative_path(); above = above.parent_path())
            if (const auto it = at_.find(above.native()); it != at_.end())
                std::ranges::copy_if(it->second, std::back_inserter(found), [&](std::size_t i) { return claims_[i].descendants; });
        std::ranges::sort(found);
        std::vector<const AssetClaim*> out;
        for (const auto i : found) out.push_back(&claims_[i]);
        return out;
    }
    // Whether a claim names an entry below the directory `place`.
    bool below(const fs::path& place) const {
        const auto under = (place / fs::path()).native();
        const auto it = at_.lower_bound(under);
        return it != at_.end() && it->first.starts_with(under);
    }

private:
    std::span<const AssetClaim> claims_;
    std::map<fs::path::string_type, std::vector<std::size_t>> at_;
};

std::optional<fs::path> owner_(const fs::path& path, const fs::path& original,
                              const Places_& places, const Copies& copies) {
    for (const auto* claim : places.over(original)) {
        const auto destination = normal_(claim->destination);
        auto source = claim->source;
        if (destination != original) source /= original.lexically_relative(destination);
        if (refers_(path, source, original, copies)) return normal_(source);
    }
    return std::nullopt;
}
std::expected<std::vector<fs::path>, std::string> entries_(const fs::path& path) {
    std::vector<fs::path> result;
    std::error_code ec;
    fs::directory_iterator it(path, ec), end;
    if (ec) return std::unexpected(path.string() + ": cannot read directory: " + ec.message());
    for (; it != end; it.increment(ec)) {
        if (ec) return std::unexpected(path.string() + ": cannot finish reading directory: " + ec.message());
        result.push_back(it->path());
    }
    if (ec) return std::unexpected(path.string() + ": cannot finish reading directory: " + ec.message());
    std::ranges::sort(result);
    return result;
}
// A directory is linked (a junction on Windows, which crosses volumes); a
// file is linked where a link reaches its source and copied where none can
// (platform::place_file). True: it needs its record -- a copy, or any file on
// Windows, whose hard link stops proving itself when the payload is replaced.
std::expected<bool, std::string> link_(const fs::path& source, const fs::path& destination) {
    std::error_code ec;
    if (fs::is_directory(source, ec)) {
        if (luban::platform::on_windows()) {
            if (!luban::platform::create_directory_link(destination.string(), source.string()))
                return std::unexpected("cannot create directory link " + destination.string());
        } else fs::create_symlink(source, destination, ec);
        if (ec) return std::unexpected(destination.string() + ": cannot create derived link: " + ec.message());
        return false;
    }
    auto placed = luban::platform::place_file(source, destination);
    if (!placed)
        return std::unexpected(std::format("{}: cannot place {}: {}", destination.string(), source.string(), placed.error()));
    if (placed->copied) log::debug("[xvm] copied {} ({})", source.string(), placed->why);
    return placed->copied || luban::platform::on_windows();
}
std::expected<fs::path, std::string> scratch_(const fs::path& directory) {
    std::random_device random;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto candidate = directory / (".xlings-materialize-" +
            std::format("{:08x}{:08x}", random(), random()));
        std::error_code ec;
        if (fs::create_directory(candidate, ec)) return candidate;
        if (ec && ec != std::errc::file_exists)
            return std::unexpected(candidate.string() + ": cannot create owned staging: " + ec.message());
    }
    return std::unexpected("cannot reserve unique materializer staging in " + directory.string());
}
struct Operation {
    AssetChange change;
    bool unwrap { false };
    std::optional<fs::path> previous;
};
struct Done {
    Operation operation;
    fs::path stage;
    fs::path backup;
    std::vector<Proof> tree;
    std::vector<fs::path> directories;
    bool published { false };
};
// A copy made in a staging entry: where it is now, and where it is published.
struct Made {
    fs::path staged;
    Proof proof;
};
std::expected<void, std::string> build_tree_(const fs::path& source, const fs::path& destination,
    const fs::path& published, std::vector<Proof>& proof, std::vector<fs::path>& directories,
    std::vector<Made>& copied, int depth = 0) {
    if (depth > 64) return std::unexpected(source.string() + ": directory asset exceeds 64 levels");
    std::error_code ec;
    if (!fs::create_directory(destination, ec) || ec)
        return std::unexpected(destination.string() + ": cannot create derived directory");
    directories.push_back(published);
    auto entries = entries_(source);
    if (!entries) return std::unexpected(entries.error());
    for (const auto& entry : *entries) {
        const auto to = destination / entry.filename();
        const auto final = published / entry.filename();
        if (fs::is_directory(entry, ec) && !fs::is_symlink(entry, ec)) {
            auto built = build_tree_(entry, to, final, proof, directories, copied, depth + 1);
            if (!built) return built;
        } else {
            auto linked = link_(entry, to);
            if (!linked) return std::unexpected(linked.error());
            proof.push_back({entry, final});
            if (*linked) copied.push_back({to, {entry, final}});
        }
    }
    return {};
}
std::expected<void, std::string> clear_tree_(Done& done, const fs::path& at, const Copies& copies) {
    std::error_code ec;
    const auto& destination = done.operation.change.destination;
    for (const auto& proof : done.tree | std::views::reverse) {
        const auto entry = at / proof.destination.lexically_relative(destination);
        auto present = present_(entry);
        if (!present) return std::unexpected(present.error());
        if (!*present) continue;
        if (!refers_(entry, proof.source, proof.destination, copies))
            return std::unexpected(entry.string() + ": derived tree contains changed or user-owned data; preserved");
        if (!fs::remove(entry, ec) || ec) return std::unexpected(entry.string() + ": cannot remove owned link");
    }
    for (const auto& directory : done.directories | std::views::reverse) {
        const auto entry = at / directory.lexically_relative(destination);
        ec.clear();
        auto present = present_(entry);
        if (!present) return std::unexpected(present.error());
        if (!*present) continue;
        if (!fs::is_directory(fs::symlink_status(entry, ec)) || ec)
            return std::unexpected(entry.string() + ": changed directory entry preserved");
        if (!fs::remove(entry, ec) && ec)
            return std::unexpected(entry.string() + ": nonempty derived directory preserved: " + ec.message());
    }
    return {};
}
std::expected<void, std::string> unlink_proven_(const fs::path& path, const fs::path& source,
                                              const fs::path& original, const Copies& copies) {
    auto present = present_(path);
    if (!present) return std::unexpected(present.error());
    if (!*present) return {};
    if (!refers_(path, source, original, copies))
        return std::unexpected(path.string() + ": changed or user-owned entry preserved");
    std::error_code ec;
    if (!fs::remove(path, ec) || ec) return std::unexpected(path.string() + ": cannot remove derived entry: " + ec.message());
    return {};
}
std::expected<std::vector<AssetChange>, std::string> obsolete_(
    std::span<const AssetClaim> claims, std::span<const AssetClaim> desired, const Copies& copies);
}

struct Prepared::State {
    fs::path root;
    std::vector<AssetClaim> claims;
    std::vector<Operation> operations;
    Copies copies;
};
struct Applied::State {
    std::vector<Done> done;
    std::vector<Proof> proof;
    std::vector<fs::path> newDirectories;
    // The record of copies as it was (restored by a rollback) and as this
    // transaction has written it (every copy it made, and the ones it
    // replaced, until commit keeps only what is there).
    Copies before;
    Copies copies;
    bool recorded { false };
    bool finished { false };
};

Prepared::Prepared() : state_(std::make_unique<State>()) {}
std::vector<fs::path> Prepared::removals() const {
    std::vector<fs::path> out;
    for (const auto& operation : state_->operations)
        if (operation.change.remove) out.push_back(operation.change.destination);
    return out;
}
Prepared::~Prepared() {}
Prepared::Prepared(Prepared&& other) : state_(std::move(other.state_)) {}
Prepared& Prepared::operator=(Prepared&& other) { state_ = std::move(other.state_); return *this; }
Applied::Applied() : state_(std::make_unique<State>()) {}
Applied::~Applied() {
    if (state_ && !state_->finished) {
        auto result = rollback();
        if (!result) log::error("[xvm] materializer rollback: {}", result.error());
    }
}
Applied::Applied(Applied&& other) : state_(std::move(other.state_)) {}
Applied& Applied::operator=(Applied&& other) {
    if (state_ && !state_->finished) {
        auto result = rollback();
        if (!result) log::error("[xvm] materializer rollback: {}", result.error());
    }
    state_ = std::move(other.state_);
    return *this;
}
const std::vector<Proof>& Applied::proofs() const { return state_->proof; }

std::expected<std::vector<AssetClaim>, std::string> collect_claims(const VersionDB& db,
    const WorkspaceInstalled& installed, const fs::path& subosRoot,
    const fs::path& libraryRoot, const std::string& home, ClaimSource source) {
    std::vector<AssetClaim> result;
    std::set<std::pair<fs::path, fs::path>> seen;
    for (const auto& [target, keys] : installed) {
        for (const auto& version : keys) {
            const auto* data = get_vdata(db, target, version);
            if (!data) {
                if (source == ClaimSource::Recorded) continue;
                return std::unexpected(target + "@" + version + ": installed asset registration missing");
            }
            const auto prefix = data->sourceHome.empty() ? home : data->sourceHome;
            for (auto header : group_header_assets(db, target, version)) {
                header.sourceDir = expand_path(header.sourceDir, prefix);
                const auto relative = fs::path(header.destinationPrefix);
                if (relative.is_absolute()) return std::unexpected("header destination must be relative");
                for (const auto& part : relative)
                    if (part == "..") return std::unexpected("header destination escapes its scope");
                if (source == ClaimSource::Recorded) {
                    const auto destination = subosRoot / "usr/include" / relative;
                    if (!header.sourceDir.empty() && seen.emplace(header.sourceDir, destination).second)
                        result.push_back({header.sourceDir, destination, true});
                    continue;
                }
                std::vector<AssetChange> entries;
                auto expanded = append_headers(entries, header, subosRoot / "usr/include");
                if (!expanded) return std::unexpected(expanded.error());
                for (const auto& entry : entries) {
                    std::error_code ec;
                    if (seen.emplace(entry.source, entry.destination).second)
                        result.push_back({entry.source, entry.destination, fs::is_directory(entry.source, ec)});
                }
            }
            const auto library = library_placement(db, target, version, prefix);
            if (!library.empty() && seen.emplace(library.source, libraryRoot / library.name).second)
                result.push_back({library.source, libraryRoot / library.name, false});
            const auto file = file_placement(db, target, version, prefix);
            if (!file.empty() && seen.emplace(file.source, subosRoot / file.destination).second) {
                std::error_code ec;
                result.push_back({file.source, subosRoot / file.destination,
                    source == ClaimSource::Recorded || fs::is_directory(file.source, ec)});
            }
        }
    }
    return result;
}

std::expected<std::vector<AssetClaim>, std::string> registered_claims(const VersionDB& db,
    const fs::path& subosRoot, const fs::path& libraryRoot, const std::string& home) {
    WorkspaceInstalled every;
    for (const auto& [target, info] : db)
        for (const auto& [version, data] : info.versions) every[target].push_back(version);
    return collect_claims(db, every, subosRoot, libraryRoot, home, ClaimSource::Recorded);
}

bool placed_from(const fs::path& subosRoot, const fs::path& destination, const fs::path& source) {
    return !source.empty() && refers_(destination, source, normal_(destination), read_copies_(subosRoot));
}

fs::path placed_target(const fs::path& destination, const fs::path& source) {
    std::error_code ec;
    fs::path target = source;
    if (fs::is_symlink(destination, ec)) {
        target = fs::read_symlink(destination, ec);
        if (ec) return {};
        if (target.is_relative()) target = destination.parent_path() / target;
    }
    if (target.empty()) return {};
    const auto dir = fs::weakly_canonical(target.parent_path(), ec);
    return ec ? target : dir / target.filename();
}

std::expected<std::vector<AssetChange>, std::string> obsolete_assets(
    std::span<const AssetClaim> claims, std::span<const AssetClaim> desired, const fs::path& root) {
    return obsolete_(claims, desired, root.empty() ? Copies{} : read_copies_(root));
}
namespace {
std::expected<std::vector<AssetChange>, std::string> obsolete_(
    std::span<const AssetClaim> claims, std::span<const AssetClaim> desired, const Copies& copies) {
    std::vector<AssetChange> result;
    const Places_ places(claims), wanted(desired);
    std::set<fs::path> visited;
    const auto inspect = [&](const auto& self, const fs::path& entry, int depth)
        -> std::expected<void, std::string> {
        if (depth > 64) return std::unexpected(entry.string() + ": directory asset exceeds 64 levels");
        if (!visited.insert(normal_(entry)).second) return {};
        auto present = present_(entry);
        if (!present) return std::unexpected(present.error());
        if (!*present) return {};
        const auto owner = owner_(entry, normal_(entry), places, copies);
        if (owner) {
            const bool retained = !wanted.over(normal_(entry)).empty() || wanted.below(normal_(entry));
            if (!retained) result.push_back({*owner, entry, true});
            return {};
        }
        std::error_code ec;
        const auto status = fs::symlink_status(entry, ec);
        if (ec) return std::unexpected(entry.string() + ": " + ec.message());
        if (!fs::is_directory(status)) return {};
        auto entries = entries_(entry);
        if (!entries) return std::unexpected(entries.error());
        for (const auto& child : *entries) {
            auto checked = self(self, child, depth + 1);
            if (!checked) return checked;
        }
        return {};
    };
    for (const auto& claim : claims) {
        auto checked = inspect(inspect, claim.destination, 0);
        if (!checked) return std::unexpected(checked.error());
    }
    return result;
}
}  // namespace
std::expected<void, std::string> append_headers(std::vector<AssetChange>& changes,
    const HeaderAsset& asset, const fs::path& includeRoot, bool remove) {
    if (asset.sourceDir.empty()) return {};
    const auto relative = fs::path(asset.destinationPrefix);
    if (relative.is_absolute()) return std::unexpected("header destination must be relative");
    for (const auto& part : relative) if (part == "..") return std::unexpected("header destination escapes its scope");
    auto entries = entries_(asset.sourceDir);
    if (!entries) return std::unexpected(entries.error());
    for (const auto& entry : *entries) changes.push_back({entry, includeRoot / relative / entry.filename(), remove});
    return {};
}

std::expected<Prepared, std::string> preflight_materialization(
    std::span<const AssetChange> changes, std::span<const AssetClaim> claims,
    const fs::path& subosRoot) {
    Prepared result;
    result.state_->root = normal_(subosRoot);
    result.state_->claims.assign(claims.begin(), claims.end());
    result.state_->copies = read_copies_(subosRoot);
    const auto& copies = result.state_->copies;
    const Places_ places(claims);
    std::map<fs::path, Operation> operations;
    for (auto change : changes) {
        change.destination = normal_(change.destination);
        if (!below_(result.state_->root, change.destination))
            return std::unexpected(change.destination.string() + ": asset destination escapes its SubOS");
        if (!change.source.empty()) change.source = normal_(change.source);
        const auto previous = operations.find(change.destination);
        if (previous != operations.end()) {
            if (previous->second.change.remove && !change.remove) operations.erase(previous);
            else if (!previous->second.change.remove && change.remove) continue;
            else if (previous->second.change.remove && change.remove) continue;
            else if (previous->second.change.source != change.source)
                return std::unexpected(change.destination.string() + ": contradictory materialization sources");
            else continue;
        }
        operations.emplace(change.destination, Operation{change});
    }
    // A previously unwrapped directory is a container, not an owned entry.
    // Check every leaf against the old ledger and plan leaf changes instead
    // of replacing the container (which could hold user data).
    std::vector<fs::path> containers;
    for (const auto& [destination, operation] : operations) {
        auto exists = present_(destination);
        if (!exists) return std::unexpected(exists.error());
        if (!*exists || owner_(destination, destination, places, copies)) continue;
        std::error_code ec;
        if (fs::is_directory(destination, ec) && !fs::is_symlink(destination, ec) && !ec)
            containers.push_back(destination);
    }
    for (const auto& container : containers) {
        auto found = operations.find(container);
        if (found == operations.end()) continue;
        const auto change = found->second.change;
        std::error_code ec;
        if (!change.remove && (!fs::is_directory(change.source, ec) || ec))
            return std::unexpected(container.string() + ": real directory cannot be replaced by a file");
        std::vector<AssetChange> oldLeaves;
        const auto inspect = [&](const auto& self, const fs::path& at, int depth) -> std::expected<void, std::string> {
            if (depth > 64) return std::unexpected(at.string() + ": directory asset exceeds 64 levels");
            auto entries = entries_(at);
            if (!entries) return std::unexpected(entries.error());
            if (entries->empty()) return std::unexpected(at.string() + ": unobserved empty directory preserved");
            for (const auto& entry : *entries) {
                auto owned = owner_(entry, entry, places, copies);
                if (owned) {
                    bool belongs = false;
                    for (const auto* claim : places.over(container)) {
                        if (normal_(claim->destination) != container || !claim->descendants) continue;
                        const auto oldSource = claim->source / entry.lexically_relative(container);
                        if (refers_(entry, oldSource, entry, copies)) { belongs = true; break; }
                    }
                    if (belongs) oldLeaves.push_back({*owned, entry, true});
                    continue;
                }
                ec.clear();
                if (fs::is_directory(entry, ec) && !fs::is_symlink(entry, ec) && !ec) {
                    auto checked = self(self, entry, depth + 1);
                    if (!checked) return checked;
                } else return std::unexpected(entry.string() + ": " + unobserved_);
            }
            return {};
        };
        auto inspected = inspect(inspect, container, 0);
        if (!inspected) return std::unexpected(inspected.error());
        operations.erase(found);
        for (const auto& leaf : oldLeaves)
            if (!operations.contains(leaf.destination)) operations.emplace(leaf.destination, Operation{leaf});
        if (!change.remove) {
            const auto expand = [&](const auto& self, const fs::path& source, const fs::path& to, int depth) -> std::expected<void, std::string> {
                if (depth > 64) return std::unexpected(source.string() + ": directory asset exceeds 64 levels");
                auto entries = entries_(source);
                if (!entries) return std::unexpected(entries.error());
                for (const auto& entry : *entries) {
                    const auto target = to / entry.filename();
                    ec.clear();
                    if (fs::is_directory(entry, ec) && !fs::is_symlink(entry, ec) && !ec) {
                        auto expanded = self(self, entry, target, depth + 1);
                        if (!expanded) return expanded;
                    } else {
                        auto previous = operations.find(target);
                        if (previous == operations.end() || previous->second.change.remove)
                            operations.insert_or_assign(target, Operation{{entry, target, false}});
                    }
                }
                return {};
            };
            auto expanded = expand(expand, change.source, container, 0);
            if (!expanded) return std::unexpected(expanded.error());
        }
    }
    // An asset a recipe declares that this payload does not have is not
    // placed -- as before this materializer: recipes declare their assets
    // across versions, and a version without one (gcc 15.1.0 ships no
    // libasan.so) is not a broken install. What exists and cannot be read
    // still refuses: that is not "absent".
    for (auto it = operations.begin(); it != operations.end();) {
        if (it->second.change.remove) { ++it; continue; }
        std::error_code ec;
        const auto status = fs::status(it->second.change.source, ec);
        if (status.type() == fs::file_type::not_found
            && (!ec || ec == std::errc::no_such_file_or_directory)) {
            log::debug("[xvm] asset source missing, not placed: {}", it->second.change.source.string());
            it = operations.erase(it);
            continue;
        }
        if (ec) return std::unexpected(it->second.change.source.string() + ": asset source is unreadable: " + ec.message());
        ++it;
    }
    // A declared directory and another package's descendant must merge into
    // a real directory, never write through the existing payload link.
    for (auto& [destination, operation] : operations) {
        if (operation.change.remove) continue;
        std::error_code ec;
        if (fs::is_directory(operation.change.source, ec)) {
            for (const auto& [child, nested] : operations)
                if (!nested.change.remove && below_(destination, child)) operation.unwrap = true;
        }
    }
    // Plan every linked ancestor's conversion while everything is still read-only.
    std::vector<Operation> unwrapping;
    for (const auto& [destination, operation] : operations) {
        for (auto parent = destination.parent_path(); parent != result.state_->root;
             parent = parent.parent_path()) {
            if (parent.empty() || parent == parent.parent_path()) break;
            std::error_code ec;
            auto exists = present_(parent);
            if (!exists) return std::unexpected(exists.error());
            if (!*exists) continue;
            luban::platform::read_symlink(parent, ec);
            const bool linked = !ec || fs::is_symlink(parent, ec) || owner_(parent, parent, places, copies).has_value();
            if (!linked) {
                ec.clear();
                if (!fs::is_directory(parent, ec) || ec)
                    return std::unexpected(parent.string() + ": asset parent is not a directory");
                continue;
            }
            auto source = owner_(parent, parent, places, copies);
            if (!source) return std::unexpected(parent.string() + ": parent link " + unobserved_);
            if (!fs::is_directory(*source, ec) || ec)
                return std::unexpected(parent.string() + ": declared parent source is unreadable");
            if (!operations.contains(parent)) unwrapping.push_back({{*source, parent, false}, true, source});
            else operations.at(parent).unwrap = true;
        }
    }
    for (auto& operation : unwrapping) operations.emplace(operation.change.destination, std::move(operation));
    for (auto& [destination, operation] : operations) {
        auto exists = present_(destination);
        if (!exists) return std::unexpected(exists.error());
        if (*exists) {
            if (!operation.change.remove && current_(destination, operation.change.source, destination, copies) && !operation.unwrap) continue;
            auto owner = owner_(destination, destination, places, copies);
            if (!owner) return std::unexpected(destination.string() + ": " + unobserved_);
            operation.previous = *owner;
        } else if (operation.change.remove) continue;
        result.state_->operations.push_back(std::move(operation));
    }
    return result;
}

std::expected<void, std::string> Applied::rollback() {
    if (!state_ || state_->finished) return {};
    std::string failures;
    const auto failed = [&](const std::string& error) {
        if (!failures.empty()) failures += "; ";
        failures += error;
    };
    for (auto& done : state_->done | std::views::reverse) {
        const auto& change = done.operation.change;
        auto backup = done.backup.empty() ? std::expected<bool, std::string>{false} : present_(done.backup);
        if (!backup) { failed(backup.error()); continue; }
        if (done.published && !change.remove) {
            auto current = present_(change.destination);
            if (!current) { failed(current.error()); continue; }
            if (*current) {
                if (done.operation.unwrap) {
                    // Removing only the exact links we created preserves any
                    // concurrently added regular file or directory.
                    auto cleared = clear_tree_(done, change.destination, state_->copies);
                    if (!cleared) { failed(cleared.error()); continue; }
                } else {
                    auto removed = unlink_proven_(change.destination, change.source, change.destination, state_->copies);
                    if (!removed) { failed(removed.error()); continue; }
                }
            }
        }
        if (*backup) {
            auto restored = luban::platform::rename_no_replace(done.backup, change.destination);
            if (!restored) { failed(restored.error() + "; original entry retained in " + done.backup.string()); continue; }
        }
        const auto staged = done.stage / "entry";
        auto pending = present_(staged);
        if (!pending) failed(pending.error());
        else if (*pending && staged != done.backup) {
            auto removed = done.operation.unwrap ? clear_tree_(done, staged, state_->copies)
                                                  : unlink_proven_(staged, change.source, change.destination, state_->copies);
            if (!removed) failed(removed.error());
        }
        std::error_code ec;
        if (!done.stage.empty() && !fs::remove(done.stage, ec) && ec)
            failed(done.stage.string() + ": recovery entries retained: " + ec.message());
    }
    for (const auto& directory : state_->newDirectories | std::views::reverse) {
        std::error_code ec;
        if (fs::is_directory(directory, ec) && !fs::is_symlink(directory, ec)) fs::remove(directory, ec);
    }
    // The copies this transaction recorded went with it.
    if (state_->recorded)
        if (auto restored = write_copies_(state_->before); !restored) failed(restored.error());
    state_->finished = true;
    if (!failures.empty()) return std::unexpected(std::move(failures));
    return {};
}

std::expected<void, std::string> Applied::commit() {
    if (!state_ || state_->finished) return {};
    // The caller already made metadata durable. Cleanup failure must retain
    // the backup and may not roll the newly committed projection back.
    state_->finished = true;
    std::string failures;
    for (auto& done : state_->done) {
        if (!done.backup.empty()) {
            auto removed = unlink_proven_(done.backup, *done.operation.previous, done.operation.change.destination,
                                          state_->copies);
            if (!removed) {
                if (!failures.empty()) failures += "; ";
                failures += removed.error();
                continue;
            }
        }
        std::error_code ec;
        if (!done.stage.empty() && !fs::remove(done.stage, ec) && ec) {
            if (!failures.empty()) failures += "; ";
            failures += done.stage.string() + ": owned staging cleanup failed: " + ec.message();
        }
    }
    // The record keeps the copies that are there, as they were placed: a copy
    // this transaction replaced or removed, or one gone since, leaves it. Of
    // several for one place the last is what is there: the files of two
    // packages may agree in size and time.
    if (const auto& copies = state_->copies; copies.unreadable.empty()) {
        auto kept = copies;
        for (auto it = kept.at.begin(); it != kept.at.end();) {
            const auto path = kept.root / fs::path(it->first);
            const auto now = stat_(path);
            std::vector<Copy> still;
            for (auto copy : it->second | std::views::reverse) {
                if (!now || !still.empty()) break;
                if (copy.size != now->first || copy.time != now->second) {
                    // A hard link whose source changed in place is still
                    // that file: its record follows it.
                    std::error_code ec;
                    if (!fs::equivalent(path, copy.source, ec) || ec) continue;
                    copy.size = now->first;
                    copy.time = copy.sourceTime = now->second;
                }
                still.push_back(std::move(copy));
            }
            it->second = std::move(still);
            it = it->second.empty() ? kept.at.erase(it) : std::next(it);
        }
        if (kept.at != (state_->recorded ? copies : state_->before).at)
            if (auto written = write_copies_(kept); !written) {
                if (!failures.empty()) failures += "; ";
                failures += written.error();
            }
    }
    if (!failures.empty()) return std::unexpected("materialization committed; recovery entries retained: " + failures);
    return {};
}

std::expected<Applied, std::string> Prepared::execute(const std::function<void(std::size_t done, std::size_t of)>& placing) {
    Applied result;
    // The record as it is now: another transaction may have written it since
    // the preflight read it.
    result.state_->before = read_copies_(state_->root);
    result.state_->copies = result.state_->before;
    auto& copies = result.state_->copies;
    const auto fail = [&](const std::string& reason) -> std::expected<Applied, std::string> {
        auto restored = result.rollback();
        return std::unexpected(reason + (restored ? std::string{} : "; rollback: " + restored.error()));
    };
    const auto parents = [&](const fs::path& destination) -> std::expected<void, std::string> {
        std::vector<fs::path> missing;
        for (auto directory = destination.parent_path();; directory = directory.parent_path()) {
            auto present = present_(directory);
            if (!present) return std::unexpected(present.error());
            const bool inside = directory == state_->root || below_(state_->root, directory);
            if (*present) {
                std::error_code ec;
                luban::platform::read_symlink(directory, ec);
                const bool link = !ec;
                ec.clear();
                if (!fs::is_directory(directory, ec) || (inside && link) || ec)
                    return std::unexpected(directory.string() + ": refusing to write through an unobserved parent");
                // Check every ancestor inside the declared scope, even when
                // the immediate parent already exists. OS links above the
                // explicit scope (macOS /tmp) are outside this ownership rule.
                if (!inside || directory == state_->root) break;
            } else missing.push_back(directory);
            if (directory.empty() || directory == directory.parent_path())
                return std::unexpected("missing filesystem root for materialization");
        }
        for (const auto& directory : missing | std::views::reverse) {
            std::error_code ec;
            if (!fs::create_directory(directory, ec) || ec)
                return std::unexpected(directory.string() + ": parent creation conflict");
            result.state_->newDirectories.push_back(directory);
        }
        return {};
    };
    std::size_t begun = 0;
    for (auto operation : state_->operations) {
        if (placing) placing(begun++, state_->operations.size());
        const auto& change = operation.change;
        auto current = present_(change.destination);
        if (!current) return fail(current.error());
        if (*current) {
            if (!operation.previous || !refers_(change.destination, *operation.previous, change.destination, copies)) {
                // Earlier directory conversion in this transaction owns these
                // leaf links. The proof is local to Applied, never a cache.
                const auto created = std::ranges::find_if(result.state_->proof, [&](const Proof& proof) {
                    return proof.destination == change.destination
                        && refers_(change.destination, proof.source, change.destination, copies);
                });
                if (created == result.state_->proof.end())
                    return fail(change.destination.string() + ": ownership changed after preflight; entry preserved");
                operation.previous = created->source;
            }
            if (!change.remove && !operation.unwrap && current_(change.destination, change.source, change.destination, copies))
                continue;
        } else if (change.remove) continue;
        else if (operation.previous) return fail(change.destination.string() + ": owned entry disappeared after preflight");
        auto createdParents = parents(change.destination);
        if (!createdParents) return fail(createdParents.error());
        auto stage = scratch_(change.destination.parent_path());
        if (!stage) return fail(stage.error());
        result.state_->done.push_back({operation, *stage});
        auto& done = result.state_->done.back();
        const auto entry = done.stage / "entry";
        if (!change.remove) {
            std::vector<Made> copied;
            if (operation.unwrap) {
                auto built = build_tree_(change.source, entry, change.destination, done.tree, done.directories, copied);
                if (!built) return fail(built.error());
            } else {
                auto linked = link_(change.source, entry);
                if (!linked) return fail(linked.error());
                if (*linked) copied.push_back({entry, {change.source, change.destination}});
            }
            // Recorded before it is published: see Copies.
            for (const auto& made : copied) {
                const auto copy = stat_(made.staged);
                const auto source = source_stat_(made.proof.source);
                const auto key = key_(copies, made.proof.destination);
                if (!copy || !source || key.empty())
                    return fail(made.staged.string() + ": the copy of " + made.proof.source.string() + " cannot be recorded");
                copies.at[key].push_back({normal_(made.proof.source), copy->first, copy->second, source->second});
            }
            // A failed write changed nothing on disk (written atomically): the
            // rollback restores the record only once one was written.
            if (!copied.empty()) {
                if (auto written = write_copies_(copies); !written) return fail(written.error());
                result.state_->recorded = true;
            }
        }
        if (operation.previous) {
            if (!change.remove) {
                auto exchanged = luban::platform::exchange_paths(entry, change.destination);
                if (!exchanged) return fail(exchanged.error());
                if (*exchanged) {
                    done.backup = entry;
                    done.published = true;
                    if (!refers_(entry, *operation.previous, change.destination, copies))
                        return fail(change.destination.string() + ": foreign entry raced publication; restoring it");
                }
            }
            if (!done.published) {
                done.backup = done.stage / "previous";
                auto parked = luban::platform::rename_no_replace(change.destination, done.backup);
                if (!parked) return fail(parked.error());
                if (!refers_(done.backup, *operation.previous, change.destination, copies))
                    return fail(change.destination.string() + ": foreign entry raced publication; restoring it");
            }
        }
        if (!change.remove && !done.published) {
            auto published = luban::platform::rename_no_replace(entry, change.destination);
            if (!published) return fail(published.error());
            done.published = true;
        }
        if (done.published) {
            if (operation.unwrap) result.state_->proof.insert(result.state_->proof.end(), done.tree.begin(), done.tree.end());
            else result.state_->proof.push_back({change.source, change.destination});
        }
    }
    return result;
}

std::expected<Prepared, std::string> prepare_projection_change(
    const VersionDB& dbBefore, const WorkspaceInstalled& installedBefore, const Workspace& activeBefore,
    const VersionDB& dbAfter, const WorkspaceInstalled& installedAfter, const Workspace& activeAfter,
    const std::set<std::string>& reconfigured,
    const fs::path& subosRoot, const fs::path& libraryRoot, const std::string& home,
    std::span<const fs::path> releasedSources) {
    luban::journal::Timed timed("projection");
    std::set<std::string> moved(reconfigured.begin(), reconfigured.end());
    const auto differs = [&](const auto& before, const auto& after) {
        for (const auto& [name, value] : after) {
            const auto it = before.find(name);
            if (it == before.end() || it->second != value) moved.insert(name);
        }
        for (const auto& [name, value] : before)
            if (!after.contains(name)) moved.insert(name);
    };
    differs(activeBefore, activeAfter);
    differs(installedBefore, installedAfter);

    WorkspaceInstalled oldMoved, newMoved, staying;
    for (const auto& [name, keys] : installedBefore)
        if (moved.contains(name)) oldMoved[name] = keys;
    for (const auto& [name, key] : activeAfter)
        (moved.contains(name) ? newMoved : staying)[name] = {key};

    auto recorded = collect_claims(dbBefore, installedBefore, subosRoot, libraryRoot, home);
    if (!recorded) return std::unexpected(recorded.error());
    // Ownership is proven against what the scope records AND what the home
    // has registered (see registered_claims): an upgraded home's unrecorded
    // projection links are xlings' own, and are replaced like recorded ones.
    // What is registered from now on counts as well: a change that was begun and not ended is made again.
    for (const auto* db : { &dbBefore, &dbAfter })
        if (auto registered = registered_claims(*db, subosRoot, libraryRoot, home))
            recorded->insert(recorded->end(), registered->begin(), registered->end());
    auto leaving = collect_claims(dbBefore, oldMoved, subosRoot, libraryRoot, home);
    if (!leaving) return std::unexpected(leaving.error());
    for (const auto& released : releasedSources)
        for (const auto& claim : *recorded) {
            const auto relative = claim.source.lexically_relative(released);
            if (!relative.empty() && *relative.begin() != "..") leaving->push_back(claim);
        }
    auto desired = collect_claims(dbAfter, newMoved, subosRoot, libraryRoot, home, ClaimSource::Present);
    if (!desired) return std::unexpected(desired.error());
    auto kept = collect_claims(dbAfter, staying, subosRoot, libraryRoot, home);
    if (!kept) return std::unexpected(kept.error());

    auto retained = *desired;
    retained.insert(retained.end(), kept->begin(), kept->end());
    auto obsolete = obsolete_assets(*leaving, retained, subosRoot);
    if (!obsolete) return std::unexpected(obsolete.error());
    auto changes = std::move(*obsolete);
    for (const auto& claim : *desired) changes.push_back({claim.source, claim.destination, false});
    // A place that two packages claim is of the one registered last. Where that one leaves, the other has it again.
    const Places_ taken(*desired), left(*leaving);
    const auto copies = read_copies_(subosRoot);
    std::map<fs::path, fs::path> again;
    for (const auto& claim : *kept) {
        const auto place = normal_(claim.destination);
        std::error_code ec;
        if (claim.descendants || !taken.over(place).empty() || !fs::is_regular_file(claim.source, ec)) continue;
        if (refers_(place, claim.source, place, copies) || !owner_(place, place, left, copies)) continue;
        again.insert_or_assign(place, claim.source);
    }
    for (const auto& [place, source] : again) changes.push_back({source, place, false});
    return preflight_materialization(changes, *recorded, subosRoot);
}

}

