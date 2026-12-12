// tests/unit/test_runtime.cpp — profile generations, the event stream, capabilities, the task manager and
// their integration, plus subos GPU passthrough.
//
// Split out of the former single 12.7k-line test_main.cpp. Section order
// and contents are unchanged; only the file boundary is new.



import std;
import xlings.i18n;
import xlings.core.log;
import xlings.core.utils;
import xlings.ui;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.index;
import xlings.core.xim.catalog;
import xlings.core.xim.resolver;
import xlings.core.xim.downloader;
import xlings.core.xim.installer;
import xlings.core.xim.commands;
import xlings.core.xim.repo;
import xlings.core.xim.extract;
import mcpplibs.mwrap.libarchive;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.bindings;
import xlings.core.xvm.removal;
import xlings.core.xvm.registration;
import xlings.core.xvm.errors;
import xlings.core.xvm.inspect;
import xlings.core.xvm.lock;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.shim;
import xlings.core.xvm.commands;
import xlings.core.compact;
import xlings.core.config;
import xlings.core.home_config;
import xlings.platform;
import xlings.libs.json;
import xlings.core.xself;
import xlings.core.profile;
import xlings.subos.gpu;
import luban.hostdoor.host;
import xlings.core.xim.downloader;
import xlings.runtime;
import xlings.capabilities;
import xlings.libs.tinyhttps;
import xlings.libs.sha256;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import mcpplibs.cmdline;

import mcpplibs.os;
import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace cap = xlings::test::cap;
// `prompt()` returns a variant of three outcomes (see EventStream::Outcome).
// These tests are about the round trip and not about the variant, so the value
// is pulled out once here.
static std::string chosen_or_empty_(const xlings::EventStream::Outcome& o) {
    if (auto* c = std::get_if<xlings::EventStream::Chosen>(&o)) return c->value;
    return {};
}

namespace {

struct ScopedEnvVar {
    std::string name;
    bool had_prev{false};
    std::string prev_value;

    ScopedEnvVar(std::string_view key, std::string_view value) : name(key) {
        if (auto* prev = std::getenv(name.c_str())) {
            had_prev = true;
            prev_value = prev;
        }
        set(value);
    }

    ~ScopedEnvVar() {
        if (had_prev) set(prev_value);
        else set("");
    }

    void set(std::string_view value) {
        xlings::platform::set_env_variable(name, std::string(value));
    }
};

std::optional<std::filesystem::path> find_pkgindex_repo() {
    namespace fs = std::filesystem;

    if (auto env = std::getenv("XIM_PKGINDEX_DIR")) {
        fs::path path(env);
        if (fs::exists(path / "pkgs")) return path;
    }

    const std::vector<fs::path> candidates = {
        fs::current_path() / "tests/fixtures/xim-pkgindex",
        fs::current_path() / "../xim-pkgindex",
        fs::current_path() / "../d2learn/xim-pkgindex",
        fs::current_path() / "../../xim-pkgindex",
        fs::current_path() / "../../d2learn/xim-pkgindex",
    };

    for (auto& path : candidates) {
        std::error_code ec;
        if (fs::exists(path / "pkgs", ec)) return fs::weakly_canonical(path, ec);
    }

    return std::nullopt;
}

std::optional<std::filesystem::path> find_fixture_repo(std::string_view name) {
    namespace fs = std::filesystem;

    const std::vector<fs::path> candidates = {
        fs::current_path() / "tests/fixtures" / name,
        fs::current_path() / "../../tests/fixtures" / name,
    };
    for (auto& path : candidates) {
        std::error_code ec;
        if (fs::exists(path / "pkgs", ec)) {
            return fs::weakly_canonical(path, ec);
        }
    }
    return std::nullopt;
}

}  // namespace

// ============================================================
// Profile generation tests
// ============================================================

struct ProfileTest {
    std::filesystem::path testDir_;

    void SetUp() {
        testDir_ = std::filesystem::temp_directory_path() / "xlings_profile_test";
        std::filesystem::create_directories(testDir_);
    }

    void TearDown() {
        std::error_code ec;
        std::filesystem::remove_all(testDir_, ec);
    }
};

struct ProfileTest__LoadCurrentEmpty : ProfileTest { void body_(); };

UTest ProfileTest__LoadCurrentEmpty_case{"ProfileTest.LoadCurrentEmpty", [] { ProfileTest__LoadCurrentEmpty f; xlings::test::run_fixture(f); }};

void ProfileTest__LoadCurrentEmpty::body_() {
    // No profile file → returns generation 0
    auto gen = xlings::profile::load_current(testDir_);
    expect(eq(gen.number, 0));
    expect(static_cast<bool>(gen.packages.empty()));
}

struct ProfileTest__CommitAndLoadRoundTrip : ProfileTest { void body_(); };

UTest ProfileTest__CommitAndLoadRoundTrip_case{"ProfileTest.CommitAndLoadRoundTrip", [] { ProfileTest__CommitAndLoadRoundTrip f; xlings::test::run_fixture(f); }};

void ProfileTest__CommitAndLoadRoundTrip::body_() {
    std::map<std::string, std::string> packages = {
        {"gcc", "15.1.0"},
        {"node", "22.0.0"},
    };
    int rc = xlings::profile::commit(testDir_, packages, "install gcc+node");
    expect(eq(rc, 0));

    auto gen = xlings::profile::load_current(testDir_);
    expect(eq(gen.number, 1));
    expect(eq(gen.packages.size(), 2u));
    expect(eq(gen.packages["gcc"], "15.1.0"));
    expect(eq(gen.packages["node"], "22.0.0"));

    // Second commit
    packages["python"] = "3.12.0";
    rc = xlings::profile::commit(testDir_, packages, "add python");
    expect(eq(rc, 0));

    gen = xlings::profile::load_current(testDir_);
    expect(eq(gen.number, 2));
    expect(eq(gen.packages.size(), 3u));
}

struct ProfileTest__ListGenerations : ProfileTest { void body_(); };

UTest ProfileTest__ListGenerations_case{"ProfileTest.ListGenerations", [] { ProfileTest__ListGenerations f; xlings::test::run_fixture(f); }};

void ProfileTest__ListGenerations::body_() {
    std::map<std::string, std::string> p1 = {{"gcc", "15.1.0"}};
    std::map<std::string, std::string> p2 = {{"gcc", "15.1.0"}, {"node", "22.0.0"}};

    xlings::profile::commit(testDir_, p1, "install gcc");
    xlings::profile::commit(testDir_, p2, "add node");

    auto gens = xlings::profile::list_generations(testDir_);
    expect(eq(gens.size(), 2u));
    expect(eq(gens[0].number, 1));
    expect(eq(gens[0].packages.size(), 1u));
    expect(eq(gens[1].number, 2));
    expect(eq(gens[1].packages.size(), 2u));
}

struct ProfileTest__Rollback : ProfileTest { void body_(); };

UTest ProfileTest__Rollback_case{"ProfileTest.Rollback", [] { ProfileTest__Rollback f; xlings::test::run_fixture(f); }};

void ProfileTest__Rollback::body_() {
    std::map<std::string, std::string> p1 = {{"gcc", "15.1.0"}};
    std::map<std::string, std::string> p2 = {{"gcc", "15.1.0"}, {"node", "22.0.0"}};

    xlings::profile::commit(testDir_, p1, "install gcc");
    xlings::profile::commit(testDir_, p2, "add node");

    auto selection = xlings::profile::rollback(testDir_, 1);
    expect(fatal(static_cast<bool>(selection.has_value()))) << selection.error();

    // rollback hands the selection back so the caller can apply it through
    // the real switch path. Returning it *is* the fix: this used to write a
    // .workspace.xvm.yaml that nothing read, so no version ever moved.
    expect(fatal(eq(selection->size(), 1u)));
    expect(eq(selection->at("gcc"), "15.1.0"));

    auto gen = xlings::profile::load_current(testDir_);
    expect(eq(gen.number, 1));
    expect(eq(gen.packages.size(), 1u));
    expect(eq(gen.packages["gcc"], "15.1.0"));
}

struct ProfileTest__RollbackToGenerationZeroSelectsNothing : ProfileTest { void body_(); };

UTest ProfileTest__RollbackToGenerationZeroSelectsNothing_case{"ProfileTest.RollbackToGenerationZeroSelectsNothing", [] { ProfileTest__RollbackToGenerationZeroSelectsNothing f; xlings::test::run_fixture(f); }};

void ProfileTest__RollbackToGenerationZeroSelectsNothing::body_() {
    xlings::profile::commit(testDir_, {{"gcc", "15.1.0"}}, "install gcc");
    auto selection = xlings::profile::rollback(testDir_, 0);
    expect(fatal(static_cast<bool>(selection.has_value()))) << selection.error();
    expect(static_cast<bool>(selection->empty()));
    expect(eq(xlings::profile::load_current(testDir_).number, 0));
}

struct ProfileTest__RollbackNoLongerWritesTheUnreadWorkspaceYaml : ProfileTest { void body_(); };

UTest ProfileTest__RollbackNoLongerWritesTheUnreadWorkspaceYaml_case{"ProfileTest.RollbackNoLongerWritesTheUnreadWorkspaceYaml", [] { ProfileTest__RollbackNoLongerWritesTheUnreadWorkspaceYaml f; xlings::test::run_fixture(f); }};

void ProfileTest__RollbackNoLongerWritesTheUnreadWorkspaceYaml::body_() {
    // It recorded the intent here and stopped. Nothing in the tree read the
    // file, which is exactly why `profile rollback` changed no versions.
    xlings::profile::commit(testDir_, {{"gcc", "15.1.0"}}, "install gcc");
    expect(fatal(static_cast<bool>(xlings::profile::rollback(testDir_, 1).has_value())));
    expect(!static_cast<bool>(std::filesystem::exists(
        testDir_ / "xvm" / ".workspace.xvm.yaml")));
}

struct ProfileTest__RollbackNonexistentFails : ProfileTest { void body_(); };

