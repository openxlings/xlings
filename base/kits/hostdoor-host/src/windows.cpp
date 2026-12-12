// The host door's answers on Windows: owners are not numbers here, the user database answers
// the user's own profile, and administrator rights are asked through UAC.
module;

#include <windows.h>
#include <shellapi.h>

module luban.hostdoor.host;

import std;
import mcpplibs.os;

namespace os = mcpplibs::os;

namespace luban::hostdoor::host::system {

namespace {

bool elevated() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool ok = ::GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    ::CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

// One argument as the program's own split reads it back (CommandLineToArgvW's rule).
std::wstring quoted(const std::string& arg) {
    const auto w = std::filesystem::path(arg).wstring();
    if (!w.empty() && w.find_first_of(L" \t\n\v\"") == std::wstring::npos) return w;
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (wchar_t c : w) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') out.append(slashes * 2 + 1, L'\\');
        else out.append(slashes, L'\\');
        slashes = 0;
        out.push_back(c);
    }
    out.append(slashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

int run(const std::vector<std::string>& argv) {
    os::process::spawn_options o;
    o.program = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = o.out = o.err = os::process::stdio::inherit;
    auto child = os::process::process::spawn(o);
    if (!child) return child.error().code == os::errc::not_found ? 127 : 126;
    auto status = child->wait();
    return status ? status->shell_code() : 126;
}

}  // namespace

Who who() {
    Who w;
    w.admin = elevated();
    wchar_t name[256];
    DWORD size = 256;
    if (::GetUserNameW(name, &size) && size > 0) w.user = std::filesystem::path(std::wstring(name, size - 1)).string();
    if (auto home = os::dirs::home(); home) w.home = *home;
    return w;
}

std::filesystem::path home_of(std::string_view user) {
    if (user == who().user) return who().home;
    return {};
}

std::optional<std::uint32_t> owner(const std::filesystem::path&) { return std::nullopt; }

std::optional<std::string> own(const std::filesystem::path&, std::uint32_t, std::uint32_t, bool) {
    return std::string("owners are not numbers on Windows");
}

bool writable(const std::filesystem::path& p) { return os::fs::writable(p); }

bool rights_without_question() { return elevated(); }

int run_with_rights(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    if (elevated()) return run(argv);
    std::wstring parameters;
    for (std::size_t i = 1; i < argv.size(); ++i) {
        if (!parameters.empty()) parameters += L' ';
        parameters += quoted(argv[i]);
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
        const auto err = ::GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? 127 : 126;
    }
    ::WaitForSingleObject(info.hProcess, INFINITE);
    DWORD exitCode = 126;
    ::GetExitCodeProcess(info.hProcess, &exitCode);
    ::CloseHandle(info.hProcess);
    return static_cast<int>(exitCode);
}

// Windows has no request to end a program it did not start with a console of its own: it is ended.
bool end_program(std::uint64_t id, std::chrono::milliseconds grace) {
    HANDLE p = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(id));
    if (!p) return ::GetLastError() == ERROR_INVALID_PARAMETER;   // no such program
    (void)::TerminateProcess(p, 1);
    const bool ended = ::WaitForSingleObject(p, static_cast<DWORD>(grace.count())) == WAIT_OBJECT_0;
    ::CloseHandle(p);
    return ended;
}

std::optional<std::string> restart_user_space() { return std::string("no init to ask on Windows"); }

std::optional<std::string> unanswered(std::string_view verb) {
    if (verb == "owner" || verb == "own") return std::string("owners are not numbers on Windows");
    if (verb == "restart_user_space") return std::string("only a Linux machine's init hands user space over");
    if (verb == "devices")
        return std::string("a device is given to an environment by binding its node, which only Linux's sandboxes do");
    return std::nullopt;
}

}  // namespace luban::hostdoor::host::system
