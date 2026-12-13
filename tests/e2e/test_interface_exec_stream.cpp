// `xlings interface subos_exec` streams a program's output as it is written (IFACE-EXEC-STREAM): this
// program, started as the program in a SubOS, writes before it ends and waits for the reader.
import luban.testkit;
import std;
import luban.platform;
import luban.platform.stream;
import nlohmann.json;

import mcpplibs.mwrap.libc;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace libc = mcpplibs::mwrap::libc::macros;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace ps = luban::platform::stream;

namespace {
struct FixtureProcess {
    FixtureProcess() {
        const auto* gate = std::getenv("XLINGS_STREAM_TEST_GATE");
        if (!gate || !*gate) return;
        std::fwrite("EARLY-OUT", 1, 9, libc::stdout());
        std::fflush(libc::stdout());
        std::fwrite("EARLY-ERR", 1, 9, libc::stderr());
        std::fflush(libc::stderr());
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!std::filesystem::exists(gate)) {
            if (std::chrono::steady_clock::now() >= until) std::exit(99);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const std::string binary(65536, '\xff');
        std::fwrite(binary.data(), 1, binary.size(), libc::stdout());
        std::fflush(libc::stdout());
        std::fwrite(binary.data(), 1, binary.size(), libc::stderr());
        std::fflush(libc::stderr());
        std::exit(7);
    }
} fixture;

struct Gate {
    std::string key, prior;
    explicit Gate(const std::filesystem::path& path) : Gate("XLINGS_STREAM_TEST_GATE", path.string()) {}
    Gate(std::string name, std::string value) : key(std::move(name)) {
        if (const auto* old = std::getenv(key.c_str())) prior = old;
        luban::platform::set_env_variable(key, value);
    }
    ~Gate() {
        if (prior.empty()) luban::platform::unset_env_variable(key);
        else luban::platform::set_env_variable(key, prior);
    }
};
}

E2E PlatformStream__RealSubosInterfaceFramesEarlyStreamsAndBinaryChunks{"PlatformStream.RealSubosInterfaceFramesEarlyStreamsAndBinaryChunks", tag{"area:interface"}, clause{"IFACE-EXEC-STREAM"}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("interface-stream");
    const auto created = home.xlings({"subos", "new", "box"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto gate_file = home.root() / "release-interface";
    const nlohmann::json arguments{{"name", "box"},
        {"argv", {luban::platform::get_executable_path().string()}},
        {"env", {{"XLINGS_STREAM_TEST_GATE", gate_file.string()}}}};
    const auto args_file = home.root() / "arguments.json";
    tk::write_file(args_file, arguments.dump());
    Gate selected_home{"XLINGS_HOME", home.dir().string()};
    Gate project{"XLINGS_PROJECT_DIR", ""};
    Gate subos{"XLINGS_ACTIVE_SUBOS", ""};
    const auto original = std::filesystem::current_path();
    struct Cwd {
        std::filesystem::path previous;
        ~Cwd() { std::error_code ignored; std::filesystem::current_path(previous, ignored); }
    } cwd{original};
    std::filesystem::current_path(home.root());
    std::string pending, outer_errors;
    bool early_out{}, early_err{}, binary{}, final{};
    int result_code{};
    const auto code = ps::run({tk::xlings_binary().string(), "interface", "subos_exec", "--args-file", args_file.string()},
        [&](std::string_view channel, std::string_view bytes) {
            if (channel == "stderr") { outer_errors.append(bytes); return; }
            pending.append(bytes);
            for (std::size_t newline; (newline = pending.find('\n')) != pending.npos;) {
                const auto event = nlohmann::json::parse(pending.substr(0, newline), nullptr, false);
                pending.erase(0, newline + 1);
                expect(fatal(static_cast<bool>(event.is_object())));
                if (event.value("kind", "") == "result") {
                    final = true;
                    result_code = event.value("exitCode", 0);
                }
                if (event.value("dataKind", "") != "subos_exec_output") continue;
                expect(!static_cast<bool>(final));
                const auto& payload = event.at("payload");
                if (payload.value("data", "").find("EARLY-OUT") != std::string::npos)
                    early_out = payload.value("stream", "") == "stdout";
                if (payload.value("data", "").find("EARLY-ERR") != std::string::npos)
                    early_err = payload.value("stream", "") == "stderr";
                binary = binary || payload.value("encoding", "") == "base64";
                if (early_out && early_err && !std::filesystem::exists(gate_file))
                    tk::write_file(gate_file, "the wire delivered both streams before completion");
            }
        });
    expect(eq(code, 7)) << outer_errors;
    expect(static_cast<bool>(early_out));
    expect(static_cast<bool>(early_err));
    expect(static_cast<bool>(binary));
    expect(static_cast<bool>(final));
    expect(eq(result_code, 7));
    expect(static_cast<bool>(pending.empty()));
}};
