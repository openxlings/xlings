// Unit tests for the OSC-11 terminal background-color query path.
//
// Regression coverage for issue #368: on terminals whose OSC-11 reply is
// slow (Tabby/Electron/xterm.js) or fragmented across reads, the old
// "single 50ms select + single read" implementation gave up early, restored
// ECHO, and let the terminal reply leak into the parent shell's input.
//
// The fix reframes the reply as a byte stream read until a deterministic
// DSR/CPR fence (or a monotonic deadline). Two pure, fd-based helpers are
// extracted so the logic is testable without a controlling tty:
//
//   parse_terminal_bg_is_light(buf)      — parse an accumulated reply buffer
//   read_terminal_query_reply(fd, timeout) — framed read until CPR 'R'/deadline
//
// The read loop is exercised over a socketpair whose far end plays the
// terminal: replying immediately, after >50ms, fragmented, or not at all.
// POSIX-only: exercises socketpair(2) and the POSIX-only helpers
// (parse_terminal_bg_is_light / read_terminal_query_reply). On Windows the
// background query goes through windows.cppm's own stub, so there is nothing
// to test here: the manifest leaves this file out of Windows' tests
// (mcpp.toml `[target.windows.test]`).


import std;
import luban.platform;

import luban.testkit.sys;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace px = luban::testkit::sys::posix;
namespace cap = luban::testkit::cap;
using luban::platform::parse_terminal_bg_is_light;
using luban::platform::read_terminal_query_reply;

namespace {

// A complete OSC-11 reply for the given 8-bit gray value, ST-terminated,
// followed by a CPR (cursor position report) that acts as the fence.
std::string osc_reply_st(int gray8) {
    char hx[3];
    std::snprintf(hx, sizeof(hx), "%02x", gray8 & 0xff);
    std::string h4 = std::string(hx) + hx;  // 8-bit 0xNN -> 16-bit 0xNNNN
    return "\033]11;rgb:" + h4 + "/" + h4 + "/" + h4 + "\033\\" + "\033[2;1R";
}

// Same, but BEL-terminated OSC reply.
std::string osc_reply_bel(int gray8) {
    char hx[3];
    std::snprintf(hx, sizeof(hx), "%02x", gray8 & 0xff);
    std::string h4 = std::string(hx) + hx;
    return "\033]11;rgb:" + h4 + "/" + h4 + "/" + h4 + "\a" + "\033[1;1R";
}

void write_all(int fd, std::string_view s) {
    while (!s.empty()) {
        auto n = px::write(fd, s.data(), s.size());
        if (n <= 0) break;
        s.remove_prefix(static_cast<std::size_t>(n));
    }
}

}  // namespace

// ── Pure parser ────────────────────────────────────────────────
UTest TerminalQueryParse__DarkBackground{"TerminalQueryParse.DarkBackground", [] {
    // 0x17 gray (Tabby's #171717) -> luma well below the mid threshold.
    auto r = parse_terminal_bg_is_light("\033]11;rgb:1717/1717/1717\033\\");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(!static_cast<bool>(*r));  // dark
}};

UTest TerminalQueryParse__LightBackground{"TerminalQueryParse.LightBackground", [] {
    auto r = parse_terminal_bg_is_light("\033]11;rgb:eeee/eeee/eeee\033\\");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(*r));  // light
}};

UTest TerminalQueryParse__BelTerminator{"TerminalQueryParse.BelTerminator", [] {
    auto r = parse_terminal_bg_is_light("\033]11;rgb:ffff/ffff/ffff\a");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(*r));
}};

UTest TerminalQueryParse__LeadingGarbageBeforeReply{"TerminalQueryParse.LeadingGarbageBeforeReply", [] {
    // Unrelated bytes before the OSC reply must not defeat parsing.
    auto r = parse_terminal_bg_is_light("junk\033[2;1R\033]11;rgb:0000/0000/0000\033\\");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(!static_cast<bool>(*r));
}};

UTest TerminalQueryParse__MalformedHexRejected{"TerminalQueryParse.MalformedHexRejected", [] {
    expect(!static_cast<bool>(parse_terminal_bg_is_light("\033]11;rgb:zzzz/0000/0000\033\\").has_value()));
}};

UTest TerminalQueryParse__NoRgbRejected{"TerminalQueryParse.NoRgbRejected", [] {
    expect(!static_cast<bool>(parse_terminal_bg_is_light("\033[2;1R").has_value()));
    expect(!static_cast<bool>(parse_terminal_bg_is_light("").has_value()));
}};

UTest TerminalQueryParse__TruncatedReplyRejected{"TerminalQueryParse.TruncatedReplyRejected", [] {
    // "rgb:" present but not enough channel bytes follow.
    expect(!static_cast<bool>(parse_terminal_bg_is_light("\033]11;rgb:1717/17").has_value()));
}};

