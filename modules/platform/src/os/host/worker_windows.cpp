// xlings.platform.worker on Windows (the manifest selects this unit): the captured output and the
// recipe logs. The start and the exchange are every target's (process/worker.cpp); there is no trace.
module;
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
module xlings.platform.worker;
import std;
import mcpplibs.os;
import xlings.platform;
namespace xlings::platform::worker {
bool install_trace(mcpplibs::os::channel::endpoint&) { return false; }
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
} // namespace xlings::platform::worker
