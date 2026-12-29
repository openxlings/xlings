export module xlings.core.xim.extract;

import std;
export import luban.archive;

export namespace xlings::xim {

// Held while an entry of an archive is opened, and by whoever makes a file or a directory beside an extraction. The
// mask of the files a process makes, and the directory it is in, are the process's and not a thread's, and libarchive's
// writer sets both for a moment at each entry: two extractions at once would leave the mask at nothing, and look for
// their files in each other's directories.
[[nodiscard]] std::unique_lock<std::mutex> opening();

// Why an extraction failed. A local write failure is classified by its
// errno: "the disk is full" and "this directory is not writable" ask the
// user for different things, and every other write failure (an I/O error,
// a name the filesystem cannot hold) asks for neither.
enum class ExtractErrorKind {
    InvalidInputArchive,
    LocalWriteFailure,   // a write failed for a reason other than the two below
    NoSpace,             // ENOSPC, EDQUOT
    PermissionDenied,    // EACCES, EPERM, EROFS
    Internal,
};

struct ExtractError {
    ExtractErrorKind kind { ExtractErrorKind::Internal };
    std::string message;
};

// How far an extraction has read into its archive, in bytes of the archive
// file (compressed): what a progress line can honestly show without a first
// pass over the archive to count its entries.
struct ExtractProgress {
    std::uint64_t consumed { 0 };
    std::uint64_t total { 0 };
};

// What a file system can hold of a package's names.
struct FsHolds {
    bool symlinks { true };
    bool caseNames { true };   // two names that differ in case only are two files
};

struct ExtractOptions {
    // How a hard-link entry is materialised.
    //   Auto  link it; where the filesystem refuses links (Android's app
    //         sandbox, FAT and exFAT, a link count at its limit), copy the
    //         file it links to instead, with its permissions and times.
    //   Copy  always copy -- what Auto falls back to.
    enum class HardLinks { Auto, Copy };
    HardLinks hardLinks { HardLinks::Auto };
    // Who sees to it that no directory above a member is a link. Auto: libarchive, whose writer
    // looks each name of a member's path up in turn -- except where the destination begins with a
    // volume (Windows, native or an image): an image's first name would be `C:`, which that system
    // cannot hold, and the writer for Windows writes through a link whatever the flag says. There
    // the walk down from the destination is xlings'. Own asks for it anywhere.
    enum class LinkWalk { Auto, Own };
    LinkWalk linkWalk { LinkWalk::Auto };
    // Package installation may copy regular-file targets when the destination
    // cannot create symbolic links. General extraction preserves links.
    bool copyFileSymlinksWhenUnavailable { false };
    // The files as they are, or nothing (packages of another system, design 2026-12-25 §12.2): a symbolic link
    // the destination cannot hold, and two names that differ in case only on a file system that does not tell
    // them apart, are refused.
    bool faithful { false };
    // What the destination holds, for `faithful`; unset: asked of it.
    std::optional<FsHolds> holds;
    // Called each time the consumed share of the archive crosses another
    // whole percent; at most 101 calls per archive.
    std::function<void(const ExtractProgress&)> onProgress;
    // Reports each kind of link that had to be copied and how many were copied.
    std::function<void(std::string_view)> onNote;
    // Components dropped from the front of every member's path (an entry's
    // `strip`, design 2026-11-27 §9.7), and from a hard link's target. A
    // directory that is wholly dropped is where the kept members were; any
    // other member with no more than `strip` components is an error that
    // names it, and so is a member that does not begin with the components
    // the others do (several top-level directories would be merged into
    // one) -- the archive is not laid out as the recipe says, and nothing is
    // dropped without a word.
    int strip { 0 };
};

std::expected<std::filesystem::path, ExtractError>
extract_archive_detailed(const std::filesystem::path& archive,
                         const std::filesystem::path& destDir,
                         const ExtractOptions& options = {});

// The class of a failed local write, from its error code (exported for the
// installer's wire mapping and for tests).
ExtractErrorKind write_failure_kind(std::error_code ec);

// Whether a failed hard-link creation is the filesystem refusing links, so
// that a copy can stand in for the link.
bool hard_link_refused(std::error_code ec);

// In-process archive extraction backed by libarchive.
//
// Replaces the previous popen("tar xf …") path that suffered from a
// classic fork-after-thread libc-lock deadlock when xlings's worker
// threads (download / TUI) coexisted with the popen call: the forked
// shell could deadlock holding a libc mutex inherited from another
// thread, never reach exec("tar"), and leave the parent stuck in
// fgets() forever. Doing the work in-process avoids any fork.
//
// Supports every format/filter combo libarchive enables by default
// (gzip / xz / bzip2 / zstd / lz4 + tar / zip / cpio / iso), so it
// covers all of xim-pkgindex's current archive types and a few extras.
//
// Returns the destination directory on success.
std::expected<std::filesystem::path, std::string>
extract_archive(const std::filesystem::path& archive,
                const std::filesystem::path& destDir);

// Archives written in process are base's (luban.archive): the names xim's callers use.
using luban::archive::ArchiveOwner;
using luban::archive::ArchiveFormat;
using luban::archive::ArchiveOptions;
using luban::archive::TarEntry;
using luban::archive::write_tar_gz;
using luban::archive::write_archive;
using luban::archive::write_tar_gz_entries;

} // namespace xlings::xim
