module xlings.core.subos.offline;

import std;
import mcpplibs.os;
import luban.platform;
import xlings.core.log;
import xlings.core.xim.payload;
import xlings.runtime;

namespace xlings::subos::offline {

namespace fs = std::filesystem;

namespace {

// `from` at `to` unless `to` is there: copied beside it, then moved in, so a
// half copy is never taken for the thing.
std::expected<bool, std::string> place_(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (fs::exists(to, ec)) return false;
    // A link left to what is gone (an index checkout that moved) is not it.
    if (fs::is_symlink(fs::symlink_status(to, ec))) fs::remove(to, ec);
    fs::create_directories(to.parent_path(), ec);
    const auto staged = fs::path(to.string() + ".offline");
    fs::remove_all(staged, ec);  // subos-remove-all-ok: this copy's own staging directory
    const auto copied = mcpplibs::os::fs::copy_tree(from, staged);
    if (copied) fs::rename(staged, to, ec);
    if (!copied || ec) {
        const auto why = copied ? ec.message() : copied.error().message();
        fs::remove_all(staged, ec);  // subos-remove-all-ok: this copy's own staging directory
        return std::unexpected(std::format("cannot place {} at {}: {}", from.string(), to.string(), why));
    }
    return true;
}

// What a home keeps under data/ beside its indexes -- its store, what it works with, its records: a name of these is not
// an index's.
bool homes_own_(std::string_view name) {
    constexpr std::array<std::string_view, 7> kDirectories{"xpkgs", "runtimedir", "stale", "trash", "bound", "roots", "archive-index"};
    return name.starts_with(".") || name.ends_with(".json") || std::ranges::contains(kDirectories, name);
}

ErrorEvent refused_(std::string message, std::string hint = {}) {
    return {.code = ErrorCode::InvalidInput, .message = std::move(message), .recoverable = true, .hint = std::move(hint)};
}

// Whether a level of the layout is there. It is a directory itself: one that is a link names what is outside the
// directory given, and is refused with the way to a directory that holds its content.
std::expected<bool, ErrorEvent> level_(const fs::path& root, const fs::path& at) {
    std::error_code ec;
    const auto type = fs::symlink_status(at, ec).type();
    if (type == fs::file_type::not_found) return false;
    if (type == fs::file_type::symlink || luban::platform::dir_link_target(at))
        return std::unexpected(refused_(
            std::format("{} is a link, and only what {} holds itself is taken", at.string(), root.string()),
            std::format("make a copy that holds the content (cp -rL {0} {0}.copy) and give that directory", root.string())));
    // A file beside the directories (a note, a file manager's own) is not part of the layout.
    return type == fs::file_type::directory;
}

// The levels below `at` that are part of the layout, in name order.
std::expected<std::vector<fs::path>, ErrorEvent> levels_below_(const fs::path& root, const fs::path& at) {
    std::vector<fs::path> out;
    const auto here = level_(root, at);
    if (!here) return std::unexpected(here.error());
    if (!*here) return out;
    for (const auto& entry : luban::platform::dir_entries(at)) {
        const auto held = level_(root, entry.path());
        if (!held) return std::unexpected(held.error());
        if (*held) out.push_back(entry.path());
    }
    std::ranges::sort(out);
    return out;
}

// What is inside one is placed as it is: directories, files, and links, which are copied as links. A record xlings
// writes again after placing it is a file of its own.
std::expected<void, ErrorEvent> placeable_(const fs::path& tree) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(tree / fs::path(xim::kPayloadStampFile), ec)))
        return std::unexpected(refused_((tree / fs::path(xim::kPayloadStampFile)).string() + " is a link, not a payload's record"));
    fs::recursive_directory_iterator it(tree, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto type = it->symlink_status(ec).type();
        if (type != fs::file_type::directory && type != fs::file_type::regular && type != fs::file_type::symlink
            && !luban::platform::dir_link_target(it->path()))
            return std::unexpected(refused_(it->path().string() + " is not a file, a directory or a link"));
    }
    if (ec) return std::unexpected(refused_(std::format("{} cannot be read: {}", tree.string(), ec.message())));
    return {};
}

}  // namespace

std::expected<std::vector<Carried>, ErrorEvent> content(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return std::unexpected(refused_(dir.string() + ": not a directory to make it from"));
    std::vector<Carried> out;
    const auto packages = levels_below_(dir, dir / "payloads");
    if (!packages) return std::unexpected(packages.error());
    for (const auto& package : *packages) {
        const auto versions = levels_below_(dir, package);
        if (!versions) return std::unexpected(versions.error());
        for (const auto& version : *versions)
            out.push_back({version, fs::path("xpkgs") / package.filename() / version.filename(), true});
    }
    // The default index, its sub-indexes and every named one, each where a home keeps it (data/<name>).
    const auto indexes = levels_below_(dir, dir / "index");
    if (!indexes) return std::unexpected(indexes.error());
    for (const auto& index : *indexes) {
        const auto name = index.filename().string();
        if (homes_own_(name))
            return std::unexpected(refused_(std::format("{}: '{}' is a name of the home's own, not an index's", index.string(), name)));
        out.push_back({index, index.filename(), false});
    }
    for (const auto& carried : out)
        if (auto ok = placeable_(carried.from); !ok) return std::unexpected(ok.error());
    return out;
}

std::expected<std::size_t, std::string> place(std::span<const Carried> content, const fs::path& home) {
    std::size_t placed = 0;
    for (const auto& carried : content) {
        const auto to = home / "data" / carried.under_data;
        const auto done = place_(carried.from, to);
        if (!done) return std::unexpected(done.error());
        if (!*done) continue;
        if (carried.payload) xim::forget_registrations(to);
        ++placed;
    }
    log::debug("{} carried things placed in {}", placed, home.string());
    return placed;
}

}  // namespace xlings::subos::offline
