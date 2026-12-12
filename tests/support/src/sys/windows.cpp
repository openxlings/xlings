// xlings.test.support.sys on Windows: what every system has, written with Win32 and the C
// runtime (the manifest selects this unit for Windows only; src/sys.cppm says why).
module;

#include <windows.h>
#include <cstdio>
#include <cstdlib>

module xlings.test.support.sys;

import std;

namespace xlings::test::sys {

namespace {

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// The MSVC CRT's argv rules: backslashes are literal unless they precede a
// quote, where they double.
std::wstring quote_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring q = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') { ++backslashes; continue; }
        if (c == L'"') q.append(backslashes * 2 + 1, L'\\');
        else q.append(backslashes, L'\\');
        backslashes = 0;
        q.push_back(c);
    }
    q.append(backslashes * 2, L'\\');
    q.push_back(L'"');
    return q;
}

void drain(HANDLE h, std::string& sink) {
    std::array<char, 8192> buf{};
    DWORD n = 0;
    while (::ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr) && n > 0)
        sink.append(buf.data(), n);
}

}  // namespace

void set_env(std::string_view name, std::string_view value) {
    ::_putenv_s(std::string(name).c_str(), std::string(value).c_str());
}

void unset_env(std::string_view name) {
    ::_putenv_s(std::string(name).c_str(), "");  // an empty value removes it
}

std::uint64_t volume_of(const std::filesystem::path& path) {
    wchar_t root[MAX_PATH]{};
    DWORD serial = 0;
    if (!::GetVolumePathNameW(path.wstring().c_str(), root, MAX_PATH)) return 0;
    if (!::GetVolumeInformationW(root, nullptr, 0, &serial, nullptr, nullptr, nullptr, 0)) return 0;
    return serial;
}

std::string user_name() {
    if (const char* u = std::getenv("USERNAME"); u && *u) return u;
    return {};
}

int system_exit_code(int raw) { return raw; }

std::intptr_t hold_open(const std::filesystem::path& path, bool share_delete) {
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | (share_delete ? FILE_SHARE_DELETE : 0);
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    return reinterpret_cast<std::intptr_t>(h);
}

void hold_close(std::intptr_t handle) {
    if (handle != -1) ::CloseHandle(reinterpret_cast<HANDLE>(handle));
}

std::string hold_read(std::intptr_t handle) {
    std::string out;
    std::array<char, 8192> buf{};
    HANDLE h = reinterpret_cast<HANDLE>(handle);
    LARGE_INTEGER zero{};
    ::SetFilePointerEx(h, zero, nullptr, FILE_BEGIN);
    DWORD n = 0;
    while (::ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr) && n > 0)
        out.append(buf.data(), n);
    return out;
}

shell_reply shell_output(std::string_view command) {
    shell_reply reply;
    // cmd.exe /c, per its parsing rules, strips ONE pair of outer quotes when
    // there are more than two quotes in the command, garbling a `"path" "arg"`
    // shape: the whole command is wrapped in one more pair, which it strips.
    const std::string wrapped = "\"" + std::string(command) + "\"";
    std::FILE* fp = ::_popen(wrapped.c_str(), "r");
    if (!fp) return reply;
    std::array<char, 4096> buf{};
    while (const auto n = std::fread(buf.data(), 1, buf.size(), fp)) reply.out.append(buf.data(), n);
    reply.code = ::_pclose(fp);
    return reply;
}

run_reply run(const run_request& o) {
    run_reply r;
    if (o.argv.empty()) { r.err = "testkit::run: empty argv"; return r; }
    if (o.pty) { r.err = "testkit::run: pty is POSIX-only"; return r; }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_r{}, in_w{}, out_r{}, out_w{}, err_r{}, err_w{};
    ::CreatePipe(&in_r, &in_w, &sa, 0);
    ::CreatePipe(&out_r, &out_w, &sa, 0);
    ::CreatePipe(&err_r, &err_w, &sa, 0);
    ::SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmdline;
    for (auto& a : o.argv) {
        if (!cmdline.empty()) cmdline.push_back(L' ');
        cmdline += quote_arg(widen(a));
    }
    std::wstring env_block;
    for (auto& [k, v] : o.env) {
        env_block += widen(k + "=" + v);
        env_block.push_back(L'\0');
    }
    env_block.push_back(L'\0');
    auto cwd = (o.cwd.empty() ? std::filesystem::temp_directory_path() : o.cwd).wstring();

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = err_w;
    PROCESS_INFORMATION pi{};

    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    const auto started = std::chrono::steady_clock::now();
    BOOL ok = ::CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE,
                               CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                               env_block.data(), cwd.c_str(), &si, &pi);
    ::CloseHandle(in_r); ::CloseHandle(out_w); ::CloseHandle(err_w);
    if (!ok) {
        r.err = std::format("testkit::run: CreateProcess failed ({})", ::GetLastError());
        ::CloseHandle(in_w); ::CloseHandle(out_r); ::CloseHandle(err_r); ::CloseHandle(job);
        return r;
    }
    ::AssignProcessToJobObject(job, pi.hProcess);
    ::ResumeThread(pi.hThread);

    std::thread t_out([&] { drain(out_r, r.out); });
    std::thread t_err([&] { drain(err_r, r.err); });
    if (!o.stdin_data.empty()) {
        DWORD written = 0;
        ::WriteFile(in_w, o.stdin_data.data(), static_cast<DWORD>(o.stdin_data.size()), &written, nullptr);
    }
    ::CloseHandle(in_w);

    auto wait = ::WaitForSingleObject(pi.hProcess, static_cast<DWORD>(o.timeout.count()));
    if (wait == WAIT_TIMEOUT) {
        r.timed_out = true;
        ::TerminateJobObject(job, 1);
        ::WaitForSingleObject(pi.hProcess, INFINITE);
    }
    DWORD code = 0;
    ::GetExitCodeProcess(pi.hProcess, &code);
    ::CloseHandle(job);   // kills any grandchild still holding the pipes
    t_out.join();
    t_err.join();
    ::CloseHandle(out_r); ::CloseHandle(err_r);
    ::CloseHandle(pi.hProcess); ::CloseHandle(pi.hThread);

    r.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    if (!r.timed_out) r.exit_code = static_cast<int>(code);
    return r;
}

}  // namespace xlings::test::sys
