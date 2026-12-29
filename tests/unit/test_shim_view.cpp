// tests/unit/test_shim_view.cpp — the shim-dispatch performance layer:
// the partial home-config capture (SAX, memoized per process), the versions
// DB's own file and its fallback, the program-name index, find_vinfo's
// one-target merge, and the fingerprint-validated shim view cache.
//
// Split from test_xvm_shim.cpp's territory because these tests need no
// shim on disk — they test the READ layer dispatch sits on.

import std;
import nlohmann.json;
import luban.platform;
import xlings.core.home_config;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.shim;
import xlings.core.xvm.shim_view;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace fs = std::filesystem;

namespace {

constexpr std::string_view kHomeConfig = R"({
  "activeSubos": "default",
  "dbIndex": {"mcpp": "mcpp", "gcc": "gcc", "7zz": "7z"},
  "knownProjects": {"/w/proj": {"lastSeen": "2026-10-04"}},
  "lang": "zh",
  "mirror": "CN",
  "versions": {
    "mcpp": {"type": "program", "filename": "mcpp", "versions": {
      "1.0": {"path": "/store/mcpp/1.0/bin", "kind": "program",
              "destinationName": "mcpp", "sourceName": "mcpp"}}},
    "7zz": {"type": "program", "filename": "7z", "versions": {
      "26.02": {"path": "/store/7zip/26.02/bin", "kind": "program"}}}
  },
  "xim": {"index-repo": "https://example.com/index"}
})";
// Key order above is the writer's (std::map dump) order, on purpose: the
// AbortAtVersions capture is only allowed to abort a SORTED stream, so a
// fixture in any other order would test the degraded path, not the fast one.

struct ShimViewTest {
    std::filesystem::path home_;

    void SetUp() {
        home_ = fs::temp_directory_path()
              / "xlings_shim_view_test" / std::to_string(luban::platform::get_pid())
              / luban::testkit::case_slug();
        std::error_code ec;
        fs::remove_all(home_, ec);
        fs::create_directories(home_);
    }
    void TearDown() {
        std::error_code ec;
        fs::remove_all(home_, ec);
    }

    void writeHomeConfig(std::string_view content) {
        auto dir = home_ / "data";
        fs::create_directories(dir);
        luban::platform::write_string_to_file(
            (home_ / ".xlings.json").string(), std::string(content));
    }
    void writeVersionsDb(std::string_view content) {
        auto dir = home_ / "data";
        fs::create_directories(dir);
        luban::platform::write_string_to_file(
            xlings::versions_db_path(home_).string(), std::string(content));
    }
    // The DB file's real shape since the freshness stamp: a wrapper carrying
    // format, the home config's stat, and the versions map. `stampOverride`
    // empty means "stamp with the config's CURRENT stat" (what a writer
    // that just wrote both files produces); anything else simulates a
    // config that changed since.
    void writeVersionsDbWrapper(std::string_view versions,
                                std::string_view stampOverride = "") {
        std::error_code sec, tec;
        auto cfgPath = home_ / ".xlings.json";
        const auto size = fs::file_size(cfgPath, sec);
        const auto mtime = fs::last_write_time(cfgPath, tec);
        auto stamp = stampOverride.empty()
            ? std::format("{}:{}",
                          static_cast<std::int64_t>(size),
                          static_cast<std::int64_t>(
                              mtime.time_since_epoch().count()))
            : std::string(stampOverride);
        nlohmann::json wrapper = nlohmann::json::object();
        wrapper["format"] = 1;
        wrapper["stamp"] = stamp;
        wrapper["versions"] = nlohmann::json::parse(versions);
        writeVersionsDb(wrapper.dump(2));
    }
    std::string readVersionsDb() {
        return luban::platform::read_file_to_string(
            xlings::versions_db_path(home_).string());
    }
    static std::string dumpOf(std::string_view content) {
        return nlohmann::json::parse(content).dump();
    }
};

// ── Partial capture ─────────────────────────────────────────────────
struct ShimViewTest__AbortCaptureStopsAtVersionsAndKeepsTheRest : ShimViewTest { void body_(); };

                                                                       

UTest ShimViewTest__AbortCaptureStopsAtVersionsAndKeepsTheRest_case{"ShimViewTest.AbortCaptureStopsAtVersionsAndKeepsTheRest", [] { ShimViewTest__AbortCaptureStopsAtVersionsAndKeepsTheRest f; luban::testkit::run_fixture(f); }};

                                                                       

