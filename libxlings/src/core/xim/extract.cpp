module xlings.core.xim.extract;

import std;
// libarchive's names as upstream spells them, its constants (ARCHIVE_OK, AE_IFLNK, ...) as C++
// constants; LC_CTYPE likewise from the C library's (design D25: no header outside a binding).
import mcpplibs.mwrap.libarchive;
import mcpplibs.mwrap.libc.macros;
import luban.platform;
import mcpplibs.os;

using namespace mcpplibs::mwrap::libarchive::macros;
using mcpplibs::mwrap::libc::macros::LC_CTYPE;

namespace xlings::xim {

std::unique_lock<std::mutex> opening() {
    static std::mutex one;
    return std::unique_lock(one);
}

namespace detail_ {

// libarchive's "write to disk" sink takes care of file creation,
// permissions, ownership, hardlink/symlink resolution. We only flip on
// the safety bits — no ACLs / extended attributes / fflags. We do NOT
// set SECURE_NOABSOLUTEPATHS here because we deliberately rewrite each
// entry's pathname into the (absolute) destDir below; that flag would
// reject every entry. Absolute paths in the original archive are
// filtered out by check_safe_pathname_() before rebasing.
constexpr int kWriteFlags =
      ARCHIVE_EXTRACT_TIME
    | ARCHIVE_EXTRACT_PERM
    | ARCHIVE_EXTRACT_SECURE_NODOTDOT      // reject "../" in entry path
    | ARCHIVE_EXTRACT_SECURE_SYMLINKS;     // refuse following symlinks during extraction


// The first link among the directories from `root` down to where `entry` is written, or nothing:
// what ARCHIVE_EXTRACT_SECURE_SYMLINKS makes libarchive refuse, for a destination whose path its
// writer cannot walk (see ExtractOptions::LinkWalk).
std::filesystem::path link_above_(const std::filesystem::path& root, std::filesystem::path entry) {
    namespace fs = std::filesystem;
    if (!entry.has_filename()) entry = entry.parent_path();
    const auto above = entry.parent_path().lexically_relative(root);
    fs::path at = root;
    std::error_code ec;
    for (const auto& part : above) {
        if (part == "." || part.empty()) continue;
        if (part == "..") return {};
        at /= part;
        const auto status = fs::symlink_status(at, ec);
        if (!ec && fs::is_symlink(status)) return at;
    }
    return {};
}

std::expected<std::string, std::string>
check_safe_pathname_(const char* raw) {
    if (!raw || !*raw) return std::unexpected("empty pathname");
    std::string_view sv{raw};
    if (sv.front() == '/' || (sv.size() >= 3 && sv[1] == ':')) {  // POSIX abs or Windows X:
        return std::unexpected(std::format("absolute path rejected: {}", sv));
    }
    // Block entries that explicitly try to climb out of the staging tree.
    // libarchive does its own check at extraction time too; this is a
    // belt-and-braces gate.
    for (std::size_t i = 0; i + 1 < sv.size(); ++i) {
        if (sv[i] == '.' && sv[i+1] == '.'
            && (i == 0 || sv[i-1] == '/' || sv[i-1] == '\\')
            && (i+2 == sv.size() || sv[i+2] == '/' || sv[i+2] == '\\')) {
            return std::unexpected(std::format("dot-dot path rejected: {}", sv));
        }
    }
    return std::string{sv};
}

// The components of `rel` ("." and empty ones are not components).
std::vector<std::string_view> path_components_(std::string_view rel) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= rel.size(); ++i) {
        if (i == rel.size() || rel[i] == '/' || rel[i] == '\\') {
            auto part = rel.substr(start, i - start);
            if (!part.empty() && part != ".") parts.push_back(part);
            start = i + 1;
        }
    }
    return parts;
}

// `rel` without its first `n` components; nullopt when it has no more than `n`.
std::optional<std::string> strip_components_(std::string_view rel, int n) {
    const auto parts = path_components_(rel);
    if (parts.size() <= static_cast<std::size_t>(n)) return std::nullopt;
    std::string kept;
    for (std::size_t i = static_cast<std::size_t>(n); i < parts.size(); ++i) {
        if (!kept.empty()) kept += '/';
        kept += parts[i];
    }
    return kept;
}

std::string path_from_wide_(const wchar_t* raw) {
    if (!raw || !*raw) return {};
    try {
        return std::filesystem::path(std::wstring(raw)).generic_string();
    } catch (...) {
        return {};
    }
}

