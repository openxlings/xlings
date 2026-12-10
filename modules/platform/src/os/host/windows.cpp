// xlings.platform:os on Windows: what the host door will answer (os.cppm), over Win32 and the C
// runtime. The manifest selects this unit for Windows.
module;

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <time.h>
#include <windows.h>
#include <shellapi.h>
#include <winioctl.h>

module xlings.platform;

import std;
import xlings.runtime.cancellation;

namespace xlings {

namespace platform_impl {

std::string user_ui_language() {
        wchar_t buf[LOCALE_NAME_MAX_LENGTH] {};
        const int n = ::GetUserDefaultLocaleName(buf, LOCALE_NAME_MAX_LENGTH);
        if (n <= 0) return {};
        // The tag is ASCII by definition, so a narrowing copy is exact and
        // avoids dragging a codepage conversion in for four characters.
        std::string out;
        out.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n && buf[i] != L'\0'; ++i) {
            out += static_cast<char>(buf[i] & 0x7F);
        }
        return out;
    }

void set_env_variable(const std::string& key, const std::string& value) {
        ::_putenv_s(key.c_str(), value.c_str());
    }

bool create_directory_link(const std::filesystem::path& link,
                                      const std::filesystem::path& target) {
        std::error_code ec;
        if (std::filesystem::is_symlink(link)) {
            std::filesystem::remove(link, ec);
        } else if (std::filesystem::exists(link)) {
            std::filesystem::remove_all(link, ec);
        }
        auto canonTarget = std::filesystem::canonical(target, ec);
        if (ec) canonTarget = target;
        std::string cmd = "cmd /c mklink /J \"" + link.string() +
                          "\" \"" + canonTarget.string() + "\" >nul 2>&1";
        return std::system(cmd.c_str()) == 0;
    }

void init_console_output() {
        ::SetConsoleOutputCP(CP_UTF8);
        ::SetConsoleCP(CP_UTF8);

        // stdout unbuffered, on Windows only.
        //
        // MSVC's CRT has no line buffering: `_IOLBF` is accepted and behaves
        // as `_IOFBF`, so stdout to a console accumulates in a 4 KB buffer
        // and flushes at whatever byte boundary fills it -- including the
        // middle of a line. stderr is unbuffered, so `log::warn` overtook
        // `log::info` written earlier, and a half-flushed stdout line was
        // completed after it. Both were part of the reported "换行很奇怪".
        //
        // On glibc stdout to a terminal is already line-buffered and the
        // ordering is correct, which is why this is not done there: it would
        // trade a fix for nothing against extra write syscalls.
        //
        // The output paths flush explicitly as well (see log.cpp); this is
        // the belt to that braces, and it also covers anything writing
        // through stdio that this repository does not own.
        ::setvbuf(stdout, nullptr, _IONBF, 0);

        // Both handles. Only stdout used to be switched into VT mode, but
        // `log::warn` and `log::error` write to stderr — so on a console
        // their SGR was emitted to a handle that does not interpret it, and
        // the user read the escape bytes instead of a colored `[warn]`.
        for (DWORD which : { STD_OUTPUT_HANDLE, STD_ERROR_HANDLE }) {
            HANDLE h = ::GetStdHandle(which);
            if (h == INVALID_HANDLE_VALUE) continue;
            DWORD mode = 0;
            if (::GetConsoleMode(h, &mode)) {
                mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
                ::SetConsoleMode(h, mode);
            }
        }
    }

std::optional<bool> query_terminal_is_light() {
        return std::nullopt;
    }

bool is_root() {
        return false;
    }

namespace {
// A path the wide API takes at any length.
std::wstring long_form_(const std::filesystem::path& p) {
        auto w = std::filesystem::absolute(p).lexically_normal().wstring();
        if (w.size() >= MAX_PATH - 12 && !w.starts_with(L"\\\\?\\")) {
            if (w.starts_with(L"\\\\")) w = L"\\\\?\\UNC\\" + w.substr(2);
            else w = L"\\\\?\\" + w;
        }
        return w;
    }
}  // namespace

// A junction (a mount-point reparse point): what a directory link is on
// Windows without the symlink privilege. The reparse data is the documented
// MountPointReparseBuffer layout, written by hand (it lives in ntifs.h).
bool create_dir_link(const std::filesystem::path& target, const std::filesystem::path& link, std::string& error) {
        std::error_code ec;
        std::filesystem::create_directory(link, ec);
        if (ec) { error = ec.message(); return false; }
        auto substitute = L"\\??\\" + std::filesystem::absolute(target).lexically_normal().wstring();
        auto print = std::filesystem::absolute(target).lexically_normal().wstring();
        while (substitute.size() > 7 && (substitute.back() == L'\\' || substitute.back() == L'/')) substitute.pop_back();
        while (print.size() > 3 && (print.back() == L'\\' || print.back() == L'/')) print.pop_back();
        const auto subBytes = static_cast<USHORT>(substitute.size() * sizeof(wchar_t));
        const auto printBytes = static_cast<USHORT>(print.size() * sizeof(wchar_t));
        const auto pathBytes = static_cast<USHORT>(subBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t));
        std::vector<unsigned char> buf(8 + 8 + pathBytes, 0);
        const auto put16 = [&](std::size_t at, USHORT v) { std::memcpy(buf.data() + at, &v, 2); };
        const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
        std::memcpy(buf.data(), &tag, 4);
        put16(4, static_cast<USHORT>(8 + pathBytes));                  // ReparseDataLength
        put16(8, 0);                                                    // SubstituteNameOffset
        put16(10, subBytes);                                            // SubstituteNameLength
        put16(12, static_cast<USHORT>(subBytes + sizeof(wchar_t)));     // PrintNameOffset
        put16(14, printBytes);                                          // PrintNameLength
        std::memcpy(buf.data() + 16, substitute.data(), subBytes);
        std::memcpy(buf.data() + 16 + subBytes + sizeof(wchar_t), print.data(), printBytes);
        const HANDLE h = ::CreateFileW(long_form_(link).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            error = std::format("cannot open {} ({})", link.string(), ::GetLastError());
            std::filesystem::remove(link, ec);
            return false;
        }
        DWORD bytes = 0;
        const BOOL ok = ::DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(), static_cast<DWORD>(buf.size()),
                                          nullptr, 0, &bytes, nullptr);
        const DWORD why = ::GetLastError();
        ::CloseHandle(h);
        if (!ok) {
            error = std::format("cannot make a junction at {} ({})", link.string(), why);
            std::filesystem::remove(link, ec);
            return false;
        }
        return true;
    }