UTest ProfileTest__RollbackNonexistentFails_case{"ProfileTest.RollbackNonexistentFails", [] { ProfileTest__RollbackNonexistentFails f; xlings::test::run_fixture(f); }};

void ProfileTest__RollbackNonexistentFails::body_() {
    auto selection = xlings::profile::rollback(testDir_, 99);
    expect(fatal(!static_cast<bool>(selection.has_value())));
    expect(ne(selection.error().find("99"), std::string::npos))
        << "the error has to name the generation: " << selection.error();
}

struct ProfileTest__FindSubosReferencingEmpty : ProfileTest { void body_(); };

UTest ProfileTest__FindSubosReferencingEmpty_case{"ProfileTest.FindSubosReferencingEmpty", [] { ProfileTest__FindSubosReferencingEmpty f; xlings::test::run_fixture(f); }};

void ProfileTest__FindSubosReferencingEmpty::body_() {
    // No subos dir → empty result
    auto refs = xlings::profile::find_subos_referencing(testDir_, "gcc");
    expect(static_cast<bool>(refs.empty()));
}

// ── who still pins a specific version ───────────────────────────────
//
// `remove` keeps a payload alive when ANY other subos still references the
// exact version being removed (installer.cppm's stillReferenced branch), and
// then reports the same "removed" as a real removal. Naming those subos is
// what turns that message from a lie into a next step — but only if the
// answer is version-exact: find_subos_referencing() matches the target name
// alone, so on a multi-version home it names subos that pin a DIFFERENT
// version and cannot explain why this one was kept.
namespace {

void write_subos_ws_(const std::filesystem::path& home,
                     const std::string& name,
                     const std::string& json) {
    auto dir = home / "subos" / name;
    std::filesystem::create_directories(dir);
    std::ofstream(dir / ".xlings.json") << json;
}

} // namespace

struct ProfileTest__FindSubosPinningVersionNamesOnlyTheMatchingVersion : ProfileTest { void body_(); };

UTest ProfileTest__FindSubosPinningVersionNamesOnlyTheMatchingVersion_case{"ProfileTest.FindSubosPinningVersionNamesOnlyTheMatchingVersion", [] { ProfileTest__FindSubosPinningVersionNamesOnlyTheMatchingVersion f; xlings::test::run_fixture(f); }};

void ProfileTest__FindSubosPinningVersionNamesOnlyTheMatchingVersion::body_() {
    write_subos_ws_(testDir_, "dev",
        R"({"workspace":{"glibc":{"active":"2.39","installed":["2.39"]}}})");
    write_subos_ws_(testDir_, "old",
        R"({"workspace":{"glibc":{"active":"2.35","installed":["2.35"]}}})");

    auto refs = xlings::profile::find_subos_pinning_version(
        testDir_, "glibc", "2.39");

    expect(fatal(eq(refs.size(), 1u)));
    expect(eq(refs[0], "dev"));
}

// A subos that merely has the version in installed[] (opted in, not active)
// pins the payload just as hard — the removal path counts both.
struct ProfileTest__FindSubosPinningVersionCountsInstalledNotJustActive : ProfileTest { void body_(); };

                                                                            
                                                                
UTest ProfileTest__FindSubosPinningVersionCountsInstalledNotJustActive_case{"ProfileTest.FindSubosPinningVersionCountsInstalledNotJustActive", [] { ProfileTest__FindSubosPinningVersionCountsInstalledNotJustActive f; xlings::test::run_fixture(f); }};

                                                                            
                                                                
void ProfileTest__FindSubosPinningVersionCountsInstalledNotJustActive::body_() {
    write_subos_ws_(testDir_, "dev",
        R"({"workspace":{"glibc":{"active":"2.35","installed":["2.35","2.39"]}}})");

    auto refs = xlings::profile::find_subos_pinning_version(
        testDir_, "glibc", "2.39");

    expect(fatal(eq(refs.size(), 1u)));
    expect(eq(refs[0], "dev"));
}

// Stored values are namespaced for non-primary index repos; the removal path
// strips the namespace before comparing, so this must agree with it or the
// message would omit a subos that really is holding the payload.
struct ProfileTest__FindSubosPinningVersionMatchesNamespacedStoredValues : ProfileTest { void body_(); };

                                                                             
                                                                           
                                                                 
UTest ProfileTest__FindSubosPinningVersionMatchesNamespacedStoredValues_case{"ProfileTest.FindSubosPinningVersionMatchesNamespacedStoredValues", [] { ProfileTest__FindSubosPinningVersionMatchesNamespacedStoredValues f; xlings::test::run_fixture(f); }};

                                                                             
                                                                           
                                                                 
void ProfileTest__FindSubosPinningVersionMatchesNamespacedStoredValues::body_() {
    write_subos_ws_(testDir_, "dev",
        R"({"workspace":{"mcpp":{"active":"local:0.0.1","installed":["local:0.0.1"]}}})");

    auto refs = xlings::profile::find_subos_pinning_version(
        testDir_, "mcpp", "0.0.1");

    expect(fatal(eq(refs.size(), 1u)));
    expect(eq(refs[0], "dev"));
}

struct ProfileTest__FindSubosPinningVersionIsEmptyWhenNobodyPinsIt : ProfileTest { void body_(); };

UTest ProfileTest__FindSubosPinningVersionIsEmptyWhenNobodyPinsIt_case{"ProfileTest.FindSubosPinningVersionIsEmptyWhenNobodyPinsIt", [] { ProfileTest__FindSubosPinningVersionIsEmptyWhenNobodyPinsIt f; xlings::test::run_fixture(f); }};

void ProfileTest__FindSubosPinningVersionIsEmptyWhenNobodyPinsIt::body_() {
    write_subos_ws_(testDir_, "dev",
        R"({"workspace":{"glibc":{"active":"2.35","installed":["2.35"]}}})");

    expect(static_cast<bool>(xlings::profile::find_subos_pinning_version(
        testDir_, "glibc", "2.39").empty()));
}

// ============================================================
// Log system extended tests
// ============================================================
UTest LogTest__GetLevelReturnsSetValue{"LogTest.GetLevelReturnsSetValue", [] {
    xlings::log::set_level(xlings::log::Level::Debug);
    expect(eq(xlings::log::get_level(), xlings::log::Level::Debug));

    xlings::log::set_level(xlings::log::Level::Warn);
    expect(eq(xlings::log::get_level(), xlings::log::Level::Warn));

    // Restore
    xlings::log::set_level(xlings::log::Level::Info);
}};

UTest LogTest__LevelStringMatchesLevel{"LogTest.LevelStringMatchesLevel", [] {
    xlings::log::set_level(xlings::log::Level::Debug);
    expect(eq(xlings::log::level_string(), "debug"));

    xlings::log::set_level(xlings::log::Level::Info);
    expect(eq(xlings::log::level_string(), "info"));

    xlings::log::set_level(xlings::log::Level::Warn);
    expect(eq(xlings::log::level_string(), "warn"));

    xlings::log::set_level(xlings::log::Level::Error);
    expect(eq(xlings::log::level_string(), "error"));

    // Restore
    xlings::log::set_level(xlings::log::Level::Info);
}};

UTest LogTest__EnableColorToggle{"LogTest.EnableColorToggle", [] {
    // Should not crash and should be toggleable
    xlings::log::enable_color(false);
    xlings::log::info("no color test");
    xlings::log::enable_color(true);
    xlings::log::info("color test");
}};

UTest LogTest__LevelFiltering{"LogTest.LevelFiltering", [] {
    namespace fs = std::filesystem;
    // Use a unique file name to avoid conflicts with other log tests
    auto tmpFile = fs::temp_directory_path() / "xlings_test_log_filter2.txt";
    std::error_code ec;
    fs::remove(tmpFile, ec);

    // Save and restore level around test
    auto savedLevel = xlings::log::get_level();

    xlings::log::set_level(xlings::log::Level::Warn);
    xlings::log::set_file(tmpFile);

    xlings::log::debug("should_not_appear_debug");
    xlings::log::info("should_not_appear_info");
    xlings::log::warn("warn_visible");
    xlings::log::error("error_visible");

    // Close the log file before reading
    xlings::log::set_file("");

    // Read and verify
    std::ifstream f(tmpFile);
    if (!f.is_open()) {
        // On some platforms the file might not be created if ofstream has issues
        // Skip rather than fail hard
        xlings::log::set_level(savedLevel);
        skip((std::ostringstream{} << "Could not open log file for reading").str());
    }
    std::string content((std::istreambuf_iterator<char>(f)),
                        std::istreambuf_iterator<char>());
    f.close();

    expect(eq(content.find("should_not_appear"), std::string::npos));
    expect(ne(content.find("warn_visible"), std::string::npos));
    expect(ne(content.find("error_visible"), std::string::npos));

    fs::remove(tmpFile, ec);
    xlings::log::set_level(savedLevel);
}};

// ═══════════════════════════════════════════════════════════════
//  EventStream tests
// ═══════════════════════════════════════════════════════════════
UTest Event__ProgressEventConstruction{"Event.ProgressEventConstruction", [] {
    xlings::ProgressEvent e{
        .phase = "downloading",
        .percent = 0.5f,
        .message = "Downloading gcc-15..."
    };
    expect(eq(e.phase, "downloading"));
    expect(near(e.percent, 0.5f, 1e-9));
    expect(eq(e.message, "Downloading gcc-15..."));
}};

UTest Event__PromptEventConstruction{"Event.PromptEventConstruction", [] {
    xlings::PromptEvent e{
        .id = "p1",
        .question = "Override existing?",
        .options = {"y", "n"},
        .defaultValue = "n"
    };
    expect(eq(e.id, "p1"));
    expect(eq(e.options.size(), 2));
    expect(eq(e.defaultValue, "n"));
}};

