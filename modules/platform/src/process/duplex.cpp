// xlings.platform.duplex over mcpplibs.os' process: the same on every target (design 2026-12-11
// §9.1, X2a). The child is a unit of its own, so it ends with this object together with whatever
// it started; its standard error is copied to the log by a reader of its own.
module xlings.platform.duplex;

import std;
import mcpplibs.os;
import xlings.platform;

namespace xlings::platform::duplex {

namespace os = mcpplibs::os;

struct Child::Impl {
    os::process::process child;
    std::optional<int> code;
    std::thread errors;   // the child's standard error into the log, until it closes

    ~Impl() {
        if (child.valid() && !code) {
            child.terminate();
            auto ended = child.wait_for(std::chrono::seconds{2});
            if (!ended || !*ended) child.kill();
            (void)child.wait();
        }
        child.end_unit();
        if (errors.joinable()) errors.join();
    }
};

std::unique_ptr<Child> Child::start(const std::vector<std::string>& argv, const std::filesystem::path& log,
                                    std::string& error) {
    if (argv.empty()) { error = "nothing to start"; return nullptr; }
    os::process::spawn_options o;
    o.program = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = os::process::stdio::pipe;
    o.out = os::process::stdio::pipe;
    o.err = log.empty() ? os::process::stdio::null : os::process::stdio::pipe;
    o.own_unit = true;
    xlings::platform_impl::with_live_environment(o);
    auto started = os::process::process::spawn(o);
    if (!started) {
        error = "the child could not be started: " + started.error().message();
        return nullptr;
    }
    auto impl = std::make_unique<Impl>();
    impl->child = std::move(*started);
    if (!log.empty()) {
        impl->errors = std::thread([child = &impl->child, log] {
            std::ofstream out(log, std::ios::binary | std::ios::app);
            for (;;) {
                auto chunk = child->read_error();
                if (!chunk || chunk->empty()) break;
                out << *chunk;
                out.flush();
            }
        });
    }
    return std::unique_ptr<Child>(new Child(std::move(impl)));
}

bool Child::write(std::string_view bytes) { return impl_->child.write(bytes).has_value(); }

// What the child wrote: "" when nothing came within the timeout, nothing once its output ended.
std::optional<std::string> Child::read(int timeout_ms) {
    if (timeout_ms < 0) {   // as long as it takes
        auto chunk = impl_->child.read_output();
        if (!chunk || chunk->empty()) return std::nullopt;
        return std::move(*chunk);
    }
    auto chunk = impl_->child.read_output_for(std::chrono::milliseconds{timeout_ms});
    if (!chunk) return std::nullopt;
    if (!*chunk) return std::string{};
    if ((*chunk)->empty()) return std::nullopt;
    return std::move(**chunk);
}

void Child::close_input() { impl_->child.close_input(); }

std::optional<int> Child::exit_code(bool wait) {
    if (impl_->code) return impl_->code;
    if (wait) {
        auto status = impl_->child.wait();
        if (!status) return std::nullopt;
        impl_->code = status->shell_code();
    } else {
        auto status = impl_->child.try_wait();
        if (!status || !*status) return std::nullopt;
        impl_->code = (*status)->shell_code();
    }
    return impl_->code;
}

void Child::terminate() {
    if (!impl_->code) impl_->child.terminate();
}

Child::Child(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Child::~Child() = default;

}  // namespace xlings::platform::duplex