void ShimViewTest__AbortCaptureStopsAtVersionsAndKeepsTheRest::body_() {
    writeHomeConfig(kHomeConfig);
    // The proof the early stop needs: a DB stamp naming this config's stat,
    // which only xlings's own writers produce.
    writeVersionsDbWrapper(R"({})");
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(static_cast<bool>(cap->ok));
    expect(static_cast<bool>(cap->truncated));
    // Everything that sorts before `versions`.
    expect(eq(cap->json.value("activeSubos", ""), "default"));
    expect(eq(cap->json.value("mirror", ""), "CN"));
    expect(eq(cap->json.value("lang", ""), "zh"));
    expect(static_cast<bool>(cap->json.contains("dbIndex")));
    expect(static_cast<bool>(cap->json.contains("knownProjects")));
    // The heavy key and everything after it are absent by design.
    expect(!static_cast<bool>(cap->json.contains("versions")));
    expect(!static_cast<bool>(cap->json.contains("xim")));
}

struct ShimViewTest__SkipCaptureLosesOnlyVersions : ShimViewTest { void body_(); };

UTest ShimViewTest__SkipCaptureLosesOnlyVersions_case{"ShimViewTest.SkipCaptureLosesOnlyVersions", [] { ShimViewTest__SkipCaptureLosesOnlyVersions f; luban::testkit::run_fixture(f); }};

void ShimViewTest__SkipCaptureLosesOnlyVersions::body_() {
    writeHomeConfig(kHomeConfig);
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::SkipVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(static_cast<bool>(cap->ok));
    expect(!static_cast<bool>(cap->truncated));
    expect(eq(cap->json.value("activeSubos", ""), "default"));
    // `xim` sorts after `versions`: the CLI's index config needs it, so the
    // skip must be of `versions` alone.
    expect(static_cast<bool>(cap->json.contains("xim")));
    expect(!static_cast<bool>(cap->json.contains("versions")));
}

// A dump with nothing after `versions` is captured in full by stopping there, so both modes are one read of the file.
struct ShimViewTest__VersionsAsTheLastKeyMakesBothModesOne : ShimViewTest { void body_(); };

UTest ShimViewTest__VersionsAsTheLastKeyMakesBothModesOne_case{"ShimViewTest.VersionsAsTheLastKeyMakesBothModesOne", [] { ShimViewTest__VersionsAsTheLastKeyMakesBothModesOne f; luban::testkit::run_fixture(f); }};

void ShimViewTest__VersionsAsTheLastKeyMakesBothModesOne::body_() {
    // A value that spells the start of a top-level key is written with its newline escaped, and is not one.
    const nlohmann::json config = {{"activeSubos", "default"}, {"mirror", "CN"}, {"upgrade", "a\n  \"b"},
                                   {"versions", {{"x", {{"type", "program"}, {"note", "c\n  \"d"}}}}}};
    writeHomeConfig(config.dump(2));
    writeVersionsDbWrapper(R"({})");
    const auto whole = xlings::home_config_capture(home_ / ".xlings.json", xlings::HomeCaptureMode::SkipVersions);
    const auto first = xlings::home_config_capture(home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(whole, nullptr)));
    expect(eq(whole.get(), first.get()));
    expect(whole->ok);
    expect(!whole->truncated);
    expect(eq(whole->json.value("upgrade", ""), "a\n  \"b"));
    expect(!whole->json.contains("versions"));
}

// With a key after `versions` the two modes differ, dumped by xlings or not.
struct ShimViewTest__AKeyAfterVersionsOfADumpIsNotMissed : ShimViewTest { void body_(); };

UTest ShimViewTest__AKeyAfterVersionsOfADumpIsNotMissed_case{"ShimViewTest.AKeyAfterVersionsOfADumpIsNotMissed", [] { ShimViewTest__AKeyAfterVersionsOfADumpIsNotMissed f; luban::testkit::run_fixture(f); }};

