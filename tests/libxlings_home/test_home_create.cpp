// A home made by a program that links libxlings, and one brought forward (design 2026-12-18 X4, the
// home group). A program of its own: a process holds one home, and this one makes it.
import std;
import mcpplibs.mtest;
import luban.platform;
import luban.testkit;
import libxlings;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

UTest LibxlingsHome__AHomeIsMadeWithItsIndexesAndBroughtForward{"LibxlingsHome.AHomeIsMadeWithItsIndexesAndBroughtForward", tag{"area:libxlings"}, clause{"LIBXLINGS-HOME-CREATE"}, [] {
    static_assert(libxlings::has_feature("home_create"));
    static_assert(libxlings::has_feature("home_upgrade"));
    auto fixture = tk::Home::isolated("libxlings-create");
    const auto index = fixture.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", R"LUA(
        package = {
            spec = '1', name = 'demo', type = 'package', archs = {'x86_64', 'aarch64'},
            description = 'a package of the home test', status = 'stable',
            xpm = {linux = {['1.0.0'] = {}}, macosx = {['1.0.0'] = {}}, windows = {['1.0.0'] = {}}}
        }
    )LUA");
    const auto root = fixture.root() / "made";
    expect(!static_cast<bool>(fs::exists(root)));

    // The primary index is a directory too: the test asks no network.
    const auto primary = fixture.root() / "primary";
    fs::create_directories(primary / "pkgs");
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    const std::vector<libxlings::IndexSource> indexes{
        {.name = "xim", .url = primary.generic_string(), .source = "git"},
        {.name = "fixture", .url = index.generic_string(), .source = "git"}};
    auto home = libxlings::Home::create(root, {.indexes = indexes, .mirror = "CN"});
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error().summary);
    expect(static_cast<bool>(fs::exists(root / ".xlings.json")));
    expect(static_cast<bool>(fs::is_directory(home->layout().environments / "default" / "bin")));
    auto scope = home->scope();
    expect(fatal(static_cast<bool>(scope)));
    expect(eq(*libxlings::index::mirror(*scope), std::string("CN")));
    auto status = libxlings::index::status(*scope, std::chrono::hours(1));
    expect(fatal(static_cast<bool>(status))) << (status ? "" : status.error().summary);
    expect(std::ranges::any_of(status->indexes, [](const auto& i) { return i.name == "fixture"; }));
    auto found = libxlings::index::find(*scope, "demo");
    expect(fatal(static_cast<bool>(found))) << (found ? "" : found.error().summary);
    expect(!found->empty());

    // Made again: the home that is there is brought forward and keeps what it has.
    tk::write_file(root / "data" / "kept-by-the-home", "x");
    auto again = libxlings::Home::create(root, {.indexes = indexes});
    expect(fatal(static_cast<bool>(again))) << (again ? "" : again.error().summary);
    expect(static_cast<bool>(fs::exists(root / "data" / "kept-by-the-home")));
    expect(eq(*libxlings::index::mirror(*scope), std::string("CN"))) << "a mirror not given is not changed";

    // The default index stated is the URL its name declares; stated again without it, the URL the
    // statement wrote is taken back and the home reads its default again.
    expect(tk::read_file(root / ".xlings.json").find("\"index-repo-stated\"") != std::string::npos);
    const std::vector<libxlings::IndexSource> without{{.name = "fixture", .url = index.generic_string(), .source = "git"}};
    auto third = libxlings::Home::create(root, {.indexes = without});
    expect(fatal(static_cast<bool>(third))) << (third ? "" : third.error().summary);
    const auto config = tk::read_file(root / ".xlings.json");
    expect(config.find(primary.generic_string()) == std::string::npos) << config;
    expect(config.find("\"index-repo-stated\"") == std::string::npos) << config;

    // A runtime that is in force already is not written: a build tool states it before each build.
    const auto stated = fs::last_write_time(root / ".xlings.json") - std::chrono::hours{1};
    fs::last_write_time(root / ".xlings.json", stated);
    auto pinned = libxlings::environment::pin_runtime(*scope, "glibc@latest");
    expect(fatal(static_cast<bool>(pinned))) << (pinned ? "" : pinned.error().summary);
    expect(fs::last_write_time(root / ".xlings.json") == stated) << "the home's configuration was written again";

    // A configuration whose settings are lost, as one the end of a machine left empty: opening says so and changes
    // nothing; made again, the home has its packages and environments, what the program states, and the file as
    // it was beside it. No person corrects a program's home.
    const auto written = tk::read_file(root / ".xlings.json");
    tk::write_file(root / ".xlings.json", "");
    auto refused = libxlings::Home::open(root);
    expect(fatal(!static_cast<bool>(refused))) << "a home without a readable configuration was opened";
    expect(eq(refused.error().code, std::string("libxlings.home_unreadable")));
    expect(eq(tk::read_file(root / ".xlings.json"), std::string{}));
    std::vector<std::string> warned;
    auto mended = libxlings::Home::create(root, {.indexes = without, .mirror = "CN"}, libxlings::Call{.observer = [&](const libxlings::Event& e) {
        if (const auto* line = std::get_if<libxlings::LogEvent>(&e); line && line->level == libxlings::LogLevel::warn) warned.push_back(line->message);
    }});
    expect(fatal(static_cast<bool>(mended))) << (mended ? "" : mended.error().summary);
    expect(std::ranges::any_of(warned, [](const auto& line) { return line.contains("; the old file is .xlings.json.corrupt-"); })) << "it is not said";
    const auto rebuilt = tk::read_file(root / ".xlings.json");
    expect(rebuilt.contains(index.generic_string())) << rebuilt;
    expect(rebuilt.contains("\"CN\"")) << rebuilt;
    expect(static_cast<bool>(libxlings::Home::open(root)));
    // A slip that takes no setting: the home is there, and the next change mends the file.
    tk::write_file(root / ".xlings.json", rebuilt.substr(0, rebuilt.rfind('}') - 1) + ",\n}\n");
    expect(static_cast<bool>(libxlings::Home::open(root)));
    tk::write_file(root / ".xlings.json", written);

    // A home another command is changing: the call hears that it waits, from its first step on, and nothing
    // is on the program's own output (2026-12-23, a line of the wait stood before the JSON of a build tool).
    luban::platform::FileLock other;
    std::string error;
    expect(fatal(other.acquire(root / ".xlings.lock", std::chrono::seconds{5}, {}, error))) << error;
    std::jthread done([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds{400});
        other.release();
    });
    std::vector<std::string> waits;
    const libxlings::Call call{.observer = [&](const libxlings::Event& e) {
        if (const auto* line = std::get_if<libxlings::LogEvent>(&e); line && line->passing) waits.push_back(line->message);
    }};
    tk::capture_stdout();
    tk::capture_stderr();
    auto waited = libxlings::Home::create(root, {.indexes = indexes}, call);
    const auto printed = tk::captured_stdout(), complained = tk::captured_stderr();
    expect(fatal(static_cast<bool>(waited))) << (waited ? "" : waited.error().summary);
    expect(eq(printed, std::string{}));
    expect(eq(complained, std::string{}));
    expect(fatal(!waits.empty())) << "the wait was not heard";
    expect(waits.front().starts_with("waiting for another command in this home")) << waits.front();
}};