std::optional<std::filesystem::path> dir_link_target(const std::filesystem::path& p) {
        const DWORD attributes = ::GetFileAttributesW(long_form_(p).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return std::nullopt;
        const HANDLE h = ::CreateFileW(long_form_(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                       nullptr);
        if (h == INVALID_HANDLE_VALUE) return std::nullopt;
        std::vector<unsigned char> buf(16 * 1024);
        DWORD bytes = 0;
        const BOOL ok = ::DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf.data(),
                                          static_cast<DWORD>(buf.size()), &bytes, nullptr);
        ::CloseHandle(h);
        if (!ok || bytes < 16) return std::nullopt;
        DWORD tag = 0;
        std::memcpy(&tag, buf.data(), 4);
        USHORT subOffset = 0, subLength = 0;
        std::memcpy(&subOffset, buf.data() + 8, 2);
        std::memcpy(&subLength, buf.data() + 10, 2);
        std::size_t pathStart = 16;
        if (tag == IO_REPARSE_TAG_SYMLINK) pathStart = 20;             // its Flags field
        else if (tag != IO_REPARSE_TAG_MOUNT_POINT) return std::nullopt;
        if (pathStart + subOffset + subLength > bytes) return std::nullopt;
        std::wstring name(subLength / sizeof(wchar_t), L'\0');
        std::memcpy(name.data(), buf.data() + pathStart + subOffset, subLength);
        if (name.starts_with(L"\\??\\")) name = name.substr(4);
        std::filesystem::path target(name);
        if (target.is_relative()) target = p.parent_path() / target;
        return target.lexically_normal();
    }

// Owners are POSIX: nothing to read or change here.
std::optional<unsigned int> owner_uid(const std::filesystem::path&) { return std::nullopt; }
bool chown_tree(const std::filesystem::path&, unsigned int, unsigned int) { return false; }

void lchown_path_(const std::filesystem::path&,
                             unsigned int, unsigned int) {
    }

std::string home_for_user_(const std::string&) {
        return {};
    }

bool atomic_replace_executable(const std::filesystem::path& src,
                                          const std::filesystem::path& dst) {
        namespace fs = std::filesystem;
        std::error_code ec;

        if (!fs::exists(src, ec) || ec) return false;

        fs::create_directories(dst.parent_path(), ec);
        ec.clear();

        // Easy case: dst doesn't exist yet — just copy.
        if (!fs::exists(dst, ec)) {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            return !ec;
        }
        ec.clear();

        auto old_path = dst;
        old_path += ".xlings.old";

        // Best-effort cleanup of a leftover .old (may fail if still locked).
        if (fs::exists(old_path, ec)) {
            ::DeleteFileW(old_path.wstring().c_str());
            ec.clear();
        }

        // Step 1: rename live binary out of the way (works even if running).
        if (!::MoveFileExW(dst.wstring().c_str(),
                           old_path.wstring().c_str(),
                           MOVEFILE_REPLACE_EXISTING)) {
            return false;
        }

        // Step 2: copy new binary into the now-free dst path.
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            // Try to restore old binary so we don't leave the user broken.
            ::MoveFileExW(old_path.wstring().c_str(),
                          dst.wstring().c_str(),
                          MOVEFILE_REPLACE_EXISTING);
            return false;
        }

        // Step 3: best-effort cleanup. If the .old file is still locked
        // (because the running process is mapping it), schedule for
        // deletion at next reboot.
        if (!::DeleteFileW(old_path.wstring().c_str())) {
            ::MoveFileExW(old_path.wstring().c_str(), nullptr,
                          MOVEFILE_DELAY_UNTIL_REBOOT);
        }

        return true;
    }