UTest Event__VariantHoldsTypes{"Event.VariantHoldsTypes", [] {
    xlings::Event ev = xlings::LogEvent{xlings::LogLevel::info, "hello"};
    expect(static_cast<bool>(std::holds_alternative<xlings::LogEvent>(ev)));

    ev = xlings::ErrorEvent{.code = xlings::ErrorCode::Network,
                             .message = "fail", .recoverable = true};
    auto& err = std::get<xlings::ErrorEvent>(ev);
    expect(static_cast<bool>(err.code == xlings::ErrorCode::Network));
    expect(static_cast<bool>(err.recoverable));
}};

UTest Event__CompletedEvent{"Event.CompletedEvent", [] {
    xlings::Event ev = xlings::CompletedEvent{.success = true, .summary = "done"};
    auto& c = std::get<xlings::CompletedEvent>(ev);
    expect(static_cast<bool>(c.success));
}};

UTest Event__DataEvent{"Event.DataEvent", [] {
    xlings::Event ev = xlings::DataEvent{.kind = "search_results", .json = R"({"count":3})"};
    auto& d = std::get<xlings::DataEvent>(ev);
    expect(eq(d.kind, "search_results"));
}};

// ============================================================
// EventStream tests
// ============================================================
UTest EventStream__EmitAndConsume{"EventStream.EmitAndConsume", [] {
    xlings::EventStream stream;
    std::vector<xlings::Event> received;

    stream.on_event([&](const xlings::Event& e) {
        received.push_back(e);
    });

    stream.emit(xlings::LogEvent{xlings::LogLevel::info, "hello"});
    stream.emit(xlings::ProgressEvent{"downloading", 0.5f, "..."});

    expect(fatal(eq(received.size(), 2)));
    expect(static_cast<bool>(std::holds_alternative<xlings::LogEvent>(received[0])));
    expect(static_cast<bool>(std::holds_alternative<xlings::ProgressEvent>(received[1])));
}};

UTest EventStream__MultipleConsumers{"EventStream.MultipleConsumers", [] {
    xlings::EventStream stream;
    int count_a = 0, count_b = 0;

    stream.on_event([&](const xlings::Event&) { ++count_a; });
    stream.on_event([&](const xlings::Event&) { ++count_b; });

    stream.emit(xlings::LogEvent{xlings::LogLevel::info, "test"});

    expect(eq(count_a, 1));
    expect(eq(count_b, 1));
}};

UTest EventStream__PromptAndRespond{"EventStream.PromptAndRespond", [] {
    xlings::EventStream stream;
    std::string captured_question;

    stream.on_event([&](const xlings::Event& e) {
        if (auto* p = std::get_if<xlings::PromptEvent>(&e)) {
            captured_question = p->question;
            stream.respond(p->id, "y");
        }
    });

    auto answer = chosen_or_empty_(stream.prompt({
        .id = "p1",
        .question = "Override?",
        .options = {"y", "n"},
        .defaultValue = "n"
    }));

    expect(eq(captured_question, "Override?"));
    expect(eq(answer, "y"));
}};

UTest EventStream__PromptDefaultOnEmpty{"EventStream.PromptDefaultOnEmpty", [] {
    xlings::EventStream stream;

    stream.on_event([&](const xlings::Event& e) {
        if (auto* p = std::get_if<xlings::PromptEvent>(&e)) {
            stream.respond(p->id, p->defaultValue);
        }
    });

    auto answer = chosen_or_empty_(stream.prompt({
        .id = "p2",
        .question = "Continue?",
        .options = {},
        .defaultValue = "yes"
    }));
    expect(eq(answer, "yes"));
}};

UTest EventStream__PromptBlocksUntilRespond{"EventStream.PromptBlocksUntilRespond", [] {
    xlings::EventStream stream;
    std::atomic<bool> promptReturned { false };
    std::string answer;

    stream.on_event([](const xlings::Event&) {});

    std::thread taskThread([&] {
        answer = chosen_or_empty_(stream.prompt({
            .id = "p_async",
            .question = "Confirm?",
            .options = {"y", "n"},
            .defaultValue = "n"
        }));
        promptReturned.store(true);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    expect(!static_cast<bool>(promptReturned.load()));

    stream.respond("p_async", "confirmed");

    taskThread.join();
    expect(static_cast<bool>(promptReturned.load()));
    expect(eq(answer, "confirmed"));
}};

UTest EventStream__ConcurrentPromptsFromMultipleTasks{"EventStream.ConcurrentPromptsFromMultipleTasks", [] {
    xlings::EventStream stream;
    std::string answer1, answer2;

    stream.on_event([](const xlings::Event&) {});

    std::thread t1([&] {
        answer1 = chosen_or_empty_(stream.prompt({.id = "pa", .question = "Q1"}));
    });
    std::thread t2([&] {
        answer2 = chosen_or_empty_(stream.prompt({.id = "pb", .question = "Q2"}));
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    stream.respond("pb", "ans_b");
    stream.respond("pa", "ans_a");

    t1.join();
    t2.join();

    expect(eq(answer1, "ans_a"));
    expect(eq(answer2, "ans_b"));
}};

// ============================================================
// ─── Mock Capabilities for testing ───
// ============================================================

namespace {

class MockSearchCapability : public xlings::capability::Capability {
public:
    auto spec() const -> xlings::capability::CapabilitySpec override {
        return {
            .name = "search_packages",
            .description = "Search for packages",
            .inputSchema = R"({"type":"object","properties":{"query":{"type":"string"}}})",
            .outputSchema = R"({"type":"object","properties":{"results":{"type":"array"}}})",
            .destructive = false,
            .asyncCapable = true
        };
    }

    auto execute(xlings::capability::Params params,
                 xlings::EventStream& stream) -> xlings::capability::Result override {
        stream.emit(xlings::LogEvent{xlings::LogLevel::info, "Searching..."});
        stream.emit(xlings::DataEvent{.kind = "search_results", .json = R"({"results":["gcc","g++"]})"});
        stream.emit(xlings::CompletedEvent{.success = true, .summary = "Found 2 packages"});
        return R"({"count":2})";
    }
};

class MockInstallCapability : public xlings::capability::Capability {
public:
    auto spec() const -> xlings::capability::CapabilitySpec override {
        return {
            .name = "install_package",
            .description = "Install a package",
            .inputSchema = R"({"type":"object","properties":{"name":{"type":"string"}}})",
            .outputSchema = R"({"type":"object","properties":{"status":{"type":"string"}}})",
            .destructive = true,
            .asyncCapable = true
        };
    }

    auto execute(xlings::capability::Params params,
                 xlings::EventStream& stream) -> xlings::capability::Result override {
        stream.emit(xlings::ProgressEvent{"installing", 0.5f, "Installing..."});
        auto answer = chosen_or_empty_(stream.prompt({
            .id = "confirm_install",
            .question = "Proceed with install?",
            .options = {"y", "n"},
            .defaultValue = "y"
        }));
        if (answer == "n") {
            return R"({"status":"cancelled"})";
        }
        stream.emit(xlings::CompletedEvent{.success = true, .summary = "Installed"});
        return R"({"status":"ok"})";
    }
};

}  // anonymous namespace

// ============================================================
// ─── Capability Tests ───
// ============================================================
UTest Capability__RegistryRegisterAndGet{"Capability.RegistryRegisterAndGet", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockSearchCapability>());
    reg.register_capability(std::make_unique<MockInstallCapability>());

    auto* search = reg.get("search_packages");
    expect(fatal(ne(search, nullptr)));
    expect(eq(search->spec().name, "search_packages"));
    expect(!static_cast<bool>(search->spec().destructive));

    auto* install = reg.get("install_package");
    expect(fatal(ne(install, nullptr)));
    expect(static_cast<bool>(install->spec().destructive));

    expect(eq(reg.get("nonexistent"), nullptr));
}};

UTest Capability__RegistryListAll{"Capability.RegistryListAll", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockSearchCapability>());
    reg.register_capability(std::make_unique<MockInstallCapability>());

    auto specs = reg.list_all();
    expect(eq(specs.size(), 2));
}};

UTest Capability__ExecuteWithEventStream{"Capability.ExecuteWithEventStream", [] {
    xlings::EventStream stream;
    std::vector<xlings::Event> events;
    stream.on_event([&](const xlings::Event& e) { events.push_back(e); });

    MockSearchCapability search;
    auto result = search.execute(R"({"query":"gcc"})", stream);

    expect(fatal(eq(events.size(), 3)));
    expect(static_cast<bool>(std::holds_alternative<xlings::LogEvent>(events[0])));
    expect(static_cast<bool>(std::holds_alternative<xlings::DataEvent>(events[1])));
    expect(static_cast<bool>(std::holds_alternative<xlings::CompletedEvent>(events[2])));
    expect(eq(result, R"({"count":2})"));
}};

UTest Capability__ExecuteWithPrompt{"Capability.ExecuteWithPrompt", [] {
    xlings::EventStream stream;
    stream.on_event([&](const xlings::Event& e) {
        if (auto* p = std::get_if<xlings::PromptEvent>(&e)) {
            stream.respond(p->id, "y");
        }
    });

    MockInstallCapability install;
    auto result = install.execute(R"({"name":"gcc"})", stream);
    expect(eq(result, R"({"status":"ok"})"));
}};

UTest Capability__ExecutePromptCancelled{"Capability.ExecutePromptCancelled", [] {
    xlings::EventStream stream;
    stream.on_event([&](const xlings::Event& e) {
        if (auto* p = std::get_if<xlings::PromptEvent>(&e)) {
            stream.respond(p->id, "n");
        }
    });

    MockInstallCapability install;
    auto result = install.execute(R"({"name":"gcc"})", stream);
    expect(eq(result, R"({"status":"cancelled"})"));
}};

// ============================================================
// ─── TaskManager Tests ───
// ============================================================