std::string entry_pathname_(archive_entry* entry) {
    if (auto* path = ::archive_entry_pathname_utf8(entry); path && *path) {
        return std::string(path);
    }
    if (auto* path = ::archive_entry_pathname(entry); path && *path) {
        return std::string(path);
    }
    return path_from_wide_(::archive_entry_pathname_w(entry));
}

std::string entry_hardlink_(archive_entry* entry) {
    if (auto* path = ::archive_entry_hardlink_utf8(entry); path && *path) {
        return std::string(path);
    }
    if (auto* path = ::archive_entry_hardlink(entry); path && *path) {
        return std::string(path);
    }
    return path_from_wide_(::archive_entry_hardlink_w(entry));
}

std::string libarchive_error_(struct archive* a) {
    if (auto* msg = ::archive_error_string(a); msg && *msg) {
        return msg;
    }
    return "unknown libarchive error";
}

// User/group lookup callbacks for archive_write_disk that always return
// 0 (root). Wired into archive_write_disk_set_user_lookup so libarchive
// never falls back to getpwnam_r/getgrnam_r — see the call site for the
// rationale.
//
// Signature matches libarchive's `archive_write_disk_set_user_lookup` /
// `set_group_lookup` callback type:
//     la_int64_t (*lookup)(void* private_data, const char* name, la_int64_t id);
la_int64_t const_root_lookup_uid_(void*, const char*, la_int64_t) { return 0; }

la_int64_t const_root_lookup_gid_(void*, const char*, la_int64_t) { return 0; }

// The class and the full text of a failure libarchive reported on `a`.
// libarchive's own text names the file ("Can't create '…'") but not the
// reason; the errno it recorded is the reason, and it decides the class.
ExtractError write_failure_(struct archive* a, std::string what) {
    const int err = ::archive_errno(a);
    auto message = std::move(what) + ": " + libarchive_error_(a);
    if (err == 0) return { ExtractErrorKind::LocalWriteFailure, std::move(message) };
    const std::error_code ec(err, std::generic_category());
    message += " (" + ec.message() + ")";
    return { write_failure_kind(ec), std::move(message) };
}

// Inside `root`, after every symlink on the way is resolved.
bool contained_(const std::filesystem::path& p, const std::filesystem::path& root) {
    std::error_code ec;
    auto real = std::filesystem::weakly_canonical(p, ec);
    if (ec) return false;
    auto rel = real.lexically_relative(root);
    return !rel.empty() && *rel.begin() != "..";
}

std::expected<void, ExtractError>
copy_archive_file_(const std::filesystem::path& target,
                   const std::filesystem::path& path,
                   bool replace) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto failed = [&](std::string_view step) {
        return std::unexpected(ExtractError{
            write_failure_kind(ec),
            std::format("copying linked file {} to {}: {}: {}",
                        target.string(), path.string(), step, ec.message())});
    };
    {
        const auto one = opening();
        fs::create_directories(path.parent_path(), ec);
    }
    if (ec) return failed("create_directories");
    // The copy carries whether the member may be started, in both forms.
    if (auto copied = mcpplibs::os::fs::copy_file(target, path, replace); !copied) {
        using mcpplibs::os::errc;
        const auto code = copied.error().code;
        return std::unexpected(ExtractError{
            code == errc::no_space ? ExtractErrorKind::NoSpace
            : code == errc::permission ? ExtractErrorKind::PermissionDenied
                                       : ExtractErrorKind::LocalWriteFailure,
            std::format("copying linked file {} to {}: {}", target.string(), path.string(),
                        copied.error().message())});
    }
    // Natively the copy keeps the whole mode the archive gave the member; an image keeps
    // no mode but the executable property.
    if constexpr (!mcpplibs::os::is_image) {
        const auto status = fs::status(target, ec);
        if (ec) return failed("status");
        fs::permissions(path, status.permissions(), ec);
        if (ec) return failed("permissions");
    }
    auto mtime = fs::last_write_time(target, ec);
    if (!ec) fs::last_write_time(path, mtime, ec);
    if (ec) return failed("last_write_time");
    return {};
}