bool displace_locked_file(const std::filesystem::path& path) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(path, ec) && !fs::is_symlink(path, ec)) return true;
        ec.clear();

        fs::remove(path, ec);
        if (!ec && !fs::exists(path, ec)) return true;
        ec.clear();

        // Still there: it is open somewhere. Rename it aside. A distinct
        // suffix per attempt so a home that has been updated repeatedly, with
        // earlier casualties still mapped, does not collide with itself.
        for (int attempt = 0; attempt < 16; ++attempt) {
            auto aside = path;
            aside += attempt == 0
                ? std::string(".xlings.old")
                : ".xlings.old" + std::to_string(attempt);
            if (fs::exists(aside, ec)) {
                ec.clear();
                if (!::DeleteFileW(aside.wstring().c_str())) continue;
            }
            ec.clear();
            if (::MoveFileExW(path.wstring().c_str(), aside.wstring().c_str(),
                              MOVEFILE_REPLACE_EXISTING)) {
                // The displaced copy is still mapped by the running process,
                // so it cannot be deleted now. Let the OS drop it at reboot
                // rather than leaving it to accumulate forever.
                ::MoveFileExW(aside.wstring().c_str(), nullptr,
                              MOVEFILE_DELAY_UNTIL_REBOOT);
                return true;
            }
        }
        return false;
    }

std::optional<FileIdentity> file_identity(const std::filesystem::path& p) {
        // FILE_READ_ATTRIBUTES with every share mode: identity must be
        // observable for a file another process is running or writing.
        HANDLE h = ::CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE
                                     | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) return std::nullopt;
        BY_HANDLE_FILE_INFORMATION info {};
        const BOOL ok = ::GetFileInformationByHandle(h, &info);
        ::CloseHandle(h);
        if (!ok) return std::nullopt;
        return FileIdentity{
            .device = static_cast<std::uint64_t>(info.dwVolumeSerialNumber),
            .index  = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32)
                      | info.nFileIndexLow,
        };
    }