// ── bounded waits ────────────────────────────────────────────────────
//
// These tests poll a worker thread, and every one of them used the same
// literal: 100 iterations of 10ms. On a two-core Windows runner under load
// that one second ran out, `TaskManager.PromptHandling` went red on main with
// the SAME commit that was green on its PR branch, and the failure skipped
// every E2E step behind it.
//
// The budget is not the assertion. What is being tested is "the task reaches
// this state", not "it reaches it inside one second" -- so the wait is
// generous and the diagnostic, not the duration, is what a timeout produces.
// A wall-clock deadline rather than an iteration count, because the thing
// that makes a loaded runner slow also makes each iteration longer.
//
// XLINGS_TEST_WAIT_MS overrides it, for a test that wants to prove a timeout.
namespace {

std::chrono::milliseconds test_wait_budget() {
    if (const char* env = std::getenv("XLINGS_TEST_WAIT_MS")) {
        if (auto v = std::atoi(env); v > 0) return std::chrono::milliseconds(v);
    }
    return std::chrono::seconds(30);
}

// Poll until `pred()` or the budget runs out. Returns whether it happened.
template <class Pred>
bool wait_until_(Pred pred) {
    const auto deadline = std::chrono::steady_clock::now() + test_wait_budget();
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

std::string status_name_(xlings::task::TaskStatus s) {
    using S = xlings::task::TaskStatus;
    switch (s) {
        case S::pending:        return "pending";
        case S::running:        return "running";
        case S::waiting_prompt: return "waiting_prompt";
        case S::completed:      return "completed";
        case S::failed:         return "failed";
        case S::cancelled:      return "cancelled";
    }
    return "?";
}

}  // namespace

UTest TaskManager__SubmitAndComplete{"TaskManager.SubmitAndComplete", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockSearchCapability>());

    xlings::task::TaskManager tm { reg };
    auto tid = tm.submit("search_packages", R"({"query":"gcc"})");
    expect(!static_cast<bool>(tid.empty()));

    wait_until_([&] {
        return tm.info(tid).status == xlings::task::TaskStatus::completed;
    });

    auto taskInfo = tm.info(tid);
    expect(eq(taskInfo.status, xlings::task::TaskStatus::completed))
        << "stuck in " << status_name_(taskInfo.status);
    expect(eq(taskInfo.capabilityName, "search_packages"));
}};

UTest TaskManager__EventsRetrieval{"TaskManager.EventsRetrieval", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockSearchCapability>());

    xlings::task::TaskManager tm { reg };
    auto tid = tm.submit("search_packages", R"({"query":"gcc"})");

    wait_until_([&] {
        return tm.info(tid).status == xlings::task::TaskStatus::completed;
    });

    auto evts = tm.events(tid);
    expect(ge(evts.size(), 3));  // LogEvent + DataEvent + CompletedEvent

    auto evts2 = tm.events(tid, evts.size());
    expect(eq(evts2.size(), 0));
}};

UTest TaskManager__PromptHandling{"TaskManager.PromptHandling", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockInstallCapability>());

    xlings::task::TaskManager tm { reg };
    auto tid = tm.submit("install_package", R"({"name":"gcc"})");

    bool foundPrompt { false };
    std::string promptId;
    wait_until_([&] {
        if (tm.info(tid).status != xlings::task::TaskStatus::waiting_prompt)
            return false;
        for (auto& rec : tm.events(tid)) {
            if (auto* p = std::get_if<xlings::PromptEvent>(&rec.event)) {
                promptId = p->id;
                foundPrompt = true;
            }
        }
        return true;
    });

    expect(fatal(static_cast<bool>(foundPrompt)))
        << "never reached waiting_prompt; last status "
        << status_name_(tm.info(tid).status);
    tm.respond(tid, promptId, "y");

    wait_until_([&] {
        return tm.info(tid).status == xlings::task::TaskStatus::completed;
    });

    expect(eq(tm.info(tid).status, xlings::task::TaskStatus::completed))
        << "responded to prompt " << promptId << " but the task stayed in "
        << status_name_(tm.info(tid).status);
}};

UTest TaskManager__ConcurrentTasks{"TaskManager.ConcurrentTasks", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockSearchCapability>());

    xlings::task::TaskManager tm { reg };
    auto t1 = tm.submit("search_packages", R"({})");
    auto t2 = tm.submit("search_packages", R"({})");
    auto t3 = tm.submit("search_packages", R"({})");

    wait_until_([&] { return !tm.has_active_tasks(); });

    expect(!static_cast<bool>(tm.has_active_tasks()));
    expect(eq(tm.info(t1).status, xlings::task::TaskStatus::completed));
    expect(eq(tm.info(t2).status, xlings::task::TaskStatus::completed));
    expect(eq(tm.info(t3).status, xlings::task::TaskStatus::completed));
}};

UTest TaskManager__InfoAll{"TaskManager.InfoAll", [] {
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockSearchCapability>());

    xlings::task::TaskManager tm { reg };
    tm.submit("search_packages", R"({})");
    tm.submit("search_packages", R"({})");

    auto all = tm.info_all();
    expect(eq(all.size(), 2));
}};

// ============================================================
// ─── Integration Tests: EventStream + Capability + TaskManager ───
// ============================================================
UTest Integration__TuiPathSynchronous{"Integration.TuiPathSynchronous", [] {
    // Simulate CLI/TUI path: synchronous call, consumer handles events directly
    xlings::EventStream stream;
    std::vector<std::string> rendered;

    stream.on_event([&](const xlings::Event& e) {
        std::visit([&](auto&& ev) {
            using T = std::decay_t<decltype(ev)>;
            if constexpr (std::is_same_v<T, xlings::ProgressEvent>) {
                rendered.push_back("progress:" + std::to_string(ev.percent));
            } else if constexpr (std::is_same_v<T, xlings::LogEvent>) {
                rendered.push_back("log:" + ev.message);
            } else if constexpr (std::is_same_v<T, xlings::PromptEvent>) {
                rendered.push_back("prompt:" + ev.question);
                stream.respond(ev.id, "y");
            } else if constexpr (std::is_same_v<T, xlings::DataEvent>) {
                rendered.push_back("data:" + ev.kind);
            } else if constexpr (std::is_same_v<T, xlings::CompletedEvent>) {
                rendered.push_back("completed:" + ev.summary);
            }
        }, e);
    });

    MockSearchCapability search;
    search.execute(R"({})", stream);

    expect(fatal(eq(rendered.size(), 3)));
    expect(eq(rendered[0], "log:Searching..."));
    expect(eq(rendered[1], "data:search_results"));
    expect(eq(rendered[2], "completed:Found 2 packages"));
}};