// A hard-link entry materialised as a copy of the file it links to. The
// target is an earlier entry of the same archive (tar stores the first
// occurrence as the file and later ones as links to it), so it is on disk;
// one that is not, or that is not a regular file inside the destination,
// is a malformed archive -- following it could copy a file from outside.
std::expected<void, ExtractError>
linked_file_is_here_(const std::filesystem::path& target,
                     const std::filesystem::path& path,
                     const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::symlink_status(target, ec).type() != fs::file_type::regular
        || !contained_(target, root)
        || !contained_(path.parent_path(), root)) {
        return std::unexpected(ExtractError{
            ExtractErrorKind::InvalidInputArchive,
            std::format("hard link {} -> {}: the target is not a regular file "
                        "extracted earlier from this archive",
                        path.string(), target.string())});
    }
    return {};
}

std::expected<void, ExtractError>
copy_linked_file_(const std::filesystem::path& target,
                  const std::filesystem::path& path,
                  const std::filesystem::path& root) {
    if (auto here = linked_file_is_here_(target, path, root); !here) return here;
    return copy_archive_file_(target, path, true);
}

// The link itself, where xlings walks the paths and not libarchive, which looks at every name of the linked file's path
// whatever it is told: below a volume it asks for `C:` in the current directory, and no hard link was made there (#828).
// The error of the file system where it makes none.
std::expected<std::error_code, ExtractError>
link_file_(const std::filesystem::path& target, const std::filesystem::path& path, const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (!ec)
        if (auto here = linked_file_is_here_(target, path, root); !here) return std::unexpected(std::move(here).error());
    if (!ec) fs::remove(path, ec);
    if (!ec) fs::create_hard_link(target, path, ec);
    return ec;
}

struct DeferredFileLink {
    std::filesystem::path path;
    std::filesystem::path relativeTarget;
};

// Only files written by this extraction can stand in for a link. Resolving
// after the last entry also covers archives that list links before the file
// they name. Neither the source nor the destination may traverse a link.
std::expected<void, ExtractError>
copy_symbolic_file_(const DeferredFileLink& link,
                    const std::filesystem::path& root,
                    const std::unordered_set<std::filesystem::path>& regularFiles) {
    namespace fs = std::filesystem;
    auto refuse = [&](std::string_view reason) {
        return std::unexpected(ExtractError{
            ExtractErrorKind::LocalWriteFailure,
            std::format("cannot create symbolic link {} -> {}: the destination cannot create "
                        "symbolic links, and {}", link.path.string(), link.relativeTarget.string(), reason)});
    };
    const auto has_colon = [](const fs::path& path) {
        return path.native().find(static_cast<fs::path::value_type>(':')) != fs::path::string_type::npos;
    };
    const auto relativePath = link.path.lexically_relative(root);
    if (relativePath.empty() || *relativePath.begin() == ".." || has_colon(relativePath))
        return refuse("the link path is outside the permitted extraction paths");
    if (link.relativeTarget.empty() || link.relativeTarget.has_root_path() || has_colon(link.relativeTarget))
        return refuse("its target is not a relative file path");
    const auto parent = link.path.parent_path();
    const auto target = (parent / link.relativeTarget).lexically_normal();
    std::error_code ec;
    if (!regularFiles.contains(target)
        || fs::symlink_status(target, ec).type() != fs::file_type::regular
        || fs::weakly_canonical(target, ec) != target || ec)
        return refuse("its target is not a regular file from this archive inside the extraction directory");
    if (fs::weakly_canonical(parent, ec) != parent || ec)
        return refuse("the link's parent path traverses a symbolic link");
    return copy_archive_file_(target, link.path, false);
}

// Read each block of an entry's payload from `src` and write to `dst`.
std::expected<void, ExtractError>
copy_entry_data_(struct archive* src, struct archive* dst) {
    const void* buff = nullptr;
    std::size_t size = 0;
    la_int64_t offset = 0;
    for (;;) {
        int r = ::archive_read_data_block(src, &buff, &size, &offset);
        if (r == ARCHIVE_EOF) return {};
        if (r < ARCHIVE_OK) {
            return std::unexpected(ExtractError{
                ExtractErrorKind::InvalidInputArchive,
                "read_data_block: " + libarchive_error_(src)});
        }
        r = ::archive_write_data_block(dst, buff, size, offset);
        if (r < ARCHIVE_OK) {
            return std::unexpected(write_failure_(dst, "write_data_block"));
        }
    }
}

void ensure_archive_locale_() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (luban::platform::on_windows()) {
            if (!std::setlocale(LC_CTYPE, ".UTF-8")) {
                std::setlocale(LC_CTYPE, "");
            }
        } else {
            if (!std::setlocale(LC_CTYPE, "C.UTF-8")
                && !std::setlocale(LC_CTYPE, "en_US.UTF-8")) {
                std::setlocale(LC_CTYPE, "");
            }
        }
    });
}

}