std::optional<int> handoff_exec(const std::filesystem::path& target,
                                int, char*[]) {
        // The command line is passed through as the OS gave it, not rebuilt
        // from argv: re-quoting is where arguments get mangled, and argv[0]
        // must stay the shim's own spelling for dispatch to see its name.
        std::wstring cmdline = ::GetCommandLineW();
        std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
        buf.push_back(L'\0');

        // Explicit standard handles, made inheritable: without
        // STARTF_USESTDHANDLES a redirected stdout (a pipe from CI or an
        // IDE) is not guaranteed to reach the child.
        STARTUPINFOW si {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput  = ::GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
        si.hStdError  = ::GetStdHandle(STD_ERROR_HANDLE);
        for (HANDLE h : {si.hStdInput, si.hStdOutput, si.hStdError}) {
            if (h != nullptr && h != INVALID_HANDLE_VALUE) {
                ::SetHandleInformation(h, HANDLE_FLAG_INHERIT,
                                       HANDLE_FLAG_INHERIT);
            }
        }

        ::SetEnvironmentVariableW(L"XLINGS_HANDOFF", L"1");
        PROCESS_INFORMATION pi {};
        if (!::CreateProcessW(target.c_str(), buf.data(), nullptr, nullptr,
                              TRUE, 0, nullptr, nullptr, &si, &pi)) {
            ::SetEnvironmentVariableW(L"XLINGS_HANDOFF", nullptr);
            return std::nullopt;
        }
        // The child shares this console and receives Ctrl+C itself; this
        // process only waits for it, so it must not die first and return the
        // shell a prompt while the tool is still running.
        ::SetConsoleCtrlHandler(nullptr, TRUE);
        ::CloseHandle(pi.hThread);
        ::WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1;
        ::GetExitCodeProcess(pi.hProcess, &code);
        ::CloseHandle(pi.hProcess);
        return static_cast<int>(code);
    }

bool atomic_swap_paths(const std::filesystem::path& a,
                                  const std::filesystem::path& b) {
        (void)a; (void)b;
        return false;
    }

}

}

// ── out-of-line class members ──────────────────────────────────

