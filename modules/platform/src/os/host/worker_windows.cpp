// xlings.platform.worker on Windows (the manifest selects this unit).
module;
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
module xlings.platform.worker;
import std;
import xlings.platform;
namespace xlings::platform::worker {
namespace {
constexpr std::size_t kMessageLimit = std::size_t{64} << 20;
std::optional<std::uintptr_t> number(std::string_view s) {
    std::uintptr_t n{};
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    if (ec != std::errc{} || end != s.data() + s.size())
        return std::nullopt;
    return n;
}
bool read_all(int fd, void* data, std::size_t size) {
    auto* p = static_cast<char*>(data);
    while (size) {
        auto n = ::_read(fd, p, static_cast<unsigned>(std::min(size, std::size_t{1} << 20)));
        if (n <= 0)
            return false;
        p += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}
bool write_all(int fd, const void* data, std::size_t size) {

    const auto* p = static_cast<const char*>(data);
    while (size) {
        auto n = ::_write(fd, p, static_cast<unsigned>(std::min(size, std::size_t{1} << 20)));
        if (n <= 0)
            return false;
        p += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}
std::wstring wide(std::string_view s) {
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                    static_cast<int>(s.size()), nullptr, 0);
    if (!count && !s.empty())
        throw std::runtime_error("invalid UTF-8 worker argument");
    std::wstring v(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()),
                        v.data(), count);
    return v;
}
std::wstring quote(const std::wstring& s) {
    std::wstring r = L"\"";
    unsigned slashes = 0;
    for (wchar_t c : s) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        r.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        r += c;
    }
    r.append(2 * slashes, L'\\');
    r += L'"';
    return r;
}
} // namespace
std::optional<Channel> attach(std::string_view r, std::string_view w) {
    auto a = number(r), b = number(w);
    if (!a || !b || *a == *b)
        return std::nullopt;
    auto rh = reinterpret_cast<HANDLE>(*a), wh = reinterpret_cast<HANDLE>(*b);
    SetHandleInformation(rh, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(wh, HANDLE_FLAG_INHERIT, 0);
    int rd = ::_open_osfhandle(static_cast<std::intptr_t>(*a), _O_RDONLY | _O_BINARY);
    int wr = ::_open_osfhandle(static_cast<std::intptr_t>(*b), _O_WRONLY | _O_BINARY);
    if (rd < 0 || wr < 0) {
        if (rd >= 0)
            ::_close(rd);
        if (wr >= 0)
            ::_close(wr);
        return std::nullopt;
    }
    return Channel{rd, wr};
}
void close(Channel& c) {
    for (auto fd : {c.read, c.write})
        if (fd >= 0)
            platform::close_fd(fd);
    c = {};
}
std::expected<std::string, std::string> receive(Channel c) {
    std::array<unsigned char, 4> header{};
    if (!read_all(c.read, header.data(), header.size()))
        return std::unexpected("Lua worker control channel closed");
    std::size_t size = 0;
    for (int i = 0; i < 4; ++i)
        size |= static_cast<std::size_t>(header[i]) << (i * 8);
    if (size > kMessageLimit)
        return std::unexpected("Lua worker message exceeds limit");
    std::string message(size, '\0');
    if (!read_all(c.read, message.data(), size))
        return std::unexpected("Lua worker response truncated");
    return message;
}
bool send(Channel c, std::string_view message) {
    if (message.size() > kMessageLimit)
        return false;
    std::array<unsigned char, 4> header{};
    for (int i = 0; i < 4; ++i)
        header[i] = static_cast<unsigned char>(message.size() >> (i * 8));
    return write_all(c.write, header.data(), header.size()) &&
           write_all(c.write, message.data(), message.size());
}
bool install_trace(std::string_view channel) {
    auto socket = number(channel);
    if (!socket || *socket > static_cast<unsigned>(std::numeric_limits<int>::max()))
        return false;
    const auto fd = static_cast<int>(*socket);
    platform::set_inheritable(fd, false);
    std::promise<int> listeners;
    auto ready = listeners.get_future();
    bool transferred = false;
    // This helper must exist before either filter: its one SCM_RIGHTS handoff
    // must never wait for the network listener it is still handing to the host.
    std::jthread handoff([&] {
        const int listener = ready.get();
        if (listener >= 0) {
            const std::array descriptors{listener};
            transferred = platform::send_message(fd, "trace-listeners", descriptors);
            platform::close_fd(listener);
        }
        platform::close_fd(fd);
    });
    const auto listener = platform::net_notify::listener({.network = true, .exec = true});
    listeners.set_value(listener);
    handoff.join();
    return transferred;
}
std::expected<std::string, std::string> read_log(const std::filesystem::path& root,
                                                 std::string_view name) {
    if (name.empty() || name.find('/') != std::string_view::npos ||
        name.find('\\') != std::string_view::npos || name == "." || name == "..")
        return std::unexpected("invalid recipe log name");
    const auto path = root / std::filesystem::path(name);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return std::unexpected("cannot read recipe log");
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
        CloseHandle(file);
        return std::unexpected("recipe log must be a regular file");
    }
    int fd = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(file), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(file);
        return std::unexpected("cannot attach recipe log");
    }
    struct Cleanup {
        int fd;
        ~Cleanup() {
            platform::close_fd(fd);
        }
    } cleanup{fd};
    std::string contents;
    std::array<char, 16384> buffer{};
    while (true) {
        auto count = ::_read(fd, buffer.data(), static_cast<unsigned>(buffer.size()));
        if (count == 0)
            break;
        if (count < 0)
            return std::unexpected("cannot read recipe output");
        if (contents.size() + static_cast<std::size_t>(count) > (std::size_t{32} << 20))
            return std::unexpected("recipe output exceeds 32 MiB log limit");
        contents.append(buffer.data(), static_cast<std::size_t>(count));
    }
    return contents;
}
bool prepare_log(const std::filesystem::path& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    bool ok = GetFileInformationByHandle(file, &info) &&
              !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
    CloseHandle(file);
    return ok;
}
struct OutputCapture::State {
    int saved_out{-1};
    int saved_error{-1};
    int destination{-1};
    ~State() {
        std::cout.flush();
        std::cerr.flush();
        std::fflush(nullptr);
        if (saved_out >= 0)
            ::_dup2(saved_out, 1);
        if (saved_error >= 0)
            ::_dup2(saved_error, 2);
        SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(::_get_osfhandle(1)));
        SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(::_get_osfhandle(2)));
        for (int fd : {saved_out, saved_error, destination})
            platform::close_fd(fd);
    }
};
OutputCapture::OutputCapture(const std::filesystem::path& path)
    : state_(std::make_unique<State>()) {
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    state_->saved_out = ::_dup(1);
    state_->saved_error = ::_dup(2);
    state_->destination =
        ::_wopen(path.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (state_->saved_out < 0 || state_->saved_error < 0 || state_->destination < 0 ||
        ::_dup2(state_->destination, 1) != 0 || ::_dup2(state_->destination, 2) != 0)
        throw std::runtime_error("cannot capture recipe output");
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(::_get_osfhandle(1)));
    SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(::_get_osfhandle(2)));
}
OutputCapture::~OutputCapture() = default;
struct Process::State {
    Channel channel;
    HANDLE process{};
    ~State() {
        close(channel);
        if (process) {
            if (WaitForSingleObject(process, 1000) == WAIT_TIMEOUT) {
                TerminateProcess(process, 125);
                WaitForSingleObject(process, INFINITE);
            }
            CloseHandle(process);
        }
    }
};
Process::Process(std::unique_ptr<State> s) : state_(std::move(s)) {
}
Process::Process(Process&&) noexcept = default;
Process& Process::operator=(Process&&) noexcept = default;
Process::~Process() = default;
std::expected<Process, std::string> Process::launch(const std::vector<std::string>& input,
                                                    const std::map<std::string, std::string>& env,
                                                    const Network& network, const Trace& trace) {
    if (input.empty())
        return std::unexpected("empty Lua worker command");
    auto state = std::make_unique<State>();
    auto argv = input;
    if (!network.pasta.empty() || network.proxy || trace.enabled)
        return std::unexpected("worker kernel isolation mechanisms are unavailable");
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE cr{}, pw{}, pr{}, cw{};
    if (!CreatePipe(&cr, &pw, &sa, 0))
        return std::unexpected("cannot create Lua worker request pipe");
    if (!CreatePipe(&pr, &cw, &sa, 0)) {
        CloseHandle(cr);
        CloseHandle(pw);
        return std::unexpected("cannot create Lua worker response pipe");
    }
    SetHandleInformation(pw, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(pr, HANDLE_FLAG_INHERIT, 0);
    for (auto& a : argv) {
        if (a == kReadToken)
            a = std::to_string(reinterpret_cast<std::uintptr_t>(cr));
        if (a == kWriteToken)
            a = std::to_string(reinterpret_cast<std::uintptr_t>(cw));
    }
    std::wstring command, environment;
    for (const auto& a : argv) {
        if (!command.empty())
            command += L' ';
        command += quote(wide(a));
    }
    for (const auto& [k, v] : env) {
        environment += wide(k + "=" + v);
        environment += L'\0';
    }
    environment += L'\0';
    if (env.empty())
        environment += L'\0';
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const auto exe = wide(argv.front());
    bool ok = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                             CREATE_UNICODE_ENVIRONMENT, environment.data(), nullptr, &si, &pi);
    CloseHandle(cr);
    CloseHandle(cw);
    if (!ok) {
        CloseHandle(pw);
        CloseHandle(pr);
        return std::unexpected("cannot launch Lua worker: " + std::to_string(GetLastError()));
    }
    CloseHandle(pi.hThread);
    state->process = pi.hProcess;
    state->channel = {
        ::_open_osfhandle(reinterpret_cast<std::intptr_t>(pr), _O_RDONLY | _O_BINARY),
        ::_open_osfhandle(reinterpret_cast<std::intptr_t>(pw), _O_WRONLY | _O_BINARY)};
    if (state->channel.read < 0 || state->channel.write < 0)
        return std::unexpected("cannot attach Lua worker pipes");
    return Process(std::move(state));
}
std::expected<std::string, std::string> Process::exchange(std::string_view message) {
    if (!state_)
        return std::unexpected("Lua worker process unavailable");
    if (!send(state_->channel, message))
        return std::unexpected("cannot write Lua worker request");
    return receive(state_->channel);
}
} // namespace xlings::platform::worker
