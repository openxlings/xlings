// xlings.platform:process on Windows: no POSIX process model (the manifest selects this unit).
module;

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <io.h>
#include <windows.h>

module xlings.platform;

import std;
import mcpplibs.os;

namespace xlings::platform {

namespace sig {
extern const int interrupt = 2, quit = 3, terminate = 15, hangup = 1, pipe = 13, kill = 9, child = 17, user2 = 12;
}  // namespace sig

int exit_code(const ExitStatus& s) {
    return s.exited ? s.code : 128 + s.signal;
}

int last_error() { return errno; }
std::string error_text(int error) { return std::strerror(error); }
bool is_not_found(int error) { return error == ENOENT; }
bool is_not_executable(int error) { return error == EACCES || error == ENOEXEC || error == EISDIR; }

void close_fds(std::vector<int>& fds) {
    for (int fd : fds) close_fd(fd);
    fds.clear();
}

bool send_signal(int, int) { return false; }
bool send_signal_group(int, int) { return false; }
int route_signals(std::initializer_list<int>, std::initializer_list<int>) { return -1; }
std::vector<int> pending_signals() { return {}; }
void ignore_signals(std::initializer_list<int>) {}
void reset_signals() {}
int fork_process() { return -1; }
void exit_now(int code) { std::_Exit(code); }
int exec_program(const std::vector<std::string>&, const std::map<std::string, std::string>&) { return ENOSYS; }
int exec_path(const std::vector<std::string>&, const std::map<std::string, std::string>&) { return ENOSYS; }
std::optional<ExitStatus> wait_process(int, bool) { return std::nullopt; }
std::optional<std::pair<int, ExitStatus>> reap_child() { return std::nullopt; }
bool new_session() { return false; }
bool become_user(unsigned, unsigned) { return false; }
bool give_to(const std::filesystem::path&, unsigned, unsigned) { return false; }
bool take_controlling_terminal() { return false; }
void redirect_stdio(std::span<const int>) {}
namespace {
// The Windows process scope (design part 3 §6.3): the program and everything
// it starts in one Job Object that dies with this process (kill-on-close) and
// is ended whole when it runs past `limit` (124).
int run_line_with_timeout_(std::wstring line, std::chrono::milliseconds limit) {
    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (!job) return 126;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr,
                          &startup, &process)) {
        const auto err = ::GetLastError();
        ::CloseHandle(job);
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? 127 : 126;
    }
    ::AssignProcessToJobObject(job, process.hProcess);
    ::ResumeThread(process.hThread);
    ::CloseHandle(process.hThread);
    const auto ms = limit.count();
    const DWORD wait = ms <= 0 || ms >= static_cast<long long>(INFINITE) ? INFINITE : static_cast<DWORD>(ms);
    int rc = 124;
    if (::WaitForSingleObject(process.hProcess, wait) == WAIT_OBJECT_0) {
        DWORD code = 126;
        ::GetExitCodeProcess(process.hProcess, &code);
        rc = static_cast<int>(code);
    } else {
        ::TerminateJobObject(job, 124);
        ::WaitForSingleObject(process.hProcess, 5000);
    }
    ::CloseHandle(process.hProcess);
    ::CloseHandle(job);   // kill-on-close: nothing it started outlives it
    return rc;
}
}  // namespace