namespace xlings::platform_impl {

namespace {
// A HANDLE as FileLock keeps it (os.cppm: -1, INVALID_HANDLE_VALUE's value, when none).
std::intptr_t handle_of_(HANDLE h) { return reinterpret_cast<std::intptr_t>(h); }
}  // namespace

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

FileLock::~FileLock() { release(); }

bool FileLock::try_acquire(const std::filesystem::path& path, std::string& error) {
    release();
    error.clear();
    handle_ = handle_of_(::CreateFileW(path.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr));
    if (handle_ != -1) return true;
    const auto code = ::GetLastError();
    if (code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION)
        error = std::format("failed to lock {}: Windows error {}", path.string(), code);
    return false;
}

bool FileLock::acquire(const std::filesystem::path& path,
                     std::chrono::milliseconds timeout,
                     const std::function<bool()>& cancelled,
                     std::string& error,
                     const std::function<void(std::chrono::milliseconds)>& onWait) {
    release();
    const auto started = std::chrono::steady_clock::now();
    const bool bounded = timeout.count() > 0;
    const auto deadline = started + timeout;
    bool announced = false;
    auto lastSpoke = started;
    while (true) {
        handle_ = handle_of_(::CreateFileW(
            path.wstring().c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr));
        if (handle_ != -1) return true;
        auto code = ::GetLastError();
        if (code != ERROR_SHARING_VIOLATION
            && code != ERROR_LOCK_VIOLATION) {
            error = std::format(
                "failed to lock {}: Windows error {}",
                path.string(), code);
            return false;
        }
        if (cancelled && cancelled()) {
            error = "cancelled while waiting for cache lock";
            return false;
        }
        if (bounded && std::chrono::steady_clock::now() >= deadline) {
            error = std::format("timed out waiting for cache lock {}",
                                path.string());
            return false;
        }
        if (onWait) {
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - started);
            // First tick immediately; see the note on the declaration.
            if (!announced || now - lastSpoke >= std::chrono::seconds{1}) {
                announced = true;
                lastSpoke = now;
                onWait(elapsed);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
}

void FileLock::release() {
    if (handle_ == -1) return;
    ::CloseHandle(reinterpret_cast<HANDLE>(handle_));
    handle_ = -1;
}

} // namespace xlings::platform_impl

// ── xlings.platform: what platform.cpp asks of the system (descriptors, programs, files, time) ──

namespace xlings::platform {

namespace {

// FILE_RENAME_INFO as SetFileInformationByHandle reads it for
// FileRenameInfoEx (winbase.h for _WIN32_WINNT >= WIN10_RS1; ntifs.h
// FILE_RENAME_INFORMATION): a DWORD of flags in a union with the BOOLEAN
// ReplaceIfExists, then RootDirectory, FileNameLength in bytes without a
// terminator, and the name. Spelled here because the toolchain's headers
// default to an older _WIN32_WINNT and then declare neither the union nor
// the flags; the layout is the same either way (HANDLE alignment pads the
// BOOLEAN to the DWORD's size).
struct RenameInfoEx {
    DWORD flags;
    HANDLE root_directory;
    DWORD file_name_length;
    WCHAR file_name[1];
};
// FILE_INFO_BY_HANDLE_CLASS: FileRenameInfoEx is the 23rd enumerator (22),
// after FileDispositionInfoEx (21) -- minwinbase.h.
constexpr auto kFileRenameInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(22);
constexpr DWORD kRenameReplaceIfExists = 0x00000001;   // FILE_RENAME_FLAG_REPLACE_IF_EXISTS
constexpr DWORD kRenamePosixSemantics = 0x00000002;    // FILE_RENAME_FLAG_POSIX_SEMANTICS

// One rename of `from` over `to` with POSIX semantics: the name is replaced
// even while other handles (opened with FILE_SHARE_DELETE) hold the old file,
// and they keep reading the old content. nullopt when this system or file
// system does not offer it (before Windows 10 1709: ERROR_INVALID_PARAMETER;
// FAT, some network shares: ERROR_NOT_SUPPORTED, ERROR_INVALID_FUNCTION), so
// the caller falls back to MoveFileExW; otherwise ERROR_SUCCESS or the error.
std::optional<DWORD> posix_rename_(const std::filesystem::path& from, const std::filesystem::path& to) {
    HANDLE h = ::CreateFileW(from.c_str(), DELETE | SYNCHRONIZE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    const auto name = std::filesystem::absolute(to).wstring();
    const auto nameBytes = name.size() * sizeof(WCHAR);
    std::vector<std::byte> buffer(sizeof(RenameInfoEx) + nameBytes);
    auto* info = reinterpret_cast<RenameInfoEx*>(buffer.data());
    info->flags = kRenameReplaceIfExists | kRenamePosixSemantics;
    info->root_directory = nullptr;
    info->file_name_length = static_cast<DWORD>(nameBytes);
    std::memcpy(info->file_name, name.c_str(), nameBytes + sizeof(WCHAR));
    const BOOL ok = ::SetFileInformationByHandle(h, kFileRenameInfoEx, info, static_cast<DWORD>(buffer.size()));
    const DWORD err = ok ? ERROR_SUCCESS : ::GetLastError();
    ::CloseHandle(h);
    if (err == ERROR_INVALID_PARAMETER || err == ERROR_NOT_SUPPORTED || err == ERROR_INVALID_FUNCTION
        || err == ERROR_CALL_NOT_IMPLEMENTED)
        return std::nullopt;
    return err;
}

DWORD replace_once_(const std::filesystem::path& from, const std::filesystem::path& to) {
    if (auto done = posix_rename_(from, to)) return *done;
    if (::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return ERROR_SUCCESS;
    return ::GetLastError();
}

// Replace `to` with `from` (#715). Another process holding `to` open without
// FILE_SHARE_DELETE -- a reader through std::ifstream or _wfopen, an
// antivirus scan, the search indexer -- makes the replacement fail with a
// sharing violation or access denied for as long as it holds it, usually
// milliseconds. That is retried for a bounded time; a target that cannot be
// replaced however long one waits (a directory, a read-only file) is not.
DWORD windows_replace_(const std::filesystem::path& from, const std::filesystem::path& to) {
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + seconds(2);
    auto pause = milliseconds(1);
    for (;;) {
        const DWORD err = replace_once_(from, to);
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) return err;
        const DWORD attributes = ::GetFileAttributesW(to.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES
            && (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) != 0)
            return err;
        if (steady_clock::now() + pause > deadline) return err;
        std::this_thread::sleep_for(pause);
        pause = std::min(pause * 2, milliseconds(20));
    }
}

}  // namespace

bool is_quota_exceeded(std::error_code ec) {
    (void)ec;
    return false;
}

int dup_stdout_fd() {
        return ::_dup(1);
    }

bool write_fd(int fd, std::string_view data) {
        if (fd < 0) return false;
        const char* p = data.data();
        std::size_t remaining = data.size();
        while (remaining > 0) {
            unsigned int chunk = static_cast<unsigned int>(
                std::min<std::size_t>(remaining, 1u << 20));
            int n = ::_write(fd, p, chunk);
            if (n <= 0) return false;
            p += n;
            remaining -= static_cast<std::size_t>(n);
        }
        return true;
    }

void close_fd(int fd) {
        if (fd < 0) return;
        ::_close(fd);
    }

void divert_stderr_lines(std::function<bool(std::string_view)> divert, std::function<void(std::string_view)> sink) {
        (void)divert;
        (void)sink;
    }

StdoutCapture::StdoutCapture(std::function<void(std::string_view)> onLine) {
        std::fflush(stdout);
        savedFd_ = dup_stdout_fd();
        if (savedFd_ < 0) return;  // best-effort: leave fd 1 untouched

        int fds[2];
        if (::_pipe(fds, 1u << 16, _O_BINARY) != 0) {
            close_fd(savedFd_);
            savedFd_ = -1;
            return;
        }
        if (::_dup2(fds[1], 1) != 0) {
            ::_close(fds[0]);
            ::_close(fds[1]);
            close_fd(savedFd_);
            savedFd_ = -1;
            return;
        }
        ::_close(fds[1]);
        pipeRead_ = fds[0];

        // EOF on pipeRead_ (a zero-length read) is the signal that fd 1 was
        // handed back to the real terminal in the destructor -- that closes
        // the pipe's last write-end reference, which is what unblocks this
        // read() without any cooperative cancellation.
        reader_ = std::thread([this, onLine = std::move(onLine)]() {
            std::string buf;
            char chunk[4096];
            for (;;) {
                int n = ::_read(pipeRead_, chunk, sizeof(chunk));
                if (n <= 0) break;
                for (int i = 0; i < n; ++i) {
                    char c = chunk[i];
                    if (c == '\n' || c == '\r') {
                        if (!buf.empty()) { onLine(buf); buf.clear(); }
                    } else {
                        buf.push_back(c);
                    }
                }
            }
            if (!buf.empty()) onLine(buf);
        });
    }

StdoutCapture::~StdoutCapture() {
        if (savedFd_ < 0) return;
        std::fflush(stdout);
        ::_dup2(savedFd_, 1);
        close_fd(savedFd_);
        if (reader_.joinable()) reader_.join();
        if (pipeRead_ >= 0) close_fd(pipeRead_);
    }

// Windows has no exec: `subos use` runs the shell as a child (run_shell_command).
int exec_replace_interactive_shell() { return 127; }

int run_shell_command(std::string_view command, bool interactive) {
        std::cout.flush();
        std::cerr.flush();
        for (const auto& shell : shell_candidates()) {
            auto argv = shell_command_argv(shell, command, interactive);
            std::string commandLine;
            if (shell.find("cmd") != std::string::npos && !interactive) {
                // cmd.exe does not use CRT backslash escaping for the source
                // following /c. /s deliberately strips this one outer quote
                // pair and leaves quotes/metacharacters inside the command to
                // cmd's own grammar.
                commandLine = shell_quote(shell)
                    + " /d /s /c \"" + std::string(command) + "\"";
            } else {
                for (const auto& arg : argv) {
                    if (!commandLine.empty()) commandLine += ' ';
                    commandLine += shell_quote(arg);
                }
            }
            STARTUPINFOA startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            if (!::CreateProcessA(nullptr, commandLine.data(), nullptr, nullptr,
                                  TRUE, 0, nullptr, nullptr,
                                  &startup, &process)) {
                continue;
            }
            ::WaitForSingleObject(process.hProcess, INFINITE);
            DWORD exitCode = 127;
            ::GetExitCodeProcess(process.hProcess, &exitCode);
            ::CloseHandle(process.hThread);
            ::CloseHandle(process.hProcess);
            return static_cast<int>(exitCode);
        }
        return 127;
    }

bool is_elevated() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool ok = ::GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    ::CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

int run_elevated(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    if (is_elevated()) return run_argv(argv);
    std::wstring parameters;
    for (std::size_t i = 1; i < argv.size(); ++i) {
        if (!parameters.empty()) parameters += L' ';
        parameters += std::filesystem::path(shell_quote(argv[i])).wstring();
    }
    const auto file = std::filesystem::path(argv[0]).wstring();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    if (!::ShellExecuteExW(&info) || !info.hProcess) {
        auto err = ::GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? 127 : 126;
    }
    ::WaitForSingleObject(info.hProcess, INFINITE);
    DWORD exitCode = 126;
    ::GetExitCodeProcess(info.hProcess, &exitCode);
    ::CloseHandle(info.hProcess);
    return static_cast<int>(exitCode);
}

int run_argv(const std::vector<std::string>& argv) {
        if (argv.empty()) return 127;
        std::cout.flush();
        std::cerr.flush();
        // The program is created directly: its argv reaches it as given, by
        // the rules it splits its command line with. Through cmd.exe (as
        // std::system did for shims) `&` ran the rest as a command and `%`,
        // `^` and `"` were rewritten. Only a command script needs cmd.exe,
        // and gets what it can receive intact or nothing.
        const auto wide = [](std::string_view s) {
            std::wstring w;
            if (s.empty()) return w;
            const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            w.resize(static_cast<std::size_t>(n));
            ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
            return w;
        };
        std::wstring application;
        std::wstring commandLine;
        if (is_command_script(argv.front())) {
            if (!command_script_problem(argv).empty()) return 126;
            std::error_code ec;
            if (!std::filesystem::exists(std::filesystem::path(wide(argv.front())), ec)) return 127;
            std::array<wchar_t, MAX_PATH> systemDir{};
            const UINT n = ::GetSystemDirectoryW(systemDir.data(), static_cast<UINT>(systemDir.size()));
            if (n == 0 || n >= systemDir.size()) return 126;
            application = std::wstring(systemDir.data(), n) + L"\\cmd.exe";
            commandLine = L"cmd.exe " + wide(windows_script_command_line(argv));
        } else {
            commandLine = wide(windows_command_line(argv));
            // A path names the file to run, so nothing is searched for (and
            // `/` separators are accepted); a bare name is searched as before.
            if (const std::filesystem::path program(wide(argv.front())); program.is_absolute())
                application = std::filesystem::path(program).make_preferred().wstring();
        }
        // This process's standard handles, explicitly and inheritable (as
        // handoff_exec does): a redirected stdout -- a pipe from CI or a
        // caller capturing the output -- is otherwise not guaranteed to reach
        // the child.
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
        for (HANDLE h : {startup.hStdInput, startup.hStdOutput, startup.hStdError})
            if (h != nullptr && h != INVALID_HANDLE_VALUE)
                ::SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        PROCESS_INFORMATION process{};
        if (!::CreateProcessW(application.empty() ? nullptr : application.c_str(), commandLine.data(),
                              nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
            auto err = ::GetLastError();
            return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? 127 : 126;
        }
        ::WaitForSingleObject(process.hProcess, INFINITE);
        DWORD exitCode = 127;
        ::GetExitCodeProcess(process.hProcess, &exitCode);
        ::CloseHandle(process.hThread);
        ::CloseHandle(process.hProcess);
        return static_cast<int>(exitCode);
    }

std::expected<std::string, std::error_code> read_file(const std::filesystem::path& path, std::size_t limit) {
    // Every share mode: a writer replacing the file (write_file_atomic) or
    // deleting it is never refused because this reader has it open (#715).
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const auto err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
        return std::unexpected(std::error_code(static_cast<int>(err), std::system_category()));
    }
    std::string content;
    std::array<char, 65536> buffer{};
    for (;;) {
        const auto want = static_cast<DWORD>(std::min<std::size_t>(buffer.size(), limit - content.size()));
        if (want == 0) break;
        DWORD got = 0;
        if (!::ReadFile(h, buffer.data(), want, &got, nullptr)) {
            const auto err = ::GetLastError();
            ::CloseHandle(h);
            return std::unexpected(std::error_code(static_cast<int>(err), std::system_category()));
        }
        if (got == 0) break;
        content.append(buffer.data(), got);
    }
    ::CloseHandle(h);
    return content;
}

bool sync_file(const std::filesystem::path& path) {
    const int fd = ::_wopen(path.wstring().c_str(), _O_RDWR | _O_BINARY);
    if (fd < 0) return false;
    const bool ok = ::_commit(fd) == 0;
    ::_close(fd);
    return ok;
}

void sync_directory(const std::filesystem::path& dir) {
    (void)dir;  // no directory-handle fsync equivalent on Windows
}

std::tm local_time(std::time_t t) {
    std::tm tm{};
    ::localtime_s(&tm, &t);
    return tm;
}

std::optional<ChangeStamp> change_stamp(const std::filesystem::path& path) {
    (void)path;
    return std::nullopt;
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

int system_status_code(int raw) { return raw; }

std::FILE* create_new_file(const std::filesystem::path& path, bool& taken) {
    taken = false;
    const int fd = ::_wopen(path.wstring().c_str(),
        _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
    if (fd < 0) {
        taken = errno == EEXIST;
        return nullptr;
    }
    std::FILE* fp = ::_fdopen(fd, "wb");
    if (!fp) {
        ::_close(fd);
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    return fp;
}

bool flush_to_disk(std::FILE* fp) { return ::_commit(::_fileno(fp)) == 0; }

std::error_code replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    if (const DWORD err = xlings::platform::windows_replace_(from, to); err != ERROR_SUCCESS)
        return std::error_code(static_cast<int>(err), std::system_category());
    return {};
}

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::expected<bool, std::string> read_only_mount(const std::filesystem::path& path) {
    return std::unexpected(path.string() + ": read-only namespace mount proof is unavailable on Windows");
}

}  // namespace xlings::platform

namespace xlings::platform_impl {

// No block sharing through a plain call here (ReFS block cloning is an ioctl on open handles).
bool clone_file(const std::filesystem::path&, const std::filesystem::path&) { return false; }

}  // namespace xlings::platform_impl

namespace xlings::platform {

std::optional<FileOwnership> file_ownership(const std::filesystem::path&) { return std::nullopt; }
std::string kernel_release() { return {}; }

}  // namespace xlings::platform

namespace xlings::platform_impl {

std::vector<std::string> live_environment() {
    std::vector<std::string> out;
    wchar_t* block = ::GetEnvironmentStringsW();
    for (const wchar_t* p = block; p && *p; p += std::wcslen(p) + 1) {
        const std::wstring_view w(p);
        const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string entry(static_cast<std::size_t>(n), '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), entry.data(), n, nullptr, nullptr);
        out.push_back(std::move(entry));
    }
    if (block) ::FreeEnvironmentStringsW(block);
    return out;
}

}  // namespace xlings::platform_impl