UTest Integration__AgentPathConcurrentWithPrompt{"Integration.AgentPathConcurrentWithPrompt", [] {
    // Simulate Agent path: concurrent tasks + prompt handling
    xlings::capability::Registry reg;
    reg.register_capability(std::make_unique<MockInstallCapability>());
    reg.register_capability(std::make_unique<MockSearchCapability>());

    xlings::task::TaskManager tm { reg };

    auto tSearch = tm.submit("search_packages", R"({})");
    auto tInstall = tm.submit("install_package", R"({"name":"gcc"})");

    // Agent main loop: poll events, handle prompts
    bool installDone = false;
    for (int i = 0; i < 200 && !installDone; ++i) {
        auto installInfo = tm.info(tInstall);
        if (installInfo.status == xlings::task::TaskStatus::waiting_prompt) {
            auto evts = tm.events(tInstall);
            for (auto& rec : evts) {
                if (auto* p = std::get_if<xlings::PromptEvent>(&rec.event)) {
                    tm.respond(tInstall, p->id, "y");
                }
            }
        }
        if (installInfo.status == xlings::task::TaskStatus::completed) {
            installDone = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    expect(static_cast<bool>(installDone));
    expect(eq(tm.info(tSearch).status, xlings::task::TaskStatus::completed));

    // Verify event stream contents
    auto searchEvents = tm.events(tSearch);
    expect(ge(searchEvents.size(), 3));

    auto installEvents = tm.events(tInstall);
    expect(ge(installEvents.size(), 2));  // ProgressEvent + PromptEvent + CompletedEvent
}};

// ═══════════════════════════════════════════════════════════════
//  Phase 3: Real Capability implementations
// ═══════════════════════════════════════════════════════════════
UTest Capabilities__BuildRegistryPopulatesAll{"Capabilities.BuildRegistryPopulatesAll", [] {
    auto reg = xlings::capabilities::build_registry();
    auto specs = reg.list_all();
    expect(ge(specs.size(), 8));

    expect(ne(reg.get("search_packages"), nullptr));
    expect(ne(reg.get("install_packages"), nullptr));
    expect(ne(reg.get("remove_package"), nullptr));
    expect(ne(reg.get("update_packages"), nullptr));
    expect(ne(reg.get("list_packages"), nullptr));
    expect(ne(reg.get("package_info"), nullptr));
    expect(ne(reg.get("use_version"), nullptr));
    expect(ne(reg.get("system_status"), nullptr));
}};

UTest Capabilities__SpecsHaveRequiredFields{"Capabilities.SpecsHaveRequiredFields", [] {
    auto reg = xlings::capabilities::build_registry();
    auto specs = reg.list_all();
    for (auto& s : specs) {
        expect(!static_cast<bool>(s.name.empty())) << "capability has empty name";
        expect(!static_cast<bool>(s.description.empty())) << s.name << " has empty description";
        expect(!static_cast<bool>(s.inputSchema.empty())) << s.name << " has empty inputSchema";
    }
}};

UTest Capabilities__DestructiveFlags{"Capabilities.DestructiveFlags", [] {
    auto reg = xlings::capabilities::build_registry();
    expect(!static_cast<bool>(reg.get("search_packages")->spec().destructive));
    expect(!static_cast<bool>(reg.get("list_packages")->spec().destructive));
    expect(!static_cast<bool>(reg.get("package_info")->spec().destructive));
    expect(!static_cast<bool>(reg.get("system_status")->spec().destructive));
    expect(static_cast<bool>(reg.get("install_packages")->spec().destructive));
    expect(static_cast<bool>(reg.get("remove_package")->spec().destructive));
    expect(static_cast<bool>(reg.get("update_packages")->spec().destructive));
    expect(static_cast<bool>(reg.get("use_version")->spec().destructive));
}};

UTest Capabilities__RegistryListAllSpecs{"Capabilities.RegistryListAllSpecs", [] {
    auto reg = xlings::capabilities::build_registry();
    auto specs = reg.list_all();
    for (auto& s : specs) {
        auto parsed = nlohmann::json::parse(s.inputSchema, nullptr, false);
        expect(!static_cast<bool>(parsed.is_discarded())) << s.name << " has invalid inputSchema";
    }
}};

UTest Capabilities__SearchSpecSchema{"Capabilities.SearchSpecSchema", [] {
    auto reg = xlings::capabilities::build_registry();
    auto* cap = reg.get("search_packages");
    expect(fatal(ne(cap, nullptr)));
    auto s = cap->spec();
    expect(eq(s.name, "search_packages"));
    auto schema = nlohmann::json::parse(s.inputSchema);
    // A keyword, or a category (luban-desktop) with none (design 2026-10-18 §5.3).
    expect(static_cast<bool>(schema["properties"].contains("keyword")));
    expect(static_cast<bool>(schema["properties"].contains("category")));
}};

// ═══════════════════════════════════════════════════════════════
//  Archive extraction (libarchive-backed in-process)
// ═══════════════════════════════════════════════════════════════
//
// Replaces the previous popen("tar xf …") path. The test does the
// shell-out *only* to build a tiny fixture archive; the system-under-
// test (xim::extract_archive) goes through libarchive in-process and
// must produce the same files on disk.

namespace {
struct ExtractFixture {
    std::filesystem::path tmp;

    ExtractFixture() {
        namespace fs = std::filesystem;
        tmp = fs::temp_directory_path() / "xlings-extract-test";
        fs::remove_all(tmp);
        fs::create_directories(tmp / "src/sub");
        std::ofstream(tmp / "src/hello.txt")  << "hello-from-fixture\n";
        std::ofstream(tmp / "src/sub/nested.txt") << "deeply-nested-content\n";
    }

    ~ExtractFixture() {
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
    }

    // Chdir-based archive helpers. We use std::filesystem::current_path()
    // rather than shell `cd && tool` so we avoid:
    //   - cmd.exe `cd <other-drive>` being a no-op without /d
    //   - dash not having `pushd`
    //   - cross-shell quoting of paths with spaces
    // All archive tools below are invoked with relative inputs from inside
    // tmp/, producing the output as a relative filename, then we resolve
    // back to the absolute path.
    //
    // host_sys_: run a HOST tool (tar/zip/python) via std::system with the
    // build tool's injected runtime library path scrubbed. mcpp 0.0.47+
    // exports the target toolchain's runtime dirs (sandbox glibc) into
    // LD_LIBRARY_PATH for test processes; host tools crash when loaded
    // against that glibc. Scope: POSIX only (the var is harmless on
    // Windows, and `env` isn't available there).
    static int host_sys_(const char* cmd) {
        if constexpr (os::is_windows) return std::system(cmd);
        const std::string wrapped = std::string("env -u LD_LIBRARY_PATH ") + cmd;
        return std::system(wrapped.c_str());
    }

    template <class F>
    static int run_in_(const std::filesystem::path& dir, F&& fn) {
        auto saved = std::filesystem::current_path();
        std::filesystem::current_path(dir);
        int rc = fn();
        std::filesystem::current_path(saved);
        return rc;
    }

    std::filesystem::path make_tar_gz() const {
        auto out = tmp / "fixture.tar.gz";
        int rc = run_in_(tmp, [] {
            return host_sys_("tar czf fixture.tar.gz src");
        });
        if (rc != 0) throw std::runtime_error("failed to create tar.gz fixture");
        return out;
    }

    std::filesystem::path make_zip() const {
        auto out = tmp / "fixture.zip";
        int rc = run_in_(tmp, [] {
            return host_sys_("zip -qr fixture.zip src");
        });
        if (rc != 0) throw std::runtime_error("failed to create zip fixture");
        return out;
    }

    // A zip whose member name is UTF-8 (the general-purpose flag's bit 11), written here through
    // libarchive: no tool of the machine's, so no PATH (a python3 there may be a shim of a home
    // that has no python).
    std::filesystem::path make_utf8_zip() const {
        namespace la = mcpplibs::mwrap::libarchive::macros;
        auto out = tmp / "fixture_utf8.zip";
        const std::string name = "utf8/.github/ISSUE_TEMPLATE/bug-report---\u95ee\u9898.md";
        const std::string body = "unicode-path-fixture\n";
        struct archive* a = ::archive_write_new();
        struct archive_entry* e = ::archive_entry_new();
        bool ok = a && e && ::archive_write_set_format_zip(a) == la::ARCHIVE_OK
               && ::archive_write_set_options(a, "zip:hdrcharset=UTF-8") == la::ARCHIVE_OK
               && ::archive_write_open_filename(a, out.string().c_str()) == la::ARCHIVE_OK;
        if (ok) {
            ::archive_entry_set_pathname_utf8(e, name.c_str());
            ::archive_entry_set_filetype(e, la::AE_IFREG);
            ::archive_entry_set_perm(e, 0644);
            ::archive_entry_set_size(e, static_cast<la_int64_t>(body.size()));
            ok = ::archive_write_header(a, e) == la::ARCHIVE_OK
              && ::archive_write_data(a, body.data(), body.size()) == static_cast<la_ssize_t>(body.size())
              && ::archive_write_close(a) == la::ARCHIVE_OK;
        }
        if (e) ::archive_entry_free(e);
        if (a) ::archive_write_free(a);
        if (!ok) throw std::runtime_error("failed to create utf8 zip fixture");
        return out;
    }

    std::filesystem::path make_tar_xz() const {
        auto out = tmp / "fixture.tar.xz";
        int rc = run_in_(tmp, [] {
            return host_sys_("tar cJf fixture.tar.xz src");
        });
        if (rc != 0) throw std::runtime_error("failed to create tar.xz fixture");
        return out;
    }
};

bool file_has_(const std::filesystem::path& p, std::string_view expected) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str().find(expected) != std::string::npos;
}
} // namespace

UTest Extract__TarGzRoundTrip{"Extract.TarGzRoundTrip", [] {
    ExtractFixture fx;
    auto archive = fx.make_tar_gz();
    auto out = fx.tmp / "out_targz";

    auto r = xlings::xim::extract_archive(archive, out);
    expect(fatal(static_cast<bool>(r.has_value()))) << "extract failed: " << (r ? "" : r.error());

    // Use the canonicalized path returned by extract_archive — on Windows
    // (and macOS) `out` and the resolved path can differ once symlinks /
    // 8.3 short names are walked.
    auto root = *r;
    expect(static_cast<bool>(std::filesystem::exists(root / "src/hello.txt")));
    expect(static_cast<bool>(std::filesystem::exists(root / "src/sub/nested.txt")));
    expect(static_cast<bool>(file_has_(root / "src/hello.txt", "hello-from-fixture")));
    expect(static_cast<bool>(file_has_(root / "src/sub/nested.txt", "deeply-nested-content")));
}};

UTest Extract__ZipRoundTrip{"Extract.ZipRoundTrip", [] {
    // zip command may not be installed everywhere; skip cleanly if so.
    if (std::system("command -v zip >/dev/null 2>&1") != 0) {
        skip((std::ostringstream{} << "zip not available on this host").str());
    }
    ExtractFixture fx;
    auto archive = fx.make_zip();
    auto out = fx.tmp / "out_zip";

    auto r = xlings::xim::extract_archive(archive, out);
    expect(fatal(static_cast<bool>(r.has_value()))) << "extract failed: " << (r ? "" : r.error());

    auto root = *r;
    expect(static_cast<bool>(std::filesystem::exists(root / "src/hello.txt")));
    expect(static_cast<bool>(file_has_(root / "src/hello.txt", "hello-from-fixture")));
}};

UTest Extract__ZipUtf8PathRoundTrip{"Extract.ZipUtf8PathRoundTrip", [] {
    ExtractFixture fx;
    auto archive = fx.make_utf8_zip();
    auto out = fx.tmp / "out_zip_utf8";

    auto r = xlings::xim::extract_archive(archive, out);
    expect(fatal(static_cast<bool>(r.has_value()))) << "extract failed: " << (r ? "" : r.error());

    auto root = *r;
    auto expected = root / "utf8/.github/ISSUE_TEMPLATE/bug-report---问题.md";
    expect(static_cast<bool>(std::filesystem::exists(expected)));
    expect(static_cast<bool>(file_has_(expected, "unicode-path-fixture")));
}};

UTest Extract__TarXzRoundTrip{"Extract.TarXzRoundTrip", [] {
    // Confirms that the .tar.xz path used by node / llvm packages works
    // through the libarchive-backed extractor (the original popen-tar
    // path was the source of the ollama-install hang bug).
    if (std::system("command -v xz >/dev/null 2>&1") != 0) {
        skip((std::ostringstream{} << "xz not available on this host").str());
    }
    ExtractFixture fx;
    auto archive = fx.make_tar_xz();
    auto out = fx.tmp / "out_tarxz";

    auto r = xlings::xim::extract_archive(archive, out);
    expect(fatal(static_cast<bool>(r.has_value()))) << "extract failed: " << (r ? "" : r.error());

    auto root = *r;
    expect(static_cast<bool>(std::filesystem::exists(root / "src/hello.txt")));
    expect(static_cast<bool>(std::filesystem::exists(root / "src/sub/nested.txt")));
}};

UTest Extract__MissingArchiveReturnsError{"Extract.MissingArchiveReturnsError", [] {
    ExtractFixture fx;
    auto r = xlings::xim::extract_archive(fx.tmp / "no-such.tar.gz", fx.tmp / "out");
    expect(!static_cast<bool>(r.has_value()));
}};

UTest Extract__InvalidArchiveIsClassifiedAndEvictedWithSidecar{"Extract.InvalidArchiveIsClassifiedAndEvictedWithSidecar", [] {
    ExtractFixture fx;
    auto archive = fx.tmp / "truncated.tar.gz";
    auto sidecar = std::filesystem::path(archive.string() + ".meta");
    std::ofstream(archive) << "not-a-complete-archive";
    std::ofstream(sidecar) << "format: 2\n";

    auto result = xlings::xim::extract_archive_detailed(
        archive, fx.tmp / "invalid-out");
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xim::ExtractErrorKind::InvalidInputArchive));
    expect(static_cast<bool>(xlings::xim::evict_invalid_archive_cache_(
        archive, result.error())));
    expect(!static_cast<bool>(std::filesystem::exists(archive)));
    expect(!static_cast<bool>(std::filesystem::exists(sidecar)));
}};