// The wait for the state lock is bounded by the call's XLINGS_LOCK_TIMEOUT, from the first step that takes it
// (#801), and the variable is the call's: this program's environment does not have it afterwards.
UTest LibxlingsHome__TheCallsLockTimeoutBoundsTheWaitOfCreate{"LibxlingsHome.TheCallsLockTimeoutBoundsTheWaitOfCreate", tag{"area:libxlings"}, clause{"LIBXLINGS-HOME-CREATE"}, [] {
    // The home the case above claimed for this process, or a new one when this case runs alone.
    auto fixture = tk::Home::isolated("libxlings-create-timeout");
    const auto root = fixture.root() / "made";
    const std::vector<libxlings::IndexSource> indexes{{.name = "other", .url = fixture.root().generic_string(), .source = "git"}};
    fs::create_directories(root);

    luban::platform::FileLock other;
    std::string error;
    expect(fatal(other.acquire(root / ".xlings.lock", std::chrono::seconds{5}, {}, error))) << error;
    std::jthread done([&](std::stop_token stop) {   // released at last, so a wait without the bound ends too
        for (int i = 0; i < 300 && !stop.stop_requested(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds{100});
        other.release();
    });
    const auto started = std::chrono::steady_clock::now();
    const auto refused = libxlings::Home::create(root, {.indexes = indexes},
                                                 libxlings::Call{.variables = {{"XLINGS_LOCK_TIMEOUT", "1"}}});
    const auto took = std::chrono::steady_clock::now() - started;
    expect(!static_cast<bool>(refused)) << "the home was made while another command held it";
    expect(took < std::chrono::seconds{15}) << std::chrono::duration_cast<std::chrono::seconds>(took).count() << " s";
    expect(std::getenv("XLINGS_LOCK_TIMEOUT") == nullptr);
}};

// Here, where nothing is installed: a program that asked `claims` is one whose hooks run in a worker, which is it again.
UTest Libxlings__TheWorkerAndTheDoorAreValues{"Libxlings.TheWorkerAndTheDoorAreValues", tag{"area:libxlings"}, clause{"LIBXLINGS-WORKER"}, [] {
    static_assert(libxlings::has_feature("worker"));
    static_assert(libxlings::has_feature("home_door"));
    std::string program = "consumer", word = "__xpkg-worker", other = "install";
    char* worker[] = {program.data(), word.data(), nullptr};
    char* command[] = {program.data(), other.data(), nullptr};
    char* bare[] = {program.data(), nullptr};
    expect(libxlings::worker::claims(2, worker));
    expect(!libxlings::worker::claims(2, command));
    expect(!libxlings::worker::claims(1, bare));

    // A door that is no file is refused before anything is claimed: the process holds no home after.
    auto home = tk::Home::isolated("libxlings-door");
    auto opened = libxlings::Home::open(home.root(), {.door = home.root() / "no-door"});
    expect(fatal(!static_cast<bool>(opened)));
    expect(eq(opened.error().code, std::string("libxlings.invalid_input")));
}};
