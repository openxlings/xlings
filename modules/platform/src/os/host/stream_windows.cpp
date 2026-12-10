// xlings.platform.stream on Windows (the manifest selects this unit).
module;
#include <windows.h>

module xlings.platform.stream;
import std;

namespace xlings::platform::stream {
namespace {
struct Handle {
    HANDLE value{nullptr};
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    void close() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); value = nullptr; }
};
std::wstring wide(std::string_view text) {
    const auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), nullptr, 0);
    if (!size && !text.empty()) throw std::runtime_error("invalid UTF-8 process argument");
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        result.data(), size);
    return result;
}
std::wstring quote(std::wstring_view value) {
    // Quoted only when it must be: a program that parses its own command line
    // (wsl.exe does) reads `"--status"` as a word, not as its option.
    if (!value.empty() && value.find_first_of(L" \t\n\v\"") == std::wstring_view::npos) return std::wstring(value);
    std::wstring result{L"\""};
    std::size_t slashes{};
    for (const auto ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        result.append(ch == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        result += ch;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}
}

int run(const std::vector<std::string>& argv,
        const std::function<void(std::string_view, std::string_view)>& output,
        const std::function<bool()>& cancelled) {
    if (argv.empty() || argv.front().empty() || !output) return 125;
    for (const auto& word : argv) if (word.find('\0') != std::string::npos) return 125;
    std::array<char, 4096> buffer{};
    bool was_cancelled{};
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
    Handle out, out_write, err, err_write, input, process, thread, job;
    if (!CreatePipe(&out.value, &out_write.value, &attributes, 0)
        || !CreatePipe(&err.value, &err_write.value, &attributes, 0)) return 125;
    if (!SetHandleInformation(out.value, HANDLE_FLAG_INHERIT, 0)
        || !SetHandleInformation(err.value, HANDLE_FLAG_INHERIT, 0)) return 125;
    input.value = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input.value == INVALID_HANDLE_VALUE) return 125;
    std::wstring command;
    for (const auto& word : argv) {
        if (!command.empty()) command += L' ';
        command += quote(wide(word));
    }
    SIZE_T size{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> storage(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return 125;
    struct Attributes {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~Attributes() { DeleteProcThreadAttributeList(list); }
    } attribute_owner{list};
    std::array<HANDLE, 3> inherited{input.value, out_write.value, err_write.value};
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited.data(), sizeof(inherited), nullptr, nullptr)) return 125;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.value;
    startup.StartupInfo.hStdOutput = out_write.value;
    startup.StartupInfo.hStdError = err_write.value;
    startup.lpAttributeList = list;
    job.value = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation,
        &limits, sizeof(limits))) return 125;
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
        nullptr, nullptr, &startup.StartupInfo, &info))
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? 127 : 126;
    process.value = info.hProcess;
    thread.value = info.hThread;
    if (!AssignProcessToJobObject(job.value, process.value)) {
        TerminateProcess(process.value, 125);
        WaitForSingleObject(process.value, INFINITE);
        return 125;
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1)) {
        TerminateJobObject(job.value, 125);
        WaitForSingleObject(process.value, INFINITE);
        return 125;
    }
    out_write.close(); err_write.close(); input.close(); thread.close();
    try {
        for (;;) {
            for (auto [handle, name] : {std::pair{out.value, "stdout"}, std::pair{err.value, "stderr"}}) {
                for (int round = 0; round < 8; ++round) {
                    DWORD available{}, count{};
                    if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr) || !available) break;
                    if (!ReadFile(handle, buffer.data(), std::min<DWORD>(available, buffer.size()), &count, nullptr)
                        || !count) break;
                    output(name, {buffer.data(), count});
                }
            }
            if (cancelled && cancelled()) {
                was_cancelled = true;
                TerminateJobObject(job.value, 130);
            }
            const auto waited = WaitForSingleObject(process.value, 10);
            if (waited == WAIT_FAILED) return 125;
            if (waited == WAIT_OBJECT_0) {
                // Descendants cannot keep an output pipe open after this invocation.
                TerminateJobObject(job.value, was_cancelled ? 130 : 0);
                for (auto [handle, name] : {std::pair{out.value, "stdout"}, std::pair{err.value, "stderr"}}) {
                    for (;;) {
                        DWORD available{}, count{};
                        if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr) || !available) break;
                        if (!ReadFile(handle, buffer.data(), std::min<DWORD>(available, buffer.size()), &count, nullptr)
                            || !count) break;
                        output(name, {buffer.data(), count});
                    }
                }
                DWORD code{};
                if (!GetExitCodeProcess(process.value, &code)) return 125;
                return was_cancelled ? 130 : static_cast<int>(code);
            }
        }
    } catch (...) {
        TerminateJobObject(job.value, 125);
        WaitForSingleObject(process.value, INFINITE);
        throw;
    }
}
}
