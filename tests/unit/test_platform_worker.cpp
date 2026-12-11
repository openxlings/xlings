import std;
import xlings.platform;
import xlings.platform.worker;
import xlings.test.support;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;
namespace tk = xlings::test;
namespace worker = xlings::platform::worker;

UTest PlatformWorker__RecipeCaptureIncludesBothStreamsAndExecChildren{"PlatformWorker.RecipeCaptureIncludesBothStreamsAndExecChildren", [] {
    if constexpr (!tk::is_posix)
        skip((std::ostringstream{} << "fork-based child output test is POSIX only").str());
    auto home = tk::Home::isolated("worker-capture");
    const auto log = home.root() / "recipe.log";
    int code = -1;
    {
        worker::OutputCapture capture(log);
        std::cout << "recipe stdout\n";
        std::cerr << "recipe stderr\n";
        const auto pid = xlings::platform::fork_process();
        if (pid == 0) {
            (void)xlings::platform::exec_path(
                {"/bin/sh", "-c", "printf child_stdout; printf child_stderr >&2"}, home.env());
            xlings::platform::exit_now(127);
        }
        if (auto status = xlings::platform::wait_process(pid, true))
            code = xlings::platform::exit_code(*status);
    }
    expect(eq(code, 0));
    const auto text = tk::read_file(log);
    expect(ne(text.find("recipe stdout"), std::string::npos));
    expect(ne(text.find("recipe stderr"), std::string::npos));
    expect(ne(text.find("child_stdout"), std::string::npos));
    expect(ne(text.find("child_stderr"), std::string::npos));
    const auto next = home.root() / "next.log";
    {
        worker::OutputCapture capture(next);
        std::cout << "restored and recaptured\n";
    }
    expect(eq(tk::read_file(log), text));
    expect(eq(tk::read_file(next), "restored and recaptured\n"));
}};

UTest PlatformWorker__RefusesNonRegularLogsAndRestoresStreamsAfterCaptureFailure{"PlatformWorker.RefusesNonRegularLogsAndRestoresStreamsAfterCaptureFailure", [] {
    auto home = tk::Home::isolated("worker-log-type");
    const auto directory = home.root() / "directory";
    fs::create_directory(directory);
    expect(!static_cast<bool>(worker::prepare_log(directory)));
    expect(throws<std::runtime_error>([&] { worker::OutputCapture{directory}; }));
    const auto regular = home.root() / "regular.log";
    expect(static_cast<bool>(worker::prepare_log(regular)));
    {
        worker::OutputCapture capture(regular);
        std::cerr << "stderr still works\n";
    }
    expect(eq(tk::read_file(regular), "stderr still works\n"));
    if constexpr (tk::is_posix) {
        const auto sentinel = home.root() / "user-file";
        tk::write_file(sentinel, "never truncate");
        const auto link = home.root() / "link.log";
        fs::create_symlink(sentinel, link);
        expect(!static_cast<bool>(worker::prepare_log(link)));
        expect(!static_cast<bool>(worker::read_log(home.root(), "link.log")));
        expect(eq(tk::read_file(sentinel), "never truncate"));
        fs::remove(link);
        fs::create_symlink(home.root() / "missing-user-file", link);
        expect(!static_cast<bool>(worker::prepare_log(link)));
        expect(!static_cast<bool>(fs::exists(home.root() / "missing-user-file")));
    }
}};

UTest PlatformWorker__OwnedLogReadsRefuseTraversalAndNonRegularFiles{"PlatformWorker.OwnedLogReadsRefuseTraversalAndNonRegularFiles", [] {
    auto home = tk::Home::isolated("worker-log-read");
    tk::write_file(home.root() / "output.log", "diagnostic output");
    const auto text = worker::read_log(home.root(), "output.log");
    expect(fatal(static_cast<bool>(text))) << text.error();
    expect(eq(*text, "diagnostic output"));
    expect(!static_cast<bool>(worker::read_log(home.root(), "../output.log")));
    expect(!static_cast<bool>(worker::read_log(home.root(), "nested/output.log")));
    fs::create_directory(home.root() / "directory.log");
    expect(!static_cast<bool>(worker::read_log(home.root(), "directory.log")));
}};