void ShimViewTest__AKeyAfterVersionsOfADumpIsNotMissed::body_() {
    writeHomeConfig(nlohmann::json{{"activeSubos", "default"}, {"versions", {{"x", {{"type", "program"}}}}},
                                   {"xim", {{"note", "a\n  \"versions\""}}}}.dump(2));
    writeVersionsDbWrapper(R"({})");
    const auto first = xlings::home_config_capture(home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    const auto whole = xlings::home_config_capture(home_ / ".xlings.json", xlings::HomeCaptureMode::SkipVersions);
    expect(fatal(ne(first, nullptr) && ne(whole, nullptr)));
    expect(first->truncated);
    expect(!first->json.contains("xim"));
    expect(!whole->truncated);
    expect(whole->json.contains("xim"));
}

struct ShimViewTest__NestedStructureSurvivesTheCapture : ShimViewTest { void body_(); };

UTest ShimViewTest__NestedStructureSurvivesTheCapture_case{"ShimViewTest.NestedStructureSurvivesTheCapture", [] { ShimViewTest__NestedStructureSurvivesTheCapture f; luban::testkit::run_fixture(f); }};

void ShimViewTest__NestedStructureSurvivesTheCapture::body_() {
    writeHomeConfig(R"({
      "activeSubos": "dev",
      "index_repos": [{"name": "xim", "url": "https://a"}, {"name": "b", "url": "https://b"}],
      "subos": {"default": {"role": "global"}, "dev": {}},
      "tui": {"interactive": true},
      "versions": {"x": {"type": "program", "versions": {"1": {}}}}
    })");
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(static_cast<bool>(cap->ok));
    expect(fatal(static_cast<bool>(cap->json.contains("index_repos"))));
    expect(fatal(static_cast<bool>(cap->json["index_repos"].is_array())));
    expect(eq(cap->json["index_repos"].size(), 2u));
    expect(eq(cap->json["index_repos"][0]["name"], "xim"));
    expect(eq(cap->json["index_repos"][1]["url"], "https://b"));
    expect(fatal(static_cast<bool>(cap->json["subos"].is_object())));
    expect(eq(cap->json["subos"]["default"]["role"], "global"));
    expect(static_cast<bool>(cap->json["tui"]["interactive"] == true));
    expect(!static_cast<bool>(cap->json.contains("versions")));
}

// An unsorted file must NOT abort: "everything before `versions` is
// captured" only holds while the writer's (sorted) key order holds.
struct ShimViewTest__UnsortedFileDegradesToFullLexInsteadOfAbort : ShimViewTest { void body_(); };

                                                                    
                                                                    
UTest ShimViewTest__UnsortedFileDegradesToFullLexInsteadOfAbort_case{"ShimViewTest.UnsortedFileDegradesToFullLexInsteadOfAbort", [] { ShimViewTest__UnsortedFileDegradesToFullLexInsteadOfAbort f; luban::testkit::run_fixture(f); }};

                                                                    
                                                                    
void ShimViewTest__UnsortedFileDegradesToFullLexInsteadOfAbort::body_() {
    writeHomeConfig(R"({
      "versions": {"x": {"type": "program", "versions": {"1": {}}}},
      "activeSubos": "default",
      "xim": {"late": true}
    })");
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(static_cast<bool>(cap->ok));
    // Degraded: the parse ran on, so nothing but `versions` is missing.
    expect(!static_cast<bool>(cap->truncated));
    expect(eq(cap->json.value("activeSubos", ""), "default"));
    expect(static_cast<bool>(cap->json.contains("xim")));
    expect(!static_cast<bool>(cap->json.contains("versions")));
}

// A key appended AFTER `versions` (a hand edit, a script's json.dump) is
// invisible to "sorted so far". Without a stamp proving the bytes are
// xlings's own sorted dump, the capture must lex on and keep it. Measured
// before this guard: `mirror`/`lang` read as empty where 2026.9.30.1 read
// CN/zh.
struct ShimViewTest__AppendedKeyAfterVersionsIsCaptured : ShimViewTest { void body_(); };

                                                                         
                                                                      
                                                                          
                                                                          
         
UTest ShimViewTest__AppendedKeyAfterVersionsIsCaptured_case{"ShimViewTest.AppendedKeyAfterVersionsIsCaptured", [] { ShimViewTest__AppendedKeyAfterVersionsIsCaptured f; luban::testkit::run_fixture(f); }};

                                                                         
                                                                      
                                                                          
                                                                          
         
void ShimViewTest__AppendedKeyAfterVersionsIsCaptured::body_() {
    writeHomeConfig(R"({
      "activeSubos": "default",
      "versions": {"x": {"type": "program", "versions": {"1": {}}}},
      "mirror": "CN",
      "lang": "zh"
    })");
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(static_cast<bool>(cap->ok));
    expect(!static_cast<bool>(cap->truncated));
    expect(eq(cap->json.value("mirror", ""), "CN"));
    expect(eq(cap->json.value("lang", ""), "zh"));
    expect(!static_cast<bool>(cap->json.contains("versions")));
}

// The stamp is the proof, so a stale one (the config changed since xlings
// last dumped it) must not license the early stop.
struct ShimViewTest__AbortOnlyWithMatchingStamp : ShimViewTest { void body_(); };

                                                                          
                                                   
UTest ShimViewTest__AbortOnlyWithMatchingStamp_case{"ShimViewTest.AbortOnlyWithMatchingStamp", [] { ShimViewTest__AbortOnlyWithMatchingStamp f; luban::testkit::run_fixture(f); }};

                                                                          
                                                   
void ShimViewTest__AbortOnlyWithMatchingStamp::body_() {
    writeHomeConfig(kHomeConfig);
    writeVersionsDbWrapper(R"({})", "999999:1");
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(static_cast<bool>(cap->ok));
    expect(!static_cast<bool>(cap->truncated));
    expect(static_cast<bool>(cap->json.contains("xim")));
    expect(eq(cap->json.value("mirror", ""), "CN"));
}

