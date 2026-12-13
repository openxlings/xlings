module luban.subos.confine;

import std;
import mcpplibs.os;

namespace luban::subos::confine {

namespace {

// The first process the backend started, which is in the namespaces it made (Linux: the children
// the system lists for the backend's main thread).
std::optional<std::uint64_t> first_child(std::uint64_t backend) {
    std::ifstream in(std::format("/proc/{}/task/{}/children", backend, backend));
    std::uint64_t child = 0;
    if (in >> child && child > 0) return child;
    return std::nullopt;
}

std::optional<std::filesystem::path> program_of(const std::string& name,
                                                const std::vector<std::pair<std::string, std::string>>& env) {
    if (os::fs::names_a_place(name)) return os::fs::from_utf8(name);
    std::string path;
    for (const auto& [k, v] : env)
        if (k == "PATH") path = v;
    return os::env::find_executable(name, path);
}

}  // namespace

Started::Started(os::channel::endpoint channel, os::process::process backend)
    : channel_(std::move(channel)), backend_(std::move(backend)) {}

Started::~Started() {
    if (backend_.valid()) backend_.end_unit();
}

std::expected<Started, std::string> start(Start s) {
    if (s.argv.empty() || s.argv.front().empty()) return std::unexpected("nothing to start");
    if (s.nat && !os::is_linux) return std::unexpected("a namespace's network is joined on Linux only");
    auto program = program_of(s.argv.front(), s.env);
    if (!program) return std::unexpected(std::format("{} is not found", s.argv.front()));
    auto ends = os::channel::endpoint::pair();
    if (!ends) return std::unexpected("no channel: " + ends.error().message());
    auto& [mine, theirs] = *ends;

    os::process::spawn_options o;
    o.program = *program;
    o.args.assign(s.argv.begin() + 1, s.argv.end());
    o.clear_env = true;
    for (auto& [k, v] : s.env) o.env.emplace_back(k, v);
    o.out = s.out;
    o.err = s.err;
    o.input_channel = &theirs;
    o.own_unit = true;
    o.bound_lifetime = s.bound;
    auto backend = os::process::process::spawn(o);
    theirs.close();
    if (!backend) return std::unexpected(std::format("{} could not be started: {}", s.argv.front(), backend.error().message()));

    // The program arrives, or the unit is ended when it has not within the setup time (its channel
    // then closes, and the wait below ends).
    std::mutex m;
    std::condition_variable cv;
    bool settled = false, late = false;
    std::jthread watch([&] {
        std::unique_lock lock(m);
        if (!cv.wait_for(lock, s.setup, [&] { return settled; })) {
            late = true;
            backend->end_unit();
        }
    });
    const auto settle = [&] {
        {
            std::lock_guard lock(m);
            settled = true;
        }
        cv.notify_all();
        watch.join();
    };
    auto first = mine.receive();
    if (!first || first->bytes != kArrived) {
        settle();
        backend->end_unit();
        if (late) return std::unexpected(std::format("the confined program did not arrive within {}", s.setup));
        return std::unexpected(first ? std::string("the confined program said something else first")
                                     : "the confined program ended before it arrived");
    }
    if (s.nat) {
        const auto inside = first_child(backend->id());
        if (!inside) {
            settle();
            backend->end_unit();
            return std::unexpected("the backend started nothing in its namespace");
        }
        auto argv = s.nat->pasta;
        argv.push_back(std::to_string(*inside));
        auto pasta_program = argv.empty() ? std::nullopt : program_of(argv.front(), s.env);
        if (!pasta_program) {
            settle();
            backend->end_unit();
            return std::unexpected("pasta is not found");
        }
        os::process::spawn_options p;
        p.program = *pasta_program;
        p.args.assign(argv.begin() + 1, argv.end());
        p.in = p.out = p.err = os::process::stdio::null;
        // pasta returns once the namespace's network is up, and stays in the background.
        std::string failed;
        if (auto pasta = os::process::process::spawn(p); !pasta) {
            failed = "pasta could not be started: " + pasta.error().message();
        } else if (auto joined = pasta->wait_for(s.setup); !joined || !*joined) {
            pasta->kill();
            failed = "pasta did not join the namespace's network in time";
        } else if (!(*joined)->success()) {
            failed = std::format("pasta could not join the namespace's network (exit {})", (*joined)->shell_code());
        }
        if (!failed.empty()) {
            settle();
            backend->end_unit();
            return std::unexpected(failed);
        }
    }
    settle();
    if (late) return std::unexpected(std::format("the confined program was not let go on within {}", s.setup));
    std::vector<const os::channel::endpoint*> channels;
    std::vector<const os::channel::stream*> streams;
    for (const auto& h : s.carry_channels) channels.push_back(&h);
    for (const auto& h : s.carry_streams) streams.push_back(&h);
    if (auto sent = mine.send(kGo, channels, streams); !sent) {
        backend->end_unit();
        return std::unexpected("the confined program could not be let go on: " + sent.error().message());
    }
    for (auto& h : s.carry_channels) h.close();
    for (auto& h : s.carry_streams) h.close();
    return Started(std::move(mine), std::move(*backend));
}

std::expected<Arrived, std::string> arrive() {
    auto channel = os::channel::endpoint::from_input();
    if (!channel) return std::unexpected("no channel at this program's input: " + channel.error().message());
    if (auto sent = channel->send(kArrived); !sent) return std::unexpected("cannot say it arrived: " + sent.error().message());
    auto go = channel->receive();
    if (!go) return std::unexpected("its starter went away: " + go.error().message());
    if (go->bytes != kGo) return std::unexpected("its starter did not let it go on: " + go->bytes);
    return Arrived{std::move(*channel), std::move(go->channels), std::move(go->streams)};
}

}  // namespace luban::subos::confine