// ── Framed read loop over a socketpair ─────────────────────────

struct FramedRead {
    int rd() const { return sv[0]; }  // our (reader) end
    int wr() const { return sv[1]; }  // terminal (writer) end

    void SetUp() {
        expect(fatal(eq(0, px::socket_pair(sv))));
    }
    void TearDown() {
        if (sv[0] >= 0) px::close(sv[0]);
        if (sv[1] >= 0) px::close(sv[1]);
    }
    int sv[2] { -1, -1 };
};

struct FramedRead__ImmediateCompleteReply : FramedRead { void body_(); };

UTest FramedRead__ImmediateCompleteReply_case{"FramedRead.ImmediateCompleteReply", [] { FramedRead__ImmediateCompleteReply f; luban::testkit::run_fixture(f); }};

void FramedRead__ImmediateCompleteReply::body_() {
    write_all(wr(), osc_reply_st(0x17));
    auto buf = read_terminal_query_reply(rd(), std::chrono::milliseconds{500});
    auto r = parse_terminal_bg_is_light(buf);
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(!static_cast<bool>(*r));
}

struct FramedRead__DelayedReplyPast50ms : FramedRead { void body_(); };

UTest FramedRead__DelayedReplyPast50ms_case{"FramedRead.DelayedReplyPast50ms", [] { FramedRead__DelayedReplyPast50ms f; luban::testkit::run_fixture(f); }};

void FramedRead__DelayedReplyPast50ms::body_() {
    std::string payload = osc_reply_st(0xee);
    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{120});
        write_all(wr(), payload);
    });
    auto buf = read_terminal_query_reply(rd(), std::chrono::milliseconds{800});
    t.join();
    auto r = parse_terminal_bg_is_light(buf);
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(*r));  // light — old 50ms impl would have missed this
}

struct FramedRead__FragmentedAcrossReads : FramedRead { void body_(); };

UTest FramedRead__FragmentedAcrossReads_case{"FramedRead.FragmentedAcrossReads", [] { FramedRead__FragmentedAcrossReads f; luban::testkit::run_fixture(f); }};

void FramedRead__FragmentedAcrossReads::body_() {
    std::thread t([&] {
        write_all(wr(), "\033]11;rgb:");
        std::this_thread::sleep_for(std::chrono::milliseconds{30});
        write_all(wr(), "eeee/eeee");
        std::this_thread::sleep_for(std::chrono::milliseconds{30});
        write_all(wr(), "/eeee\033\\");
        std::this_thread::sleep_for(std::chrono::milliseconds{30});
        write_all(wr(), "\033[2;1R");  // CPR fence arrives last
    });
    auto buf = read_terminal_query_reply(rd(), std::chrono::milliseconds{800});
    t.join();
    auto r = parse_terminal_bg_is_light(buf);
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(*r));
}

struct FramedRead__BelTerminatedReply : FramedRead { void body_(); };

UTest FramedRead__BelTerminatedReply_case{"FramedRead.BelTerminatedReply", [] { FramedRead__BelTerminatedReply f; luban::testkit::run_fixture(f); }};

void FramedRead__BelTerminatedReply::body_() {
    write_all(wr(), osc_reply_bel(0xff));
    auto buf = read_terminal_query_reply(rd(), std::chrono::milliseconds{500});
    auto r = parse_terminal_bg_is_light(buf);
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(static_cast<bool>(*r));
}

struct FramedRead__StopsAtCprFence : FramedRead { void body_(); };

UTest FramedRead__StopsAtCprFence_case{"FramedRead.StopsAtCprFence", [] { FramedRead__StopsAtCprFence f; luban::testkit::run_fixture(f); }};

void FramedRead__StopsAtCprFence::body_() {
    // Everything the terminal sends is consumed up to and including the CPR,
    // so nothing is left to leak back into the shell.
    write_all(wr(), osc_reply_st(0x40));
    auto buf = read_terminal_query_reply(rd(), std::chrono::milliseconds{500});
    expect(ne(buf.find('R'), std::string::npos));  // consumed through CPR
}

struct FramedRead__NoResponseReturnsWithinDeadline : FramedRead { void body_(); };

UTest FramedRead__NoResponseReturnsWithinDeadline_case{"FramedRead.NoResponseReturnsWithinDeadline", [] { FramedRead__NoResponseReturnsWithinDeadline f; luban::testkit::run_fixture(f); }};

void FramedRead__NoResponseReturnsWithinDeadline::body_() {
    // Terminal answers neither OSC-11 nor DSR: must return bounded, not hang.
    auto t0 = std::chrono::steady_clock::now();
    auto buf = read_terminal_query_reply(rd(), std::chrono::milliseconds{150});
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    expect(lt(elapsed.count(), 600));  // bounded by the deadline (+slack)
    expect(!static_cast<bool>(parse_terminal_bg_is_light(buf).has_value()));
}