struct ShimViewTest__MalformedConfigIsNotOkAndNotAnException : ShimViewTest { void body_(); };

UTest ShimViewTest__MalformedConfigIsNotOkAndNotAnException_case{"ShimViewTest.MalformedConfigIsNotOkAndNotAnException", [] { ShimViewTest__MalformedConfigIsNotOkAndNotAnException f; luban::testkit::run_fixture(f); }};

void ShimViewTest__MalformedConfigIsNotOkAndNotAnException::body_() {
    writeHomeConfig("{\"activeSubos\": ");
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(cap, nullptr)));
    expect(!static_cast<bool>(cap->ok));
}

struct ShimViewTest__MissingFileYieldsNullCapture : ShimViewTest { void body_(); };

UTest ShimViewTest__MissingFileYieldsNullCapture_case{"ShimViewTest.MissingFileYieldsNullCapture", [] { ShimViewTest__MissingFileYieldsNullCapture f; luban::testkit::run_fixture(f); }};

void ShimViewTest__MissingFileYieldsNullCapture::body_() {
    auto cap = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(eq(cap, nullptr));
}

struct ShimViewTest__MemoServesSameFileAndInvalidatesOnChange : ShimViewTest { void body_(); };

UTest ShimViewTest__MemoServesSameFileAndInvalidatesOnChange_case{"ShimViewTest.MemoServesSameFileAndInvalidatesOnChange", [] { ShimViewTest__MemoServesSameFileAndInvalidatesOnChange f; luban::testkit::run_fixture(f); }};

void ShimViewTest__MemoServesSameFileAndInvalidatesOnChange::body_() {
    writeHomeConfig(kHomeConfig);
    auto first = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    auto second = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(first, nullptr)));
    expect(eq(first.get(), second.get()));

    // A rewrite (mtime moves) must be re-parsed, not served from the memo.
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    writeHomeConfig(R"({"activeSubos": "other", "versions": {}})");
    auto third = xlings::home_config_capture(
        home_ / ".xlings.json", xlings::HomeCaptureMode::AbortAtVersions);
    expect(fatal(ne(third, nullptr)));
    expect(ne(first.get(), third.get()));
    expect(eq(third->json.value("activeSubos", ""), "other"));
}

// ── versions DB file: preference and fallback ───────────────────────
struct ShimViewTest__VersionsDbFileWinsWhenStampMatches : ShimViewTest { void body_(); };

                                                                       

UTest ShimViewTest__VersionsDbFileWinsWhenStampMatches_case{"ShimViewTest.VersionsDbFileWinsWhenStampMatches", [] { ShimViewTest__VersionsDbFileWinsWhenStampMatches f; luban::testkit::run_fixture(f); }};

                                                                       

void ShimViewTest__VersionsDbFileWinsWhenStampMatches::body_() {
    writeHomeConfig(kHomeConfig);
    writeVersionsDbWrapper(R"({"solo": {"type": "program", "versions": {"2.0": {}}}})");
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->contains("solo")));
    expect(!static_cast<bool>(root->contains("mcpp")));
}

// THE dual-write-window case: a client that has never heard of the DB file
// (every client ≤2026.9.30.1) rewrote the home config's `versions` field
// and left file + stamp behind. The config's stat no longer matches the
// stamp, so the file -- now the STALE copy -- must be bypassed.
struct ShimViewTest__StaleStampFallsBackToHomeConfig : ShimViewTest { void body_(); };

                                                                           
                                                                         
                                                                        
                                                                
UTest ShimViewTest__StaleStampFallsBackToHomeConfig_case{"ShimViewTest.StaleStampFallsBackToHomeConfig", [] { ShimViewTest__StaleStampFallsBackToHomeConfig f; luban::testkit::run_fixture(f); }};

                                                                           
                                                                         
                                                                        
                                                                
void ShimViewTest__StaleStampFallsBackToHomeConfig::body_() {
    writeHomeConfig(kHomeConfig);
    // The file's stamp names a config stat that no longer holds: the
    // fixture rewrites the config after stamping by hand.
    writeVersionsDbWrapper(R"({"solo": {"type": "program", "versions": {"2.0": {}}}})",
                           "999999:1");
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->contains("mcpp")));
    expect(!static_cast<bool>(root->contains("solo")));
}

struct ShimViewTest__MissingStampOrFormatFallsBackToHomeConfig : ShimViewTest { void body_(); };

UTest ShimViewTest__MissingStampOrFormatFallsBackToHomeConfig_case{"ShimViewTest.MissingStampOrFormatFallsBackToHomeConfig", [] { ShimViewTest__MissingStampOrFormatFallsBackToHomeConfig f; luban::testkit::run_fixture(f); }};