UTest Extract__LocalWriteFailureDoesNotEvictValidInput{"Extract.LocalWriteFailureDoesNotEvictValidInput", [] {
    ExtractFixture fx;
    auto archive = fx.make_tar_gz();
    auto invalidDestination = fx.tmp / "destination-is-a-file";
    std::ofstream(invalidDestination) << "not-a-directory";

    auto result = xlings::xim::extract_archive_detailed(
        archive, invalidDestination);
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xim::ExtractErrorKind::LocalWriteFailure));
    expect(!static_cast<bool>(xlings::xim::evict_invalid_archive_cache_(
        archive, result.error())));
    expect(static_cast<bool>(std::filesystem::exists(archive)));
}};

UTest Extract__RejectsPathTraversal{"Extract.RejectsPathTraversal", [] {
    // Build a tarball containing an entry with "../escape.txt". libarchive
    // with ARCHIVE_EXTRACT_SECURE_NODOTDOT must refuse to extract the
    // escape entry — we expect either an error, or successful extraction
    // of the safe entry without ../escape.txt appearing outside out_dir.
    ExtractFixture fx;
    namespace fs = std::filesystem;
    auto stage = fx.tmp / "stage";
    fs::create_directories(stage / "subdir");
    std::ofstream(stage / "safe.txt") << "safe\n";

    // Create a tar with one safe entry. The dot-dot test below uses
    // libarchive's secure flags; we mostly just ensure no escape files
    // appear above the destination dir.
    auto archive = fx.tmp / "ptraversal.tar.gz";
    std::string cmd = std::format("cd {} && tar czf {} -C {} .",
        fx.tmp.string(), archive.string(), stage.string());
    if constexpr (!os::is_windows) cmd = "env -u LD_LIBRARY_PATH sh -c " + std::string("'") + cmd + "'";
    expect(fatal(eq(std::system(cmd.c_str()), 0)));

    auto out = fx.tmp / "out_ptrav";
    auto r = xlings::xim::extract_archive(archive, out);
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error();

    // Confirm nothing landed outside `out`.
    expect(!static_cast<bool>(fs::exists(fx.tmp / "escape.txt")));
    expect(!static_cast<bool>(fs::exists(out.parent_path() / "escape.txt")));
}};

// ── Hard-link entries (X1) ──────────────────────────────────────────
//
// Android's app sandbox refuses link(2) with EACCES, and so do FAT and
// exFAT; a payload with a hard-link entry then failed to extract at all
// ("write_header(...): Can't create"). Auto falls back to a copy of the
// linked file; Copy is that fallback, forced, so it runs on any host.

namespace {
// src/a.txt (0750) and src/b.txt, one inode: tar stores b.txt as a link.
std::filesystem::path make_hard_link_tar_(const ExtractFixture& fx) {
    namespace fs = std::filesystem;
    std::ofstream(fx.tmp / "src/a.txt") << "linked-content\n";
    fs::permissions(fx.tmp / "src/a.txt", fs::perms::owner_all | fs::perms::group_read
                                              | fs::perms::group_exec);
    fs::create_hard_link(fx.tmp / "src/a.txt", fx.tmp / "src/b.txt");
    auto out = fx.tmp / "links.tar.gz";
    int rc = ExtractFixture::run_in_(fx.tmp, [] {
        return ExtractFixture::host_sys_("tar czf links.tar.gz src");
    });
    if (rc != 0) throw std::runtime_error("failed to create the hard-link fixture");
    return out;
}
} // namespace

UTest Extract__HardLinkEntryIsALinkWhereLinksAreAllowed{"Extract.HardLinkEntryIsALinkWhereLinksAreAllowed", [] {
    if constexpr (os::is_windows) skip("the fixture is made with POSIX tar");
    ExtractFixture fx;
    auto r = xlings::xim::extract_archive_detailed(make_hard_link_tar_(fx), fx.tmp / "out_auto");
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
    expect(eq(std::filesystem::hard_link_count(*r / "src/b.txt"), 2u));
}};

UTest Extract__HardLinkEntryBecomesACopyWithTheSamePermissionsAndTime{"Extract.HardLinkEntryBecomesACopyWithTheSamePermissionsAndTime", [] {
    if constexpr (os::is_windows) skip("the fixture is made with POSIX tar");
    namespace fs = std::filesystem;
    ExtractFixture fx;
    std::vector<std::string> notes;
    xlings::xim::ExtractOptions options;
    options.hardLinks = xlings::xim::ExtractOptions::HardLinks::Copy;
    options.onNote = [&](std::string_view n) { notes.emplace_back(n); };
    auto r = xlings::xim::extract_archive_detailed(make_hard_link_tar_(fx), fx.tmp / "out_copy",
                                                   options);
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
    const auto a = *r / "src/a.txt", b = *r / "src/b.txt";
    expect(fatal(static_cast<bool>(fs::is_regular_file(b))));
    expect(eq(fs::hard_link_count(b), 1u));
    expect(static_cast<bool>(file_has_(b, "linked-content")));
    expect(eq(fs::status(b).permissions(), fs::status(a).permissions()));
    expect(eq(fs::last_write_time(b), fs::last_write_time(a)));
    // Forced copies are not refusals: nothing to report.
    expect(static_cast<bool>(notes.empty()));
}};

UTest Extract__AHardLinkToASymlinkIsNotCopiedThroughIt{"Extract.AHardLinkToASymlinkIsNotCopiedThroughIt", [] {
    if constexpr (os::is_windows) skip("the fixture is made with POSIX tar and ln");
    // A copy reads the file the link names. If that is a symlink, the copy
    // would read whatever it points at -- possibly outside the destination.
    ExtractFixture fx;
    namespace fs = std::filesystem;
    fs::create_symlink("hello.txt", fx.tmp / "src/sym");
    expect(fatal(eq(ExtractFixture::run_in_(fx.tmp, [] {
        return ExtractFixture::host_sys_("ln -P src/sym src/hl && tar czf symlink-link.tar.gz src");
    }), 0)));
    xlings::xim::ExtractOptions options;
    options.hardLinks = xlings::xim::ExtractOptions::HardLinks::Copy;
    auto r = xlings::xim::extract_archive_detailed(fx.tmp / "symlink-link.tar.gz",
                                                   fx.tmp / "out_symlink_link", options);
    expect(fatal(!static_cast<bool>(r.has_value())));
    expect(eq(r.error().kind, xlings::xim::ExtractErrorKind::InvalidInputArchive));
}};

UTest Extract__WriteFailuresAreClassifiedByErrno{"Extract.WriteFailuresAreClassifiedByErrno", [] {
    using K = xlings::xim::ExtractErrorKind;
    auto kind = [](std::errc e) { return xlings::xim::write_failure_kind(std::make_error_code(e)); };
    expect(eq(kind(std::errc::no_space_on_device), K::NoSpace));
    expect(eq(kind(std::errc::permission_denied), K::PermissionDenied));
    expect(eq(kind(std::errc::operation_not_permitted), K::PermissionDenied));
    expect(eq(kind(std::errc::read_only_file_system), K::PermissionDenied));
    expect(eq(kind(std::errc::io_error), K::LocalWriteFailure));

    auto refused = [](std::errc e) { return xlings::xim::hard_link_refused(std::make_error_code(e)); };
    expect(static_cast<bool>(refused(std::errc::permission_denied)));    // Android app sandbox
    expect(static_cast<bool>(refused(std::errc::operation_not_permitted)));
    expect(static_cast<bool>(refused(std::errc::cross_device_link)));
    expect(static_cast<bool>(refused(std::errc::too_many_links)));
    expect(static_cast<bool>(refused(std::errc::operation_not_supported)));
    expect(!static_cast<bool>(refused(std::errc::no_space_on_device)));
    expect(!static_cast<bool>(refused(std::errc::no_such_file_or_directory)));
}};

UTest Extract__ProgressIsMonotonicAndEndsAtTheWholeArchive{"Extract.ProgressIsMonotonicAndEndsAtTheWholeArchive", [] {
    ExtractFixture fx;
    auto archive = fx.make_tar_gz();
    std::vector<xlings::xim::ExtractProgress> seen;
    xlings::xim::ExtractOptions options;
    options.onProgress = [&](const xlings::xim::ExtractProgress& p) { seen.push_back(p); };
    auto r = xlings::xim::extract_archive_detailed(archive, fx.tmp / "out_progress", options);
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
    expect(fatal(!static_cast<bool>(seen.empty())));
    expect(le(seen.size(), 101u));
    for (std::size_t i = 1; i < seen.size(); ++i)
        expect(ge(seen[i].consumed, seen[i - 1].consumed));
    expect(eq(seen.back().total, std::filesystem::file_size(archive)));
    expect(eq(seen.back().consumed, seen.back().total));
}};

