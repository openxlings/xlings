// xlings.platform.worker on Linux and macOS (the manifest selects this unit): the trace, the captured
// output and the recipe logs. The start and the exchange are every target's (process/worker.cpp).
module;
#include <cstdio>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
module xlings.platform.worker;
import std;
import mcpplibs.os;
import xlings.platform;
namespace xlings::platform::worker {
bool install_trace(mcpplibs::os::channel::endpoint& channel) {
    std::promise<int> listeners;
    auto ready = listeners.get_future();
    bool transferred = false;
    // This helper must exist before either filter: its one handoff must never wait for the
    // network listener it is still handing to the host (a thread started before a filter is not
    // under it).
    std::jthread handoff([&] {
        const int listener = ready.get();
        if (listener >= 0) {
            auto held = mcpplibs::os::channel::stream::adopt(static_cast<std::uintptr_t>(listener));
            const mcpplibs::os::channel::stream* handed[] = {&held};
            transferred = static_cast<bool>(channel.send("trace-listeners", {}, handed));
        }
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
    int directory = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0)
        return std::unexpected("cannot open owned recipe directory");
    int fd = ::openat(directory, std::string(name).c_str(),
                      O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    ::close(directory);
    if (fd < 0)
        return std::unexpected("cannot read owned recipe log");
    struct stat info{};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        ::close(fd);
        return std::unexpected("recipe log must be a regular file");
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
        auto count = ::read(fd, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR)
            continue;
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
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    struct stat info{};
    bool ok = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    ::close(fd);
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
            ::dup2(saved_out, 1);
        if (saved_error >= 0)
            ::dup2(saved_error, 2);
        for (int fd : {saved_out, saved_error, destination})
            platform::close_fd(fd);
    }
};
OutputCapture::OutputCapture(const std::filesystem::path& path)
    : state_(std::make_unique<State>()) {
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    state_->saved_out = ::fcntl(1, F_DUPFD_CLOEXEC, 6);
    state_->saved_error = ::fcntl(2, F_DUPFD_CLOEXEC, 6);
    state_->destination =
        ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    // Why, and where: "cannot capture" alone named nothing to look at (H26).
    if (state_->saved_out < 0 || state_->saved_error < 0 || state_->destination < 0 ||
        ::dup2(state_->destination, 1) < 0 || ::dup2(state_->destination, 2) < 0)
        throw std::runtime_error(std::format("cannot capture recipe output in {}: {}", path.string(), std::strerror(errno)));
}
OutputCapture::~OutputCapture() = default;
} // namespace xlings::platform::worker