void ShimViewTest__MissingStampOrFormatFallsBackToHomeConfig::body_() {
    writeHomeConfig(kHomeConfig);
    // An old-shape file: a bare versions map, no wrapper. Written by the
    // first released layout of data/versions.json; treat it as stale.
    writeVersionsDb(R"({"solo": {"type": "program", "versions": {"2.0": {}}}})");
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->contains("mcpp")));
}

struct ShimViewTest__CorruptDbFileFallsBackToHomeConfig : ShimViewTest { void body_(); };

UTest ShimViewTest__CorruptDbFileFallsBackToHomeConfig_case{"ShimViewTest.CorruptDbFileFallsBackToHomeConfig", [] { ShimViewTest__CorruptDbFileFallsBackToHomeConfig f; luban::testkit::run_fixture(f); }};

void ShimViewTest__CorruptDbFileFallsBackToHomeConfig::body_() {
    writeHomeConfig(kHomeConfig);
    writeVersionsDb("{ not json ");
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->contains("mcpp")));
}

struct ShimViewTest__AbsentDbFileReadsHomeConfigField : ShimViewTest { void body_(); };

UTest ShimViewTest__AbsentDbFileReadsHomeConfigField_case{"ShimViewTest.AbsentDbFileReadsHomeConfigField", [] { ShimViewTest__AbsentDbFileReadsHomeConfigField f; luban::testkit::run_fixture(f); }};

void ShimViewTest__AbsentDbFileReadsHomeConfigField::body_() {
    writeHomeConfig(kHomeConfig);
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->contains("mcpp")));
}

struct ShimViewTest__ReadableHomeWithoutVersionsIsObservedEmpty : ShimViewTest { void body_(); };

UTest ShimViewTest__ReadableHomeWithoutVersionsIsObservedEmpty_case{"ShimViewTest.ReadableHomeWithoutVersionsIsObservedEmpty", [] { ShimViewTest__ReadableHomeWithoutVersionsIsObservedEmpty f; luban::testkit::run_fixture(f); }};

void ShimViewTest__ReadableHomeWithoutVersionsIsObservedEmpty::body_() {
    writeHomeConfig(R"({"activeSubos": "default"})");
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->is_object()));
    expect(static_cast<bool>(root->empty()));
}

struct ShimViewTest__UnreadableEverywhereIsNulloptNeverEmpty : ShimViewTest { void body_(); };

UTest ShimViewTest__UnreadableEverywhereIsNulloptNeverEmpty_case{"ShimViewTest.UnreadableEverywhereIsNulloptNeverEmpty", [] { ShimViewTest__UnreadableEverywhereIsNulloptNeverEmpty f; luban::testkit::run_fixture(f); }};

void ShimViewTest__UnreadableEverywhereIsNulloptNeverEmpty::body_() {
    // A home whose config exists but cannot be parsed: no observed state,
    // not an empty database.
    writeHomeConfig("{ broken");
    auto root = xlings::load_versions_json(home_);
    expect(eq(root, std::nullopt));
}

// ── dbIndex codec ───────────────────────────────────────────────────
struct ShimViewTest__ProgramIndexMapsNamesToFilenameStems : ShimViewTest { void body_(); };

                                                                       

UTest ShimViewTest__ProgramIndexMapsNamesToFilenameStems_case{"ShimViewTest.ProgramIndexMapsNamesToFilenameStems", [] { ShimViewTest__ProgramIndexMapsNamesToFilenameStems f; luban::testkit::run_fixture(f); }};

                                                                       

void ShimViewTest__ProgramIndexMapsNamesToFilenameStems::body_() {
    xlings::xvm::VersionDB db;
    xlings::xvm::VInfo mcpp;
    mcpp.filename = "mcpp";
    mcpp.versions["1.0"] = xlings::xvm::VData{};
    db["mcpp"] = std::move(mcpp);
    xlings::xvm::VInfo sevenzip;   // DB key differs from the shim file name
    sevenzip.filename = "7z";
    sevenzip.versions["26.02"] = xlings::xvm::VData{};
    db["7zip"] = std::move(sevenzip);

    auto idx = xlings::xvm::program_index_to_json(db);
    expect(fatal(static_cast<bool>(idx.is_object())));
    expect(eq(idx["mcpp"], "mcpp"));
    expect(eq(idx["7zip"], "7z"));
}

// ── find_vinfo: the one-target answer ───────────────────────────────
struct ShimViewTest__HomeKnowsProgramViaIndexAndStem : ShimViewTest { void body_(); };

                                                                       

UTest ShimViewTest__HomeKnowsProgramViaIndexAndStem_case{"ShimViewTest.HomeKnowsProgramViaIndexAndStem", [] { ShimViewTest__HomeKnowsProgramViaIndexAndStem f; luban::testkit::run_fixture(f); }};

                                                                       

