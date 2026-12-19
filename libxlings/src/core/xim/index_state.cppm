// The index group's reads and writes besides a sync (design 2026-12-18 §5.1): a snapshot taken as
// a configured index's copy, the mirror the home downloads from, and how long ago each index was
// checked. The machine interface's `adopt_index`, `index_mirror`, `set_index_mirror` and
// `index_status` and libxlings::index are these functions, so the records are one.
export module xlings.core.xim.index_state;

import std;
import xlings.runtime;

export namespace xlings::xim::index_state {

// The file a snapshot taken as an index's copy carries, naming where it came from. A copy with it,
// or with the `.xlings-index-version` an artifact fetch writes, is one the home placed; any other
// (a git checkout, a directory a person keeps) is the person's and is never replaced.
inline constexpr std::string_view kSnapshotMarker = ".xlings-index-snapshot";

// Takes `snapshot` (one index's files, as `xlings download --with-index` or a staging writes them)
// as the copy of the configured index `name`, exchanged in one step so no reader sees half of it.
// Record `index_adopted`: `name`, `dir`, `state` ("placed" or "kept"), `reason` when kept. An index
// the home does not configure is not found.
int cmd_adopt(std::string_view name, const std::filesystem::path& snapshot, EventStream& stream);

// Record `index_mirror`: `mirror`, the region the home downloads from.
int cmd_mirror(EventStream& stream);

// Sets the home's mirror (its `.xlings.json`), under the home's configuration lock. Record
// `index_mirror`: the value now in force (a declaration above the home's configuration, its
// xlings.toml or a project's, keeps its own) and `changed`, whether the file changed.
int cmd_set_mirror(std::string_view mirror, EventStream& stream);

// Record `index_status`: `checked_seconds_ago` of the home's last check of its indexes (one check
// asks every index; absent: never checked), `fresh` (checked within `ttl`), and per configured
// index `name`, `dir`, `present` and `revision` (the published snapshot's version; empty for a git
// copy).
int cmd_status(std::chrono::seconds ttl, EventStream& stream);

}  // namespace xlings::xim::index_state

module :private;

import nlohmann.json;
import mcpplibs.os;
import luban.platform;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.xim.index_cmd;
import xlings.core.xim.repo;

namespace xlings::xim::index_state {

namespace {

namespace fs = std::filesystem;

const IndexRepo* configured_(std::string_view name) {
    for (const auto& repo : Config::index_repos())
        if (repo.name == name) return &repo;
    return nullptr;
}

}  // namespace

int cmd_adopt(std::string_view name, const fs::path& snapshot, EventStream& stream) {
    const auto* repo = configured_(name);
    if (!repo) {
        stream.emit(ErrorEvent{.code = ErrorCode::NotFound,
                               .message = std::format("no index named '{}' is configured", name), .recoverable = false});
        return 1;
    }
    std::error_code ec;
    if (!fs::is_directory(snapshot, ec)) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = std::format("the snapshot {} is no directory", snapshot.string()),
                               .recoverable = false});
        return 2;
    }
    const auto dir = Config::repo_dir_for(*repo, /*projectScope=*/false);
    const auto report = [&](std::string_view state, std::string_view reason) {
        nlohmann::json record{{"name", repo->name}, {"dir", dir.string()}, {"state", state}};
        if (!reason.empty()) record["reason"] = reason;
        stream.emit(DataEvent{"index_adopted", record.dump()});
        return 0;
    };
    if (Config::is_local_repo_source(*repo, false)) return report("kept", "the index is a directory of its own");
    const bool present = fs::exists(dir, ec);
    if (present && fs::exists(dir / ".git", ec)) return report("kept", "the copy is a git checkout");
    if (present && !fs::exists(dir / ".xlings-index-version", ec) && !fs::exists(dir / kSnapshotMarker, ec))
        return report("kept", "the copy was not placed by this home");
    auto staged = dir;
    staged += std::format(".staging-{:x}", std::random_device{}());
    fs::create_directories(staged.parent_path(), ec);
    fs::copy(snapshot, staged, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) {
        const auto why = ec.message();
        fs::remove_all(staged, ec);
        return report("kept", std::format("the snapshot could not be copied: {}", why));
    }
    luban::platform::write_string_to_file((staged / kSnapshotMarker).string(), snapshot.generic_string() + "\n");
    auto swapped = present ? mcpplibs::os::fs::exchange(staged, dir) : mcpplibs::os::fs::place(staged, dir);
    fs::remove_all(staged, ec);
    if (!swapped) return report("kept", std::format("the copy could not be exchanged: {}", swapped.error().message()));
    return report("placed", {});
}

int cmd_mirror(EventStream& stream) {
    stream.emit(DataEvent{"index_mirror", nlohmann::json{{"mirror", Config::mirror()}}.dump()});
    return 0;
}

int cmd_set_mirror(std::string_view mirror, EventStream& stream) {
    if (mirror.empty()) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput, .message = "a mirror is named", .recoverable = false});
        return 2;
    }
    const std::string value(mirror);
    auto committed = update_home_config(Config::paths().homeDir, [&](nlohmann::json& j) {
        if (j.value("mirror", std::string{}) == value) return false;
        j["mirror"] = value;
        return true;
    });
    if (!committed) {
        stream.emit(ErrorEvent{.code = ErrorCode::Permission, .message = committed.error(), .recoverable = true});
        return 1;
    }
    Config::note_home_mirror(value);
    // The value in force: a declaration above the home's configuration keeps its own.
    stream.emit(DataEvent{"index_mirror", nlohmann::json{{"mirror", Config::mirror()}, {"changed", *committed}}.dump()});
    return 0;
}

int cmd_status(std::chrono::seconds ttl, EventStream& stream) {
    auto rows = nlohmann::json::array();
    for (const auto& repo : Config::index_repos()) {
        const auto dir = Config::repo_dir_for(repo, /*projectScope=*/false);
        std::error_code ec;
        rows.push_back({{"name", repo.name}, {"dir", dir.string()}, {"present", fs::is_directory(dir, ec)},
                        {"revision", installed_index_version(dir)}});
    }
    nlohmann::json record{{"indexes", std::move(rows)}};
    const auto age = index_checked_age_seconds();
    if (age >= 0) record["checked_seconds_ago"] = age;
    record["fresh"] = age >= 0 && age <= ttl.count();
    stream.emit(DataEvent{"index_status", record.dump()});
    return 0;
}

}  // namespace xlings::xim::index_state
