// A log line is one line, written once.
//
// It used to be two or three separate writes -- prefix, optional context tag,
// message -- with no lock, while download worker threads and a 200ms progress
// redraw wrote to the same console. Anything landing between them stranded the
// `[xlings] ` prefix at the start of somebody else's line, which is what
// "换行很奇怪总是前面有缩进" describes: weird line breaks with a stray indent.
//
// These tests capture the real stdout/stderr at the descriptor, so they assert
// what a terminal would receive rather than what an injected sink was told.
import std;
import xlings.core.log;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace {

// What the code under test writes to the real stdout or stderr while `body` runs: the support's
// capture redirects the descriptor itself (not the FILE*, which the code writes to) and puts it
// back exactly as it was. The level is Info while it runs: these cases are about how a line that
// is written looks, and a case run before them in the same process may have set another level.
enum class Stream { out, err };
std::string capture(Stream stream, const std::function<void()>& body) {
    const auto level = xlings::log::get_level();
    xlings::log::set_level(xlings::log::Level::Info);
    if (stream == Stream::out) luban::testkit::capture_stdout(); else luban::testkit::capture_stderr();
    body();
    auto out = stream == Stream::out ? luban::testkit::captured_stdout() : luban::testkit::captured_stderr();
    xlings::log::set_level(level);
    return out;
}

std::vector<std::string> lines_of(std::string_view text) {
    std::vector<std::string> out;
    for (const auto part : std::views::split(text, '\n')) {
        out.emplace_back(part.begin(), part.end());
    }
    if (!out.empty() && out.back().empty()) out.pop_back();
    return out;
}

}  // namespace

UTest LogLine__SingleLineCarriesItsPrefix{"LogLine.SingleLineCarriesItsPrefix", [] {
    xlings::log::enable_color(false);
    xlings::log::clear_context();

    const auto out = capture(Stream::out, [] {
        xlings::log::info("hello {}", "world");
    });

    expect(fatal(eq(lines_of(out).size(), 1u)));
    expect(eq(lines_of(out)[0], "[xlings] hello world"));
}};

// The reported symptom, tested directly: an embedded newline used to put the
// second line at column 0 with no prefix, so a multi-line message read as
// ragged unattributed text. Continuations are now aligned under the message.
//
// The downloader's mirror-candidate list is a real multi-line message and was
// hand-indenting with "\n    " to compensate. This is that behaviour, done in
// one place for every caller.
UTest LogLine__ContinuationLinesAreIndentedToThePrefixWidth{"LogLine.ContinuationLinesAreIndentedToThePrefixWidth", [] {
    xlings::log::enable_color(false);
    xlings::log::clear_context();

    const auto out = capture(Stream::out, [] {
        xlings::log::info("candidates:\nhttps://a/x.tgz\nhttps://b/x.tgz");
    });

    const auto got = lines_of(out);
    expect(fatal(eq(got.size(), 3u)));
    expect(eq(got[0], "[xlings] candidates:"));
    // "[xlings] " is nine columns.
    expect(eq(got[1], "         https://a/x.tgz"));
    expect(eq(got[2], "         https://b/x.tgz"));
}};

UTest LogLine__ContextTagWidensTheIndent{"LogLine.ContextTagWidensTheIndent", [] {
    xlings::log::enable_color(false);
    xlings::log::set_context("gcc");

    const auto out = capture(Stream::out, [] {
        xlings::log::info("one\ntwo");
    });
    xlings::log::clear_context();

    const auto got = lines_of(out);
    expect(fatal(eq(got.size(), 2u)));
    expect(eq(got[0], "[xlings] [gcc] one"));
    expect(eq(got[1], "               two"));
}};

UTest LogLine__WarningsGoToStderrAsOneLine{"LogLine.WarningsGoToStderrAsOneLine", [] {
    xlings::log::enable_color(false);
    xlings::log::clear_context();

    const auto out = capture(Stream::err, [] {
        xlings::log::warn("careful: {}", 42);
    });

    expect(fatal(eq(lines_of(out).size(), 1u)));
    expect(eq(lines_of(out)[0], "[warn] careful: 42"));
}};

// Interleaving is the actual defect, so it gets an actual concurrency test.
//
// Many threads logging at once must produce whole lines: every line either
// starts with a known prefix or is a continuation indent. A torn line -- a
// prefix with another thread's message welded onto it -- is what the lock
// exists to prevent, and what this fails on.
UTest LogLine__ConcurrentLoggersDoNotTearEachOthersLines{"LogLine.ConcurrentLoggersDoNotTearEachOthersLines", [] {
    xlings::log::enable_color(false);
    xlings::log::clear_context();

    constexpr int kThreads = 8;
    constexpr int kPerThread = 40;

    const auto out = capture(Stream::out, [] {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([t] {
                for (int i = 0; i < kPerThread; ++i) {
                    xlings::log::info("thread-{}-message-{}", t, i);
                }
            });
        }
    });

    const auto got = lines_of(out);
    expect(fatal(eq(got.size(), static_cast<std::size_t>(kThreads * kPerThread))));
    for (const auto& line : got) {
        expect(fatal(static_cast<bool>(line.starts_with("[xlings] thread-"))))
            << "torn line: " << line;
        // Exactly one prefix per line. Two means one write landed inside
        // another, which is the bug in its original form.
        expect(eq(line.find("[xlings]", 1), std::string::npos))
            << "two prefixes on one line: " << line;
    }
}};

// A message that already ends in a newline must not gain a line of spaces.
//
// The indenter inserts the continuation indent after every '\n' it sees. On a
// trailing newline that produces a final line consisting only of spaces --
// invisible on a terminal, and trailing whitespace everywhere the output is
// captured. Found by re-reading the loop, not by any test failing.
UTest LogLine__TrailingNewlineDoesNotProduceALineOfSpaces{"LogLine.TrailingNewlineDoesNotProduceALineOfSpaces", [] {
    xlings::log::enable_color(false);
    xlings::log::clear_context();

    const auto out = capture(Stream::out, [] {
        xlings::log::info("done\n");
    });

    expect(eq(out, "[xlings] done\n"));
}};

// And the message keeps exactly one terminator either way.
UTest LogLine__MessageWithoutNewlineGetsExactlyOne{"LogLine.MessageWithoutNewlineGetsExactlyOne", [] {
    xlings::log::enable_color(false);
    xlings::log::clear_context();

    const auto out = capture(Stream::out, [] {
        xlings::log::info("done");
    });

    expect(eq(out, "[xlings] done\n"));
}};