ExtractErrorKind write_failure_kind(std::error_code ec) {
    if (ec == std::errc::no_space_on_device) return ExtractErrorKind::NoSpace;
    if (luban::platform::is_quota_exceeded(ec)) return ExtractErrorKind::NoSpace;
    if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted
        || ec == std::errc::read_only_file_system)
        return ExtractErrorKind::PermissionDenied;
    return ExtractErrorKind::LocalWriteFailure;
}

bool hard_link_refused(std::error_code ec) {
    return ec == std::errc::operation_not_permitted || ec == std::errc::permission_denied
        || ec == std::errc::cross_device_link || ec == std::errc::too_many_links
        || ec == std::errc::not_supported || ec == std::errc::operation_not_supported
        || ec == std::errc::function_not_supported;
}

namespace detail_ {
// A SYMBOLIC LINK TO A DIRECTORY IS A DIRECTORY LINK.
//
// A tar entry states a link's text and not what the text names, and one
// system -- Windows -- makes two kinds of symbolic link, fixed when the link is
// made: a link made as a file link over a directory is not traversed
// (`usr/include/machine -> amd64` of a NetBSD sysroot: every header under
// `machine/` "cannot open file"). What a link names is known once the whole
// archive is written, whatever the order of its entries, so the links are
// settled here: one whose text names a directory and that does not itself
// traverse is made again as a directory link. Where both kinds
// are one (every other system) a link to a directory is already traversed,
// and nothing is made again. A chain of links settles from its end, hence the
// repetition; a link that names nothing is left as it is.
void settle_directory_links_(const std::vector<std::filesystem::path>& links) {
    namespace fs = std::filesystem;
    // A chain settles from its end, so a pass can make another link settle; a
    // volume that reports a directory link made but still cannot traverse it
    // stops instead of recreating the same link forever.
    for (std::size_t pass = 0; pass <= links.size(); ++pass) {
        bool settled = false;
        for (auto const& link : links) {
            std::error_code ec;
            if (!fs::is_symlink(link, ec)) continue;
            const auto text = fs::read_symlink(link, ec);
            if (ec || text.empty()) continue;
            if (!fs::is_directory(text.is_absolute() ? text : link.parent_path() / text, ec)) continue;
            // Traversal is the question, so traversal is asked: a file link
            // over a directory may still answer `is_directory`.
            if (fs::directory_iterator(link, ec); !ec) continue;
            if (!fs::remove(link, ec) || ec) continue;
            if constexpr (mcpplibs::os::is_image) {
                // The image's C library expresses a link as the one POSIX
                // operation and drops the directory flag Windows fixes at
                // creation: ask the platform for the directory link itself.
                if (auto made = mcpplibs::os::fs::create_link(text, link, true); !made) {
                    // Not to be left without the link the archive holds.
                    std::error_code fallback;
                    fs::create_symlink(text, link, fallback);
                    continue;
                }
            } else {
                fs::create_directory_symlink(text, link, ec);
                // Not to be left without the link the archive holds.
                if (ec) { fs::create_symlink(text, link, ec); continue; }
            }
            std::error_code traversable;
            (void)fs::directory_iterator(link, traversable);
            if (!traversable) settled = true;
        }
        if (!settled) break;
    }
}
// What the destination holds, asked of it: symbolic links as the platform measures them, and case by writing a
// name one way and looking for it another.
FsHolds holds_of_(const std::filesystem::path& dest) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dest, ec);
    FsHolds out;
    const auto caps = luban::platform::fs_caps(dest);
    out.symlinks = !caps.measured || caps.symlinks;
    const auto probe = dest / ".xlings-case";
    if (std::ofstream(probe).good()) {
        out.caseNames = !fs::exists(dest / ".XLINGS-CASE", ec);
        fs::remove(probe, ec);
    }
    return out;
}

// Whether a package's members can all be there as they are: asked of each in turn.
class Faithful {
    FsHolds holds_;
    std::unordered_map<std::string, std::string> spelled_;   // each name stated, by its lower-case spelling

public:
    explicit Faithful(FsHolds holds) : holds_(holds) {}