// With a limit, the shell std::system starts (cmd.exe), in the process scope
// that ends it and everything it started past the limit (124) -- as the POSIX
// version ends its session. Without one, std::system.
int run_shell_unattended(const std::string& command, std::optional<std::chrono::milliseconds> limit) {
    if (!limit) return std::system(command.c_str());
    // /s: the line after /c, less its outer quotes, is the command as written.
    return run_line_with_timeout_(L"cmd.exe /d /s /c \"" + std::filesystem::path(command).wstring() + L"\"",
                                  *limit);
}
int run_argv_with_timeout(const std::vector<std::string>& argv, std::chrono::milliseconds limit) {
    if (argv.empty()) return 127;
    std::wstring line;
    for (const auto& a : argv) {
        if (!line.empty()) line += L' ';
        const auto w = std::filesystem::path(a).wstring();
        const bool quote = w.empty() || w.find_first_of(L" \t\"") != std::wstring::npos;
        if (!quote) { line += w; continue; }
        line += L'"';
        std::size_t slashes = 0;
        for (wchar_t c : w) {
            if (c == L'\\') { ++slashes; continue; }
            if (c == L'"') line.append(slashes * 2 + 1, L'\\');
            else line.append(slashes, L'\\');
            slashes = 0;
            line += c;
        }
        line.append(slashes * 2, L'\\');
        line += L'"';
    }
    return run_line_with_timeout_(std::move(line), limit);
}
UserIds user_ids() { return {}; }
bool stdout_is_terminal() { return ::_isatty(1) != 0; }
bool in_terminal_foreground() { return true; }
std::map<std::string, std::string> environment() {
    std::map<std::string, std::string> env;
    wchar_t* block = ::GetEnvironmentStringsW();
    auto utf8 = [](std::wstring_view w) {
        if (w.empty()) return std::string{};
        const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                            nullptr, 0, nullptr, nullptr);
        std::string out(static_cast<std::size_t>(n), '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n,
                              nullptr, nullptr);
        return out;
    };
    for (const wchar_t* p = block; p && *p; p += std::wcslen(p) + 1) {
        std::wstring_view kv(p);
        const auto eq = kv.find(L'=', 1);   // "=C:=C:\" entries start with '='
        if (eq == std::wstring_view::npos) continue;
        env[utf8(kv.substr(0, eq))] = utf8(kv.substr(eq + 1));
    }
    if (block) ::FreeEnvironmentStringsW(block);
    return env;
}
void unset_env_variable(const std::string& name) { set_env_variable(name, ""); }
bool set_inheritable(int, bool) { return false; }
std::optional<std::array<int, 2>> make_pipe(bool) { return std::nullopt; }
std::optional<std::array<int, 2>> make_socket_pair() { return std::nullopt; }
bool read_exact(int, void*, std::size_t) { return false; }
std::optional<std::array<int, 2>> open_pty(int) { return std::nullopt; }
bool copy_window_size(int, int) { return false; }
std::optional<std::string> make_terminal_raw(int) { return std::nullopt; }
std::optional<std::string> terminal_state(int) { return std::nullopt; }
bool is_terminal(int) { return false; }
void restore_terminal(int, const std::string&) {}
void relay_terminal(int, int, int) {}
int open_null() { return -1; }
int open_for_append(const std::filesystem::path&) { return -1; }
int open_for_read(const std::filesystem::path&) { return -1; }
int poll_fds(std::span<PollFd>, int) { return 0; }
int unix_listen(const std::filesystem::path&) { return -1; }
int unix_connect(const std::filesystem::path&) { return -1; }
int unix_connect_stream(const std::filesystem::path&) { return -1; }
int unix_listen_stream(const std::filesystem::path&) { return -1; }
std::optional<std::size_t> read_some(int, std::span<char>) { return std::nullopt; }
bool write_all(int, std::string_view) { return false; }
int open_device(const std::filesystem::path&) { return -1; }
bool make_fifo(const std::filesystem::path&, unsigned) { return false; }
std::optional<std::pair<unsigned short, unsigned short>> terminal_size(int fd) {
    // The console behind the C descriptor (1 = stdout): its visible window,
    // not the scroll-back buffer.
    const auto h = reinterpret_cast<HANDLE>(::_get_osfhandle(fd));
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (h == INVALID_HANDLE_VALUE || !::GetConsoleScreenBufferInfo(h, &info)) return std::nullopt;
    return std::pair<unsigned short, unsigned short>{
        static_cast<unsigned short>(info.srWindow.Bottom - info.srWindow.Top + 1),
        static_cast<unsigned short>(info.srWindow.Right - info.srWindow.Left + 1)};
}
bool set_terminal_size(int, unsigned short, unsigned short) { return false; }
bool process_alive(int) { return false; }
bool can_list_processes() { return false; }
std::vector<OwnProcess> own_processes() { return {}; }
int current_pid() { return static_cast<int>(::GetCurrentProcessId()); }
// `argv` with no console and no tie to this process (design 2026-10-19 §3.7:
// the Luban OS tray, started by a window): standard input the null device,
// output and errors appended to `log`. Out of this process's job when that is
// allowed, so it outlives it.
std::optional<int> spawn_detached(const std::vector<std::string>& argv, const std::filesystem::path& log) {
    if (argv.empty()) return std::nullopt;
    std::wstring line;
    for (const auto& a : argv) {
        if (!line.empty()) line += L' ';
        const auto w = std::filesystem::path(a).wstring();
        const bool quote = w.empty() || w.find_first_of(L" \t\"") != std::wstring::npos;
        if (!quote) { line += w; continue; }
        line += L'"';
        std::size_t slashes = 0;
        for (wchar_t c : w) {
            if (c == L'\\') { ++slashes; continue; }
            if (c == L'"') line.append(slashes * 2 + 1, L'\\');
            else line.append(slashes, L'\\');
            slashes = 0;
            line += c;
        }
        line.append(slashes * 2, L'\\');
        line += L'"';
    }
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE out = INVALID_HANDLE_VALUE;
    if (!log.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(log.parent_path(), ec);
        out = ::CreateFileW(log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    HANDLE in = ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = in;
    startup.hStdOutput = out;
    startup.hStdError = out;
    PROCESS_INFORMATION process{};
    const DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
    BOOL ok = ::CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr,
                               &startup, &process);
    if (!ok) ok = ::CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, flags, nullptr, nullptr, &startup, &process);
    if (in != INVALID_HANDLE_VALUE) ::CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) ::CloseHandle(out);
    if (!ok) return std::nullopt;
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return static_cast<int>(process.dwProcessId);
}
int unix_accept(int) { return -1; }
std::optional<std::array<int, 2>> unix_pair() { return std::nullopt; }
std::optional<std::array<int, 2>> unix_stream_pair() { return std::nullopt; }
bool send_message(int, std::string_view, std::span<const int>) { return false; }
std::optional<Message> receive_message(int, std::size_t) { return std::nullopt; }
std::optional<SharedMemory> create_shared_memory(std::size_t) { return std::nullopt; }
std::optional<SharedMemory> map_shared_file(const std::filesystem::path&, std::size_t) { return std::nullopt; }
void release_shared_memory(SharedMemory& m) { m = SharedMemory{}; }

}  // namespace xlings::platform