void ShimViewTest__HomeKnowsProgramViaIndexAndStem::body_() {
    writeHomeConfig(kHomeConfig);
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home_, "mcpp")));
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home_, "gcc")));
    // `7zz` is the DB KEY (index hit); `7z` is the FILENAME stem of that
    // key -- the same stem comparison the slow path performs. Both must
    // answer yes, and a name the index has never heard of must not.
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home_, "7zz")));
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home_, "7z")));
    expect(!static_cast<bool>(xlings::xvm::home_knows_program(home_, "absent")));
}

struct ShimViewTest__HomeKnowsProgramFallsBackToVersionsDbFile : ShimViewTest { void body_(); };

UTest ShimViewTest__HomeKnowsProgramFallsBackToVersionsDbFile_case{"ShimViewTest.HomeKnowsProgramFallsBackToVersionsDbFile", [] { ShimViewTest__HomeKnowsProgramFallsBackToVersionsDbFile f; luban::testkit::run_fixture(f); }};

void ShimViewTest__HomeKnowsProgramFallsBackToVersionsDbFile::body_() {
    // A migrated home: dbIndex absent from the config (older client wrote
    // it), the DB file carries the answer. The index miss must fall
    // through to the real database.
    writeHomeConfig(R"({"activeSubos": "default", "versions": {
      "mcpp": {"type": "program", "filename": "mcpp", "versions": {"1.0": {}}}}})");
    writeVersionsDbWrapper(R"({"mcpp": {"type": "program", "filename": "mcpp", "versions": {"1.0": {}}}})");
    expect(static_cast<bool>(xlings::xvm::home_knows_program(home_, "mcpp")));
    expect(!static_cast<bool>(xlings::xvm::home_knows_program(home_, "nope")));
}

// ── shim view cache ─────────────────────────────────────────────────
struct ShimViewTest__ViewStoreLoadRoundTrip : ShimViewTest { void body_(); };

                                                                       

UTest ShimViewTest__ViewStoreLoadRoundTrip_case{"ShimViewTest.ViewStoreLoadRoundTrip", [] { ShimViewTest__ViewStoreLoadRoundTrip f; luban::testkit::run_fixture(f); }};

                                                                       

void ShimViewTest__ViewStoreLoadRoundTrip::body_() {
    xlings::xvm::ShimView view;
    view.workspace["mcpp"] = "1.0";
    view.installed["mcpp"] = {"1.0", "0.9"};
    xlings::xvm::VInfo info;
    info.type = "program";
    info.filename = "mcpp";
    xlings::xvm::VData data;
    data.path = "/store/mcpp/1.0/bin";
    data.kind = "program";
    info.versions["1.0"] = data;
    view.slice["mcpp"] = std::move(info);

    std::map<std::string, xlings::xvm::ShimViewStat> fp;
    fp["/inputs/home"] = xlings::xvm::ShimViewStat{10, 100};
    fp["/inputs/subos"] = xlings::xvm::ShimViewStat{20, 200};

    xlings::xvm::store_shim_view(home_, "", "mcpp", fp, view);
    auto loaded = xlings::xvm::load_shim_view(home_, "", "mcpp", fp);
    expect(fatal(ne(loaded, std::nullopt)));
    expect(eq(loaded->workspace.at("mcpp"), "1.0"));
    expect(fatal(eq(loaded->installed.at("mcpp").size(), 2u)));
    expect(fatal(eq(loaded->slice.count("mcpp"), 1u)));
    expect(eq(loaded->slice.at("mcpp").versions.at("1.0").path, "/store/mcpp/1.0/bin"));
}

struct ShimViewTest__ViewMissesOnAnyFingerprintMismatch : ShimViewTest { void body_(); };

UTest ShimViewTest__ViewMissesOnAnyFingerprintMismatch_case{"ShimViewTest.ViewMissesOnAnyFingerprintMismatch", [] { ShimViewTest__ViewMissesOnAnyFingerprintMismatch f; luban::testkit::run_fixture(f); }};

void ShimViewTest__ViewMissesOnAnyFingerprintMismatch::body_() {
    xlings::xvm::ShimView view;
    view.workspace["mcpp"] = "1.0";
    std::map<std::string, xlings::xvm::ShimViewStat> fp;
    fp["/inputs/home"] = xlings::xvm::ShimViewStat{10, 100};
    xlings::xvm::store_shim_view(home_, "", "mcpp", fp, view);

    auto changed = fp;
    changed["/inputs/home"] = xlings::xvm::ShimViewStat{11, 100};
    expect(eq(xlings::xvm::load_shim_view(home_, "", "mcpp", changed), std::nullopt));

    auto extra = fp;
    extra["/inputs/subos"] = xlings::xvm::ShimViewStat{1, 1};
    expect(eq(xlings::xvm::load_shim_view(home_, "", "mcpp", extra), std::nullopt));

    auto fewer = fp;
    fewer.clear();
    expect(eq(xlings::xvm::load_shim_view(home_, "", "mcpp", fewer), std::nullopt));

    // Identical fingerprint: hit.
    expect(ne(xlings::xvm::load_shim_view(home_, "", "mcpp", fp), std::nullopt));
}

