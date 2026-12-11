// The guest agent (luban.vm) on a stream instead of its port: what the Luban
// host machine on a Mac runs every command through (`luban __vm exec`). A
// command on pipes keeps its bytes as written (an NDJSON stream: no echo, no
// changed line ends), its standard error apart, its input closed when the
// host says so, and its exit code; one on a terminal passes its exit code.
import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.platform;
import luban.vm;
import luban.vm.protocol;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace proto = luban::vm::protocol;
using Json = nlohmann::json;

namespace {

struct Seen {
    std::string out, err;
    std::optional<int> code;
};

// Frames on `channel` until it exits (or 20 s).
Seen read_until_exit_(int fd, proto::Decoder& d, std::uint32_t channel) {
    Seen s;
    std::array<char, 65536> buf{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!s.code && std::chrono::steady_clock::now() < deadline) {
        std::array<xlings::platform::PollFd, 1> p{{{.fd = fd}}};
        xlings::platform::poll_fds(p, 200);
        if (p[0].readable || p[0].closed) {
            auto n = xlings::platform::read_some(fd, buf);
            if (!n || *n == 0) break;
            d.feed(std::string_view(buf.data(), *n));
        }
        for (;;) {
            auto f = d.next();
            if (!f || !*f) break;
            const auto& frame = **f;
            if (frame.channel != channel) continue;
            if (frame.type == 'D') s.out += frame.payload;
            else if (frame.type == 'E') s.err += frame.payload;
            else if (frame.type == 'X') s.code = Json::parse(frame.payload, nullptr, false).value("code", -1);
        }
    }
    return s;
}

}  // namespace

UTest LubanAgent__ACommandOnPipesKeepsItsBytesItsErrorsApartAndItsExitCode{"LubanAgent.ACommandOnPipesKeepsItsBytesItsErrorsApartAndItsExitCode", tag{"luban"}, tag{"area:luban"}, clause{"CARRIER-VZ-HELPER"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto pair = xlings::platform::unix_stream_pair();
    expect(fatal(static_cast<bool>(pair)));
    const int pid = xlings::platform::fork_process();
    expect(fatal(ge(pid, 0)));
    if (pid == 0) {
        std::vector<int> theirs{(*pair)[0]};
        xlings::platform::close_fds(theirs);
        luban::vm::serve_agent((*pair)[1]);
    }
    std::vector<int> mine{(*pair)[1]};
    xlings::platform::close_fds(mine);
    const int fd = (*pair)[0];
    proto::Decoder d;
    // The agent says it is up first.
    bool up = false;
    std::array<char, 4096> buf{};
    for (int i = 0; i < 100 && !up; ++i) {
        std::array<xlings::platform::PollFd, 1> p{{{.fd = fd}}};
        xlings::platform::poll_fds(p, 100);
        if (p[0].readable)
            if (auto n = xlings::platform::read_some(fd, buf); n && *n > 0) d.feed(std::string_view(buf.data(), *n));
        for (auto f = d.next(); f && *f; f = d.next()) up = up || (**f).type == 'H';
    }
    expect(fatal(static_cast<bool>(up))) << "the agent did not say hello";

    expect(fatal(static_cast<bool>(xlings::platform::write_all(fd, proto::encode_json('O', 1, Json{
        {"argv", {"/bin/sh", "-c", "printf '{\"kind\":\"a\"}\\n'; printf 'warned\\n' >&2; cat; exit 7"}}, {"pipes", true}})))));
    expect(fatal(static_cast<bool>(xlings::platform::write_all(fd, proto::encode('D', 1, "line one\nline two\n")))));
    expect(fatal(static_cast<bool>(xlings::platform::write_all(fd, proto::encode('F', 1)))));
    const auto piped = read_until_exit_(fd, d, 1);
    expect(fatal(static_cast<bool>(piped.code))) << piped.out << piped.err;
    expect(eq(*piped.code, 7));
    expect(eq(piped.out, "{\"kind\":\"a\"}\nline one\nline two\n")) << "no echo, no changed line ends";
    expect(eq(piped.err, "warned\n"));

    expect(fatal(static_cast<bool>(xlings::platform::write_all(fd, proto::encode_json('O', 2, Json{{"argv", {"/bin/sh", "-c", "exit 3"}}, {"rows", 24}, {"cols", 80}})))));
    const auto tty = read_until_exit_(fd, d, 2);
    expect(fatal(static_cast<bool>(tty.code)));
    expect(eq(*tty.code, 3));

    xlings::platform::send_signal(pid, xlings::platform::sig::kill);
    (void)xlings::platform::wait_process(pid, true);
    std::vector<int> rest{fd};
    xlings::platform::close_fds(rest);
}};