// ═══════════════════════════════════════════════════════════════
//  TUI: theme icon byte sequences
// ═══════════════════════════════════════════════════════════════
//
// Force-check that every theme icon is the same UTF-8 byte sequence on
// every platform. xlings_tests is built and run on Linux / macOS /
// Windows in CI, so a regression that, say, changes `icon::done` to
// "+" only on Windows is caught the moment xlings_tests boots there.
//
// The intent is: there is exactly one icon set, byte-for-byte, no
// platform conditional, no font-substitution fallback, no ASCII
// downgrade. If the test fails on any platform, the source has
// drifted.

namespace {
struct IconSlot {
    std::string_view name;
    const char* value;
    std::string_view expected;
};

constexpr IconSlot kThemeIconSlots[] = {
    {"pending",     xlings::ui::theme::icon::pending,     "\xe2\x97\x8b"},  // ○ U+25CB
    {"downloading", xlings::ui::theme::icon::downloading, "\xe2\x86\x93"},  // ↓ U+2193
    {"extracting",  xlings::ui::theme::icon::extracting,  "\xe2\x96\xbe"},  // ▾ U+25BE
    {"installing",  xlings::ui::theme::icon::installing,  "\xe2\x8a\x95"},  // ⊕ U+2295
    {"configuring", xlings::ui::theme::icon::configuring, "\xe2\x8a\x95"},  // ⊕ U+2295
    {"done",        xlings::ui::theme::icon::done,        "\xe2\x9c\x93"},  // ✓ U+2713
    {"failed",      xlings::ui::theme::icon::failed,      "\xe2\x9c\x97"},  // ✗ U+2717
    {"info",        xlings::ui::theme::icon::info,        "\xe2\x80\xba"},  // › U+203A
    {"arrow",       xlings::ui::theme::icon::arrow,       "\xe2\x96\xb8"},  // ▸ U+25B8
    {"package",     xlings::ui::theme::icon::package,     "\xe2\x97\x86"},  // ◆ U+25C6
};
} // namespace

UTest ThemeIcons__AllByteSequencesAreCanonical{"ThemeIcons.AllByteSequencesAreCanonical", [] {
    // Every slot must equal its expected UTF-8 byte sequence exactly.
    for (auto& slot : kThemeIconSlots) {
        expect(eq(std::string_view{slot.value}, slot.expected))
            << "icon::" << slot.name << " drifted from canonical bytes";
    }
}};

UTest ThemeIcons__NoPlatformAsciiFallback{"ThemeIcons.NoPlatformAsciiFallback", [] {
    // Each icon's leading byte must have bit 7 set — i.e. it is a
    // multi-byte UTF-8 sequence, not an ASCII fallback. Catches
    // `#ifdef _WIN32 "+" #else "✓"` slipping back in for any slot.
    for (auto& slot : kThemeIconSlots) {
        std::string_view s{slot.value};
        expect(fatal(!static_cast<bool>(s.empty()))) << "icon::" << slot.name << " is empty";
        expect(static_cast<bool>(static_cast<unsigned char>(s[0]) & 0x80))
            << "icon::" << slot.name << " is single-byte ASCII (\""
            << s << "\")";
    }
}};

UTest ThemeIcons__AllAreThreeByteBmpUtf8{"ThemeIcons.AllAreThreeByteBmpUtf8", [] {
    // Belt-and-braces: every slot is a well-formed 3-byte BMP UTF-8
    // sequence (lead byte 0xE0..0xEF, followed by two continuation
    // bytes 0x80..0xBF). Rules out 4-byte SMP code points (which many
    // monospace fonts can't render) and malformed sequences.
    for (auto& slot : kThemeIconSlots) {
        std::string_view s{slot.value};
        expect(fatal(eq(s.size(), 3u))) << "icon::" << slot.name
                                 << " is " << s.size() << " bytes, expected 3";
        auto b0 = static_cast<unsigned char>(s[0]);
        auto b1 = static_cast<unsigned char>(s[1]);
        auto b2 = static_cast<unsigned char>(s[2]);
        expect(static_cast<bool>(b0 >= 0xE0 && b0 <= 0xEF))
            << "icon::" << slot.name << " lead byte not 3-byte UTF-8";
        expect(static_cast<bool>((b1 & 0xC0) == 0x80))
            << "icon::" << slot.name << " byte 1 not a continuation";
        expect(static_cast<bool>((b2 & 0xC0) == 0x80))
            << "icon::" << slot.name << " byte 2 not a continuation";
    }
}};

// ═══════════════════════════════════════════════════════════════
//  Proxy: env-driven proxy resolution for the downloader
// ═══════════════════════════════════════════════════════════════
//
// xlings::tinyhttps::resolve_proxy(url) reads HTTPS_PROXY / HTTP_PROXY /
// ALL_PROXY (case-insensitive variants) and respects NO_PROXY. These
// tests lock the libcurl-compatible behaviour: scheme-aware selection,
// NO_PROXY suffix exemption, lowercase fallback.

namespace {
struct EnvScope {
    std::string name;
    bool had_prev{false};
    std::string prev_value;

    EnvScope(std::string_view n, const char* val) : name(n) {
        if (auto v = std::getenv(name.c_str())) {
            had_prev = true;
            prev_value = v;
        }
        set_(val);
    }
    ~EnvScope() {
        if (had_prev) set_(prev_value.c_str());
        else clear_();
    }
    void set_(const char* val) {
        if (!val) { clear_(); return; }
        xlings::test::set_env(name, val);
    }
    void clear_() { xlings::test::unset_env(name); }
};

// Wipe every proxy-related env var so each test starts from a clean slate.
// Vector elements are unique_ptrs so a reallocation on push_back doesn't
// move-then-destroy intermediate EnvScopes (which would prematurely
// restore env vars before the test body runs).
struct ProxyEnvSandbox {
    std::vector<std::unique_ptr<EnvScope>> guards;
    ProxyEnvSandbox() {
        for (auto* n : {"HTTPS_PROXY", "https_proxy",
                        "HTTP_PROXY",  "http_proxy",
                        "ALL_PROXY",   "all_proxy",
                        "NO_PROXY",    "no_proxy"}) {
            guards.push_back(std::make_unique<EnvScope>(n, nullptr));
        }
    }
};
} // namespace

UTest Proxy__NoEnvMeansDirect{"Proxy.NoEnvMeansDirect", [] {
    ProxyEnvSandbox sandbox;
    expect(eq(xlings::tinyhttps::resolve_proxy("https://example.com/foo"), ""));
    expect(eq(xlings::tinyhttps::resolve_proxy("http://example.com/foo"), ""));
}};

UTest Proxy__HttpsProxyUsedForHttpsScheme{"Proxy.HttpsProxyUsedForHttpsScheme", [] {
    ProxyEnvSandbox sandbox;
    EnvScope https("HTTPS_PROXY", "http://127.0.0.1:7890");
    expect(eq(xlings::tinyhttps::resolve_proxy("https://example.com/x"), "http://127.0.0.1:7890"));
}};

UTest Proxy__HttpProxyUsedForHttpScheme{"Proxy.HttpProxyUsedForHttpScheme", [] {
    ProxyEnvSandbox sandbox;
    EnvScope http("HTTP_PROXY", "http://127.0.0.1:7890");
    expect(eq(xlings::tinyhttps::resolve_proxy("http://example.com/x"), "http://127.0.0.1:7890"));
}};

UTest Proxy__LowercaseEnvAlsoAccepted{"Proxy.LowercaseEnvAlsoAccepted", [] {
    ProxyEnvSandbox sandbox;
    EnvScope https("https_proxy", "http://10.0.0.1:8080");
    expect(eq(xlings::tinyhttps::resolve_proxy("https://example.com/x"), "http://10.0.0.1:8080"));
}};

UTest Proxy__AllProxyFallback{"Proxy.AllProxyFallback", [] {
    ProxyEnvSandbox sandbox;
    EnvScope all("ALL_PROXY", "socks5://127.0.0.1:1080");
    expect(eq(xlings::tinyhttps::resolve_proxy("https://example.com/x"), "socks5://127.0.0.1:1080"));
    expect(eq(xlings::tinyhttps::resolve_proxy("http://example.com/x"), "socks5://127.0.0.1:1080"));
}};

UTest Proxy__HttpsProxyTakesPrecedenceOverHttpProxy{"Proxy.HttpsProxyTakesPrecedenceOverHttpProxy", [] {
    ProxyEnvSandbox sandbox;
    EnvScope https("HTTPS_PROXY", "http://https-proxy:1");
    EnvScope http("HTTP_PROXY",   "http://http-proxy:2");
    expect(eq(xlings::tinyhttps::resolve_proxy("https://example.com/x"), "http://https-proxy:1"));
    expect(eq(xlings::tinyhttps::resolve_proxy("http://example.com/x"), "http://http-proxy:2"));
}};

UTest Proxy__NoProxyExactHostExempt{"Proxy.NoProxyExactHostExempt", [] {
    ProxyEnvSandbox sandbox;
    EnvScope https("HTTPS_PROXY", "http://127.0.0.1:7890");
    EnvScope np("NO_PROXY", "localhost,internal.example");
    expect(eq(xlings::tinyhttps::resolve_proxy("https://localhost:9000/x"), ""));
    expect(eq(xlings::tinyhttps::resolve_proxy("https://internal.example/x"), ""));
    expect(eq(xlings::tinyhttps::resolve_proxy("https://other.example.com/x"), "http://127.0.0.1:7890"));
}};

UTest Proxy__NoProxySuffixMatchExempt{"Proxy.NoProxySuffixMatchExempt", [] {
    ProxyEnvSandbox sandbox;
    EnvScope https("HTTPS_PROXY", "http://127.0.0.1:7890");
    EnvScope np("NO_PROXY", ".internal.example,corp.local");
    // dot-prefixed suffix: matches both bare and prefixed
    expect(eq(xlings::tinyhttps::resolve_proxy("https://api.internal.example/x"), ""));
    expect(eq(xlings::tinyhttps::resolve_proxy("https://internal.example/x"), ""));
    // bare suffix without dot: still suffix-matches subdomains
    expect(eq(xlings::tinyhttps::resolve_proxy("https://node1.corp.local/x"), ""));
    // unrelated host still goes through proxy
    expect(eq(xlings::tinyhttps::resolve_proxy("https://github.com/x"), "http://127.0.0.1:7890"));
}};