struct ShimViewTest__ViewMissesOnWrongProgramContextOrGarbage : ShimViewTest { void body_(); };

UTest ShimViewTest__ViewMissesOnWrongProgramContextOrGarbage_case{"ShimViewTest.ViewMissesOnWrongProgramContextOrGarbage", [] { ShimViewTest__ViewMissesOnWrongProgramContextOrGarbage f; luban::testkit::run_fixture(f); }};

void ShimViewTest__ViewMissesOnWrongProgramContextOrGarbage::body_() {
    xlings::xvm::ShimView view;
    view.workspace["mcpp"] = "1.0";
    std::map<std::string, xlings::xvm::ShimViewStat> fp;
    fp["/inputs/home"] = xlings::xvm::ShimViewStat{10, 100};

    xlings::xvm::store_shim_view(home_, "", "mcpp", fp, view);

    // Same bytes, different program name: the file is keyed by name, and a
    // mismatch is a miss, never a hit from a file that happens to parse.
    expect(eq(xlings::xvm::load_shim_view(home_, "", "gcc", fp), std::nullopt));

    // Different project context: different cache key, miss.
    expect(eq(xlings::xvm::load_shim_view(home_, "deadbeef", "mcpp", fp), std::nullopt));

    // Corrupt the cache file: miss, not an exception.
    auto cachePath = home_ / ".shim-view" / "mcpp.json";
    luban::platform::write_string_to_file(cachePath.string(), "{ oops");
    expect(eq(xlings::xvm::load_shim_view(home_, "", "mcpp", fp), std::nullopt));

    // A program name is one path component; anything carrying a separator
    // is refused outright, on store as well as load.
    xlings::xvm::store_shim_view(home_, "", "../evil", fp, view);
    std::error_code ec;
    expect(!static_cast<bool>(fs::is_regular_file(home_ / ".shim-view" / "..", ec)));
    expect(eq(xlings::xvm::load_shim_view(home_, "", "../evil", fp), std::nullopt));
}

// ── save-side dual write ────────────────────────────────────────────
//
// save_versions needs a live Config, which pins this test to the shape the
// e2e suites already cover; here the CONTRACT is pinned instead: the DB
// file's wrapped `versions` IS the versions map, so versions_from_json
// consumes it unchanged and the fallback in load_versions_json stays
// lossless.
struct ShimViewTest__VersionsDbRootShapeIsTheVersionsMap : ShimViewTest { void body_(); };

                                                                       
  
                                                                           
                                                                        
                                                                       
                                                                     
            
UTest ShimViewTest__VersionsDbRootShapeIsTheVersionsMap_case{"ShimViewTest.VersionsDbRootShapeIsTheVersionsMap", [] { ShimViewTest__VersionsDbRootShapeIsTheVersionsMap f; luban::testkit::run_fixture(f); }};

                                                                       
  
                                                                           
                                                                        
                                                                       
                                                                     
            
void ShimViewTest__VersionsDbRootShapeIsTheVersionsMap::body_() {
    writeHomeConfig(kHomeConfig);
    writeVersionsDbWrapper(dumpOf(R"({"solo": {"type": "program", "versions": {"2.0": {}}}})"));
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    auto db = xlings::xvm::versions_from_json(*root);
    expect(fatal(eq(db.count("solo"), 1u)));
    expect(eq(db["solo"].type, "program"));
}

// The cache never stores a view resolved from a file written within the
// last two seconds (shim_dispatch's fresh-write suppression), so an
// equal-length rewrite landing in the same mtime tick cannot be laundered
// into a stale hit. The suppression lives in the dispatcher; here the
// ENCODING side is pinned: a stat pair round-trips through the fingerprint
// JSON, and the explicit "absent" mark reads back as the same sentinel.
struct ShimViewTest__FingerprintAbsentMarkRoundTrips : ShimViewTest { void body_(); };

                                                                        
                                                                    
                                                                          
                                                                      
                                                                           
                                                                        
UTest ShimViewTest__FingerprintAbsentMarkRoundTrips_case{"ShimViewTest.FingerprintAbsentMarkRoundTrips", [] { ShimViewTest__FingerprintAbsentMarkRoundTrips f; luban::testkit::run_fixture(f); }};

                                                                        
                                                                    
                                                                          
                                                                      
                                                                           
                                                                        