    // Why the package cannot be placed with this member in it, or nothing.
    std::optional<std::string> refusal(std::string_view member, bool symlink) {
        const auto name = std::filesystem::path(member).lexically_normal().generic_string();
        if (symlink && !holds_.symlinks)
            return std::format("this file system cannot hold the symbolic link {} of the package", name);
        if (holds_.caseNames) return std::nullopt;
        std::filesystem::path prefix;
        for (const auto& part : std::filesystem::path(name)) {
            prefix /= part;
            const auto stated = prefix.generic_string();
            auto lower = stated;
            for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (const auto [it, fresh] = spelled_.try_emplace(lower, stated); !fresh && it->second != stated)
                return std::format("this file system cannot hold both {} and {} of the package: it does not tell "
                                   "names that differ in case apart", it->second, stated);
        }
        return std::nullopt;
    }
};
} // namespace detail_

std::expected<std::filesystem::path, ExtractError>
extract_archive_detailed(const std::filesystem::path& archive,
                         const std::filesystem::path& destDir,
                         const ExtractOptions& options) {
    namespace fs = std::filesystem;
    detail_::ensure_archive_locale_();

    std::error_code ec;
    {
        const auto one = opening();
        fs::create_directories(destDir, ec);
    }
    if (ec) {
        return std::unexpected(ExtractError{
            write_failure_kind(ec),
            std::format("create_directories({}) failed: {}",
                        destDir.string(), ec.message())});
    }

    if (!fs::exists(archive)) {
        return std::unexpected(ExtractError{
            ExtractErrorKind::InvalidInputArchive,
            std::format("archive does not exist: {}", archive.string())});
    }

    // Resolve symlinks in the destination root before handing paths to
    // libarchive. macOS exposes the temp dir under /var → /private/var,
    // and ARCHIVE_EXTRACT_SECURE_SYMLINKS refuses to write through any
    // symlink on the path. weakly_canonical follows existing prefix
    // links and leaves not-yet-created tail components alone.
    auto canonicalDest = fs::weakly_canonical(destDir, ec);
    if (ec) canonicalDest = destDir;  // fall back if canonicalization fails
    // Under an image's loader a POSIX file's execute property is marked where the volume keeps
    // one, or through the native entry where it does not (NFS, NTFS): set_file_executable asks both.
    bool marksExecutable = false;
    if constexpr (mcpplibs::os::is_image) marksExecutable = luban::platform::on_posix();

    bool copyFileSymlinks = false;
    if (options.copyFileSymlinksWhenUnavailable) {
        const auto caps = luban::platform::fs_caps(canonicalDest);
        copyFileSymlinks = caps.measured && !caps.symlinks;
    }

    std::optional<detail_::Faithful> faithful;
    if (options.faithful) faithful.emplace(options.holds ? *options.holds : detail_::holds_of_(canonicalDest));

    struct archive* src = ::archive_read_new();
    struct archive* dst = [] {
        const auto one = opening();   // it asks for the mask as well
        return ::archive_write_disk_new();
    }();

    auto cleanup = [&] {
        if (src) {
            ::archive_read_close(src);
            ::archive_read_free(src);
            src = nullptr;
        }
        if (dst) {
            ::archive_write_close(dst);
            ::archive_write_free(dst);
            dst = nullptr;
        }
    };

    if (!src || !dst) {
        cleanup();
        return std::unexpected(ExtractError{
            ExtractErrorKind::Internal,
            "libarchive: failed to allocate handles"});
    }

    ::archive_read_support_filter_all(src);
    ::archive_read_support_format_all(src);
    ::archive_read_set_format_option(src, "zip", "hdrcharset", "UTF-8");
    // A destination that begins with a volume is walked by xlings (design 2026-12-14, E16): under an
    // image libarchive's walk would look `C:` up as a name and stop, and its writer for Windows
    // writes a member through a link it made, whatever the flag says.
    const bool ownLinkWalk = options.linkWalk == ExtractOptions::LinkWalk::Own || canonicalDest.has_root_name();
    ::archive_write_disk_set_options(dst, ownLinkWalk ? (detail_::kWriteFlags & ~ARCHIVE_EXTRACT_SECURE_SYMLINKS)
                                                      : detail_::kWriteFlags);

    // Custom user/group lookup that always returns 0 (root). xim-pkgindex
    // tarballs are packed root:root by convention, and even when they
    // aren't, a non-root extractor can't honor non-root ownership anyway —
    // libarchive silently ignores the chown. The default
    // `archive_write_disk_set_standard_lookup` calls getpwnam_r/getgrnam_r
    // per unique uname/gname, which can stall multi-second when NSS routes
    // through LDAP / sssd / nscd that's misbehaving. Skipping that path
    // entirely is a 0-LOC-of-runtime-cost win with no observable
    // behavior change.
    ::archive_write_disk_set_user_lookup(dst, nullptr,
        &detail_::const_root_lookup_uid_, nullptr);
    ::archive_write_disk_set_group_lookup(dst, nullptr,
        &detail_::const_root_lookup_gid_, nullptr);

    // 4 MiB read block (was 64 KiB pre-0.4.20). For the 808 MiB musl-gcc
    // tarball that originally surfaced this, the change alone took
    // wall-clock from 217 s → 5.8 s — even faster than `tar -xpf` at 9.3 s
    // on the same input. Tiny block + one-syscall-per-block is the dominant
    // cost on multi-GiB archives; 4 MiB matches what GNU tar uses
    // internally and stays within libarchive's stack-friendly allocation
    // envelope.
    constexpr std::size_t kReadBlockSize = 4 * 1024 * 1024;
    if (::archive_read_open_filename(src, archive.string().c_str(), kReadBlockSize) != ARCHIVE_OK) {
        std::string err = std::format("open {}: {}",
            archive.string(), detail_::libarchive_error_(src));
        cleanup();
        return std::unexpected(ExtractError{
            ExtractErrorKind::InvalidInputArchive, std::move(err)});
    }

    // Progress is the share of the archive FILE read so far: known without a
    // first pass, and monotonic. Reported only when it crosses a percent.
    const auto totalBytes = static_cast<std::uint64_t>(fs::file_size(archive, ec));
    int reportedPercent = -1;
    auto report_progress = [&] {
        if (!options.onProgress || totalBytes == 0) return;
        const auto consumed = static_cast<std::uint64_t>(
            std::max<la_int64_t>(0, ::archive_filter_bytes(src, -1)));
        const auto percent = static_cast<int>(
            std::min<std::uint64_t>(100, consumed * 100 / totalBytes));
        if (percent == reportedPercent) return;
        reportedPercent = percent;
        options.onProgress({ .consumed = std::min<std::uint64_t>(consumed, totalBytes), .total = totalBytes });
    };

    // Hard links the filesystem refused and that were copied instead (X1).
    std::size_t copiedLinks = 0;
    std::string refusal;
    // The symbolic links written, for `settle_directory_links_` below.
    std::vector<fs::path> symlinks;
    std::vector<detail_::DeferredFileLink> deferredFileLinks;
    std::unordered_set<fs::path> regularFiles;
    // What `strip` drops, as far as the members read so far name it: every
    // member begins with the same components. Archives with several top-level
    // directories would be merged into one, a file of one replacing a file of
    // another with the same name, so that is the archive disagreeing with the
    // declaration too.
    std::vector<std::string> dropped;

    for (;;) {
        report_progress();
        struct archive_entry* entry = nullptr;
        int r = ::archive_read_next_header(src, &entry);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            std::string err = "next_header: " + detail_::libarchive_error_(src);
            cleanup();
            return std::unexpected(ExtractError{
                ExtractErrorKind::InvalidInputArchive, std::move(err)});
        }

        // Reroot the entry under destDir. archive_entry_pathname is a
        // relative path inside the archive; we vet it and prepend destDir.
        auto original = detail_::entry_pathname_(entry);
        auto safeRel = detail_::check_safe_pathname_(original.c_str());
        if (!safeRel) {
            cleanup();
            return std::unexpected(ExtractError{
                ExtractErrorKind::InvalidInputArchive,
                std::move(safeRel).error()});
        }
        if (options.strip > 0) {
            const auto parts = detail_::path_components_(*safeRel);
            const auto lead = std::min<std::size_t>(parts.size(), static_cast<std::size_t>(options.strip));
            const auto common = std::min<std::size_t>(lead, dropped.size());
            if (!std::equal(parts.begin(), parts.begin() + static_cast<std::ptrdiff_t>(common), dropped.begin())) {
                auto join = [](auto first, auto last) {
                    std::string s;
                    for (; first != last; ++first) s += std::string(*first) + "/";
                    return s;
                };
                cleanup();
                return std::unexpected(ExtractError{
                    ExtractErrorKind::InvalidInputArchive,
                    std::format("strip = {} drops the same first {} path component{} of every member, and the "
                                "archive's members begin with both {} and {} ({}): the archive has no single "
                                "top-level directory to drop",
                                options.strip, options.strip, options.strip == 1 ? "" : "s",
                                join(dropped.begin(), dropped.begin() + static_cast<std::ptrdiff_t>(common)),
                                join(parts.begin(), parts.begin() + static_cast<std::ptrdiff_t>(common)), original)});
            }
            for (auto i = dropped.size(); i < lead; ++i) dropped.emplace_back(parts[i]);
            auto kept = detail_::strip_components_(*safeRel, options.strip);
            if (!kept) {
                if (::archive_entry_filetype(entry) == AE_IFDIR) continue;
                cleanup();
                return std::unexpected(ExtractError{
                    ExtractErrorKind::InvalidInputArchive,
                    std::format("strip = {} drops the first {} path component{} of every member, and the "
                                "archive's member {} has no more than that",
                                options.strip, options.strip, options.strip == 1 ? "" : "s", original)});
            }
            *safeRel = std::move(*kept);
        }
        const auto entryPath = (canonicalDest / *safeRel).lexically_normal();
        const auto entryType = ::archive_entry_filetype(entry);
        if (faithful) {
            if (auto why = faithful->refusal(*safeRel, entryType == AE_IFLNK)) {
                cleanup();
                return std::unexpected(ExtractError{ExtractErrorKind::LocalWriteFailure, std::move(*why)});
            }
        }
        if (copyFileSymlinks) {
            regularFiles.erase(entryPath);
            if (entryType == AE_IFLNK) {
                const auto* target = ::archive_entry_symlink_w(entry);
                deferredFileLinks.push_back({entryPath, target ? fs::path(target) : fs::path{}});
                continue;
            }
        }
        auto rebased = entryPath.string();
        if (ownLinkWalk) {
            if (const auto through = detail_::link_above_(canonicalDest, entryPath); !through.empty()) {
                cleanup();
                return std::unexpected(ExtractError{
                    ExtractErrorKind::InvalidInputArchive,
                    std::format("cannot extract {} through the link {}", rebased, through.string())});
            }
        }
        ::archive_entry_set_pathname(entry, rebased.c_str());

        // Hardlinks may carry inner paths that point to other archive
        // entries — same vetting + rebase rule. Symlink *targets* stay
        // relative to the symlink (not vetted here); SECURE_SYMLINKS
        // prevents following them during extraction.
        auto hardlink = detail_::entry_hardlink_(entry);
        std::string rebasedHl;
        if (!hardlink.empty()) {
            auto safeHl = detail_::check_safe_pathname_(hardlink.c_str());
            if (!safeHl) {
                cleanup();
                return std::unexpected(ExtractError{
                    ExtractErrorKind::InvalidInputArchive,
                    std::move(safeHl).error()});
            }
            if (options.strip > 0) {
                auto kept = detail_::strip_components_(*safeHl, options.strip);
                if (!kept) {
                    cleanup();
                    return std::unexpected(ExtractError{
                        ExtractErrorKind::InvalidInputArchive,
                        std::format("strip = {}: the hard link {} names {}, which is dropped",
                                    options.strip, original, hardlink)});
                }
                *safeHl = std::move(*kept);
            }
            rebasedHl = (canonicalDest / *safeHl).lexically_normal().string();
            ::archive_entry_set_hardlink(entry, rebasedHl.c_str());
        }
        // A link entry that carries no data of its own is the file it names:
        // if no link can be made, a copy of that file is the same content.
        const bool dataless_link = !hardlink.empty() && ::archive_entry_size(entry) <= 0;

        // Harden permissions: strip setuid / setgid / world-writable bits
        // from every entry before it hits disk. Package payloads have no
        // business shipping setuid binaries — the few that legitimately need
        // it (e.g. bwrap) get it from an explicit install hook, not tarball
        // mode bits — and a setuid entry extracted under root/sudo would
        // silently become setuid-root. Remaining mode bits are still honored
        // (ARCHIVE_EXTRACT_PERM), so executables stay executable.
        {
            constexpr unsigned kStrip = 04000u | 02000u | 0002u;  // suid|sgid|o+w
            auto perm = static_cast<unsigned>(::archive_entry_perm(entry));
            // libarchive's set_perm takes its own mode type; the masked
            // unsigned converts implicitly (no platform/libarchive macro).
            ::archive_entry_set_perm(entry, perm & ~kStrip);
        }

        if (dataless_link && options.hardLinks == ExtractOptions::HardLinks::Copy) {
            if (auto copied = detail_::copy_linked_file_(rebasedHl, rebased, canonicalDest); !copied) {
                cleanup();
                return std::unexpected(std::move(copied).error());
            }
            continue;
        }

        if (dataless_link && ownLinkWalk) {
            const auto linked = detail_::link_file_(rebasedHl, rebased, canonicalDest);
            if (linked && !*linked) continue;
            if (!linked || !hard_link_refused(*linked)) {
                cleanup();
                return std::unexpected(!linked ? linked.error() : ExtractError{ExtractErrorKind::LocalWriteFailure,
                    std::format("cannot link {} to {}: {}", rebased, rebasedHl, linked->message())});
            }
            if (refusal.empty()) refusal = linked->message();
            if (auto copied = detail_::copy_linked_file_(rebasedHl, rebased, canonicalDest); !copied) {
                cleanup();
                return std::unexpected(std::move(copied).error());
            }
            ++copiedLinks;
            continue;
        }

        {
            const auto one = opening();
            r = ::archive_write_header(dst, entry);
        }
        if (r < ARCHIVE_OK) {
            // Write may complain on platform mismatch (e.g., trying to
            // chown on Windows) but still extract the file. Treat
            // non-fatal warnings as recoverable.
            //
            // A refused hard link (ARCHIVE_FAILED leaves the writer ready
            // for the next header) becomes a copy of the linked file. The
            // parent directories were made, under SECURE_SYMLINKS, before
            // the link was attempted.
            if (r == ARCHIVE_FAILED && dataless_link
                && hard_link_refused({::archive_errno(dst), std::generic_category()})) {
                if (refusal.empty())
                    refusal = std::error_code(::archive_errno(dst), std::generic_category()).message();
                if (auto copied = detail_::copy_linked_file_(rebasedHl, rebased, canonicalDest); !copied) {
                    cleanup();
                    return std::unexpected(std::move(copied).error());
                }
                ++copiedLinks;
                continue;
            }
            if (r < ARCHIVE_WARN) {
                auto err = detail_::write_failure_(dst, std::format("write_header({})", rebased));
                cleanup();
                return std::unexpected(std::move(err));
            }
        }

        if (::archive_entry_size(entry) > 0) {
            if (auto copied = detail_::copy_entry_data_(src, dst); !copied) {
                cleanup();
                return std::unexpected(std::move(copied).error());
            }
        }

        if (::archive_write_finish_entry(dst) < ARCHIVE_WARN) {
            auto err = detail_::write_failure_(dst, std::format("finish_entry({})", rebased));
            cleanup();
            return std::unexpected(std::move(err));
        }
        // Under an image's loader a mode word is not what the volume stores: libarchive's fchmod
        // is refused there, and "executable" is the one property it keeps (openkal fs), where it
        // keeps it. An executable entry is made so through the platform helper, which asks the
        // native entry on a volume that records no executable property.
        if (marksExecutable && entryType == AE_IFREG && hardlink.empty()
            && (static_cast<unsigned>(::archive_entry_perm(entry)) & 0111u) != 0) {
            if (!luban::platform::set_file_executable(rebased, true)) {
                cleanup();
                return std::unexpected(ExtractError{ExtractErrorKind::LocalWriteFailure,
                    std::format("{} could not be made executable", rebased)});
            }
        }
        if (entryType == AE_IFLNK)
            symlinks.push_back(entryPath);
        if (copyFileSymlinks && entryType == AE_IFREG && hardlink.empty())
            regularFiles.insert(entryPath);
    }

    cleanup();
    for (const auto& link : deferredFileLinks) {
        if (auto copied = detail_::copy_symbolic_file_(link, canonicalDest, regularFiles); !copied)
            return std::unexpected(std::move(copied).error());
    }
    detail_::settle_directory_links_(symlinks);
    if (!deferredFileLinks.empty() && options.onNote) {
        options.onNote(std::format(
            "the destination cannot create symbolic links. {} linked file(s) were copied instead",
            deferredFileLinks.size()));
    }
    if (copiedLinks > 0 && options.onNote) {
        options.onNote(std::format(
            "the filesystem refused hard links ({}); {} linked file(s) were copied instead",
            refusal, copiedLinks));
    }
    return canonicalDest;
}

std::expected<std::filesystem::path, std::string>
extract_archive(const std::filesystem::path& archive,
                const std::filesystem::path& destDir) {
    auto result = extract_archive_detailed(archive, destDir);
    if (!result) return std::unexpected(std::move(result).error().message);
    return *result;
}

}