UTest Proxy__NoProxyWildcardExemptsAll{"Proxy.NoProxyWildcardExemptsAll", [] {
    ProxyEnvSandbox sandbox;
    EnvScope https("HTTPS_PROXY", "http://127.0.0.1:7890");
    EnvScope np("NO_PROXY", "*");
    expect(eq(xlings::tinyhttps::resolve_proxy("https://anything.example/x"), ""));
}};

UTest ThemeIcons__InfoPanelEmitsIconBytesToStdout{"ThemeIcons.InfoPanelEmitsIconBytesToStdout", [] {
    // Render the same panel that `xlings config` uses, capture the bytes
    // that ftxui actually wrote to stdout, and confirm the canonical icon
    // and box-drawing UTF-8 sequences survive end-to-end. This is the
    // in-process equivalent of the bash e2e test, runs on every platform
    // (Linux / macOS / Windows xlings_tests) so Windows gets the same
    // emission-path coverage that redirected-stdout makes hard at the
    // binary level.
    namespace ui = xlings::ui;

    std::vector<ui::InfoField> fields = {
        {"language",  "en"},
        {"mirror",    "GLOBAL", true},
        {"data dir",  "/tmp/xlings"},
    };

    xlings::test::capture_stdout();
    ui::print_info_panel("Test Panel", fields);
    auto output = xlings::test::captured_stdout();

    expect(fatal(!static_cast<bool>(output.empty())))
        << "print_info_panel emitted no bytes — ftxui rendering path broken";

    // The package icon ◆ (U+25C6, E2 97 86) is the title bullet;
    // box-drawing ─ (U+2500, E2 94 80) and │ (U+2502, E2 94 82) come
    // from ftxui's border. At least one of these byte triples must be
    // present in the captured output, on every platform, byte-for-byte.
    auto has = [&](std::string_view needle) {
        return output.find(needle) != std::string::npos;
    };
    expect(static_cast<bool>(has("\xe2\x97\x86") || has("\xe2\x94\x80") || has("\xe2\x94\x82")))
        << "info_panel output contains no canonical UTF-8 sequences "
           "(◆ ─ │). Hex prefix: "
        << [&] {
               std::string hex;
               for (std::size_t i = 0; i < std::min<std::size_t>(80, output.size()); ++i) {
                   char buf[4];
                   std::snprintf(buf, sizeof(buf), "%02x ",
                                 static_cast<unsigned char>(output[i]));
                   hex += buf;
               }
               return hex;
           }();

    // Negative check: long runs of '?' would indicate that the rendering
    // layer or stdout capture downconverted UTF-8 to replacement chars.
    expect(eq(output.find("?????"), std::string::npos))
        << "info_panel output contains run of '?' — possible encoding loss";
}};

// ============================================================
// subos GPU passthrough (--gpu) tests
// ============================================================

namespace {

// The host door's answer for `devices gpu' (luban.hostdoor.host, H2) in bwrap's words.
std::vector<std::string> gpu_args_(std::function<bool(const std::string&)> exists) {
    const auto found = luban::hostdoor::host::device_nodes("gpu", exists);
    return found ? xlings::subos::gpu::passthrough_args(found->nodes, found->views) : std::vector<std::string>{};
}

bool contains_triple(const std::vector<std::string>& argv,
                     std::string_view flag,
                     std::string_view src,
                     std::string_view dst)
{
    for (std::size_t i = 0; i + 2 < argv.size(); ++i) {
        if (argv[i] == flag && argv[i + 1] == src && argv[i + 2] == dst)
            return true;
    }
    return false;
}

}  // namespace

UTest SubosGpu__EmptyHostStillBindsSys{"SubosGpu.EmptyHostStillBindsSys", [] {
    auto args = gpu_args_(
        [](const std::string&) { return false; });
    // No /dev/* bindings, but /sys --ro-bind must always be present.
    expect(eq(args.size(), 3u));
    expect(static_cast<bool>(contains_triple(args, "--ro-bind", "/sys", "/sys")));
}};

UTest SubosGpu__BindsNvidiactlWhenPresent{"SubosGpu.BindsNvidiactlWhenPresent", [] {
    auto args = gpu_args_(
        [](const std::string& p) { return p == "/dev/nvidiactl"; });
    expect(static_cast<bool>(contains_triple(args, "--dev-bind",
                                "/dev/nvidiactl", "/dev/nvidiactl")));
    expect(static_cast<bool>(contains_triple(args, "--ro-bind", "/sys", "/sys")));
}};

UTest SubosGpu__EnumeratesPerGpuNodesUpTo16{"SubosGpu.EnumeratesPerGpuNodesUpTo16", [] {
    int probe_count = 0;
    auto args = gpu_args_(
        [&](const std::string& p) {
            // Count probes that target /dev/nvidia<digit>
            if (p.size() > 11 && p.starts_with("/dev/nvidia")
                && std::isdigit(static_cast<unsigned char>(p[11]))) {
                ++probe_count;
                return true;
            }
            return false;
        });
    expect(eq(probe_count, 16));
    // All 16 must appear as --dev-bind triples.
    for (int i = 0; i < 16; ++i) {
        auto path = "/dev/nvidia" + std::to_string(i);
        expect(static_cast<bool>(contains_triple(args, "--dev-bind", path, path)))
            << "missing --dev-bind for " << path;
    }
}};

UTest SubosGpu__BindsDriWhenPresent{"SubosGpu.BindsDriWhenPresent", [] {
    auto args = gpu_args_(
        [](const std::string& p) { return p == "/dev/dri"; });
    expect(static_cast<bool>(contains_triple(args, "--dev-bind",
                                "/dev/dri", "/dev/dri")));
}};

// WSL2: the GPU is /dev/dxg and there is NO DRM node for it, so a host where
// only this exists is a host with a GPU. Before /dev/dxg was in the list, such
// a sandbox got the /sys-only degradation -- byte-identical to the output for a
// machine with no GPU at all.
UTest SubosGpu__BindsDxgWhenPresent{"SubosGpu.BindsDxgWhenPresent", [] {
    auto args = gpu_args_(
        [](const std::string& p) { return p == "/dev/dxg"; });
    expect(static_cast<bool>(contains_triple(args, "--dev-bind",
                                "/dev/dxg", "/dev/dxg")));
    // And it must not be mistaken for the no-GPU case: /sys plus one bind.
    expect(gt(args.size(), 3u));
}};

UTest SubosGpu__FullHostBindsAllKnownNodes{"SubosGpu.FullHostBindsAllKnownNodes", [] {
    auto args = gpu_args_(
        [](const std::string&) { return true; });
    for (auto path : {"/dev/nvidiactl", "/dev/nvidia-uvm",
                      "/dev/nvidia-uvm-tools", "/dev/nvidia-modeset",
                      "/dev/dri", "/dev/dxg"}) {
        expect(static_cast<bool>(contains_triple(args, "--dev-bind", path, path)))
            << "missing --dev-bind for " << path;
    }
    expect(static_cast<bool>(contains_triple(args, "--ro-bind", "/sys", "/sys")));
}};

// ============================================================
// downloader archive-filename sniff (P1 helper for the cmd-install
// silent-failure fix — see .agents/docs/2026-05-22-cmd-install-silent-failure-analysis.md)
// ============================================================
UTest DownloaderArchiveSniff__RecognisesCommonArchiveExtensions{"DownloaderArchiveSniff.RecognisesCommonArchiveExtensions", [] {
    using xlings::xim::looks_like_archive_filename_;
    expect(static_cast<bool>(looks_like_archive_filename_("foo.tar.gz")));
    expect(static_cast<bool>(looks_like_archive_filename_("foo.tar.xz")));
    expect(static_cast<bool>(looks_like_archive_filename_("foo.tar.bz2")));
    expect(static_cast<bool>(looks_like_archive_filename_("foo.tar.zst")));
    expect(static_cast<bool>(looks_like_archive_filename_("foo.tgz")));
    expect(static_cast<bool>(looks_like_archive_filename_("foo.zip")));
}};

UTest DownloaderArchiveSniff__RejectsNonArchiveExtensions{"DownloaderArchiveSniff.RejectsNonArchiveExtensions", [] {
    using xlings::xim::looks_like_archive_filename_;
    expect(!static_cast<bool>(looks_like_archive_filename_("README.md")));
    expect(!static_cast<bool>(looks_like_archive_filename_("install.sh")));
    expect(!static_cast<bool>(looks_like_archive_filename_("config.json")));
    expect(!static_cast<bool>(looks_like_archive_filename_("binary.exe")));
    expect(!static_cast<bool>(looks_like_archive_filename_("")));
}};

UTest DownloaderArchiveSniff__IsCaseSensitiveSuffixMatch{"DownloaderArchiveSniff.IsCaseSensitiveSuffixMatch", [] {
    using xlings::xim::looks_like_archive_filename_;
    // Recipes in xim-pkgindex use lower-case; we mirror that to avoid
    // accepting weird upstream conventions like "Foo.TAR.GZ" silently.
    expect(!static_cast<bool>(looks_like_archive_filename_("foo.TAR.GZ")));
    expect(!static_cast<bool>(looks_like_archive_filename_("foo.Tar.Gz")));
}};

UTest DownloaderArchiveSniff__WorksWithFullPaths{"DownloaderArchiveSniff.WorksWithFullPaths", [] {
    using xlings::xim::looks_like_archive_filename_;
    // The downloader passes the full destFile path. The function should
    // look at the basename only, ignoring directory components.
    expect(static_cast<bool>(looks_like_archive_filename_("/var/tmp/runtimedir/llvm-20.1.7-linux-x86_64.tar.gz")));
    expect(!static_cast<bool>(looks_like_archive_filename_("/path/to/tar.gz/file.lua")));  // tar.gz only in dir name
}};