void ShimViewTest__FingerprintAbsentMarkRoundTrips::body_() {
    xlings::xvm::ShimView view;
    view.workspace["mcpp"] = "1.0";
    std::map<std::string, xlings::xvm::ShimViewStat> fp;
    fp["/inputs/home"] = xlings::xvm::ShimViewStat{10, 100};
    fp["/inputs/gone"] = xlings::xvm::ShimViewStat{
        0, std::numeric_limits<std::int64_t>::min()};  // absent sentinel

    xlings::xvm::store_shim_view(home_, "", "mcpp", fp, view);
    // The absent mark is visible in the file as a word, not magic numbers.
    auto raw = luban::platform::read_file_to_string(
        (home_ / ".shim-view" / "mcpp.json").string());
    expect(ne(raw.find("\"absent\""), std::string::npos));

    // And a load whose fingerprint carries the same sentinel hits.
    auto loaded = xlings::xvm::load_shim_view(home_, "", "mcpp", fp);
    expect(fatal(ne(loaded, std::nullopt)));
    expect(eq(loaded->workspace.at("mcpp"), "1.0"));
}

}  // namespace

// ── Re-stamp after a non-versions RMW ───────────────────────────────

// An older client edited the config's `versions` after the last
// save_versions; the DB is stale. A later RMW of some OTHER key must not
// re-stamp it -- reproduced: it did, the next save_versions loaded the
// stale copy and wrote it back, and the older client's record vanished from
// both files.
struct ShimViewTest__RestampSkipsWhenVersionsDiffer : ShimViewTest { void body_(); };

                                                                       

                                                                
                                                                         
                                                                       
                                                                            
              
UTest ShimViewTest__RestampSkipsWhenVersionsDiffer_case{"ShimViewTest.RestampSkipsWhenVersionsDiffer", [] { ShimViewTest__RestampSkipsWhenVersionsDiffer f; luban::testkit::run_fixture(f); }};

                                                                       

                                                                
                                                                         
                                                                       
                                                                            
              
void ShimViewTest__RestampSkipsWhenVersionsDiffer::body_() {
    writeHomeConfig(kHomeConfig);
    writeVersionsDbWrapper(R"({"solo": {"type": "program", "versions": {"2.0": {}}}})");
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    auto written = nlohmann::json::parse(kHomeConfig);
    written["lang"] = "en";
    writeHomeConfig(written.dump(2));
    const auto before = nlohmann::json::parse(readVersionsDb())["stamp"];

    xlings::restamp_versions_db_if_equal(home_, written);

    expect(eq(nlohmann::json::parse(readVersionsDb())["stamp"], before));
    auto root = xlings::load_versions_json(home_);
    expect(fatal(ne(root, std::nullopt)));
    expect(static_cast<bool>(root->contains("mcpp")));   // the config, not the stale DB
    expect(!static_cast<bool>(root->contains("solo")));
}

struct ShimViewTest__RestampAppliesWhenVersionsEqual : ShimViewTest { void body_(); };

UTest ShimViewTest__RestampAppliesWhenVersionsEqual_case{"ShimViewTest.RestampAppliesWhenVersionsEqual", [] { ShimViewTest__RestampAppliesWhenVersionsEqual f; luban::testkit::run_fixture(f); }};

void ShimViewTest__RestampAppliesWhenVersionsEqual::body_() {
    writeHomeConfig(kHomeConfig);
    auto written = nlohmann::json::parse(kHomeConfig);
    writeVersionsDbWrapper(written["versions"].dump());
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    written["lang"] = "en";
    writeHomeConfig(written.dump(2));

    xlings::restamp_versions_db_if_equal(home_, written);

    std::error_code sec, tec;
    const auto cfg = home_ / ".xlings.json";
    expect(eq(nlohmann::json::parse(readVersionsDb())["stamp"].get<std::string>(), xlings::versions_db_stamp(fs::file_size(cfg, sec),
                                        fs::last_write_time(cfg, tec))));
}

struct ShimViewTest__RestampLeavesCorruptDbAlone : ShimViewTest { void body_(); };

UTest ShimViewTest__RestampLeavesCorruptDbAlone_case{"ShimViewTest.RestampLeavesCorruptDbAlone", [] { ShimViewTest__RestampLeavesCorruptDbAlone f; luban::testkit::run_fixture(f); }};

void ShimViewTest__RestampLeavesCorruptDbAlone::body_() {
    writeHomeConfig(kHomeConfig);
    writeVersionsDb("{not json");
    auto written = nlohmann::json::parse(kHomeConfig);
    xlings::restamp_versions_db_if_equal(home_, written);
    expect(eq(readVersionsDb(), "{not json"));
}
