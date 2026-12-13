// "auto" has to be able to return something other than "en".
//
// THE BUG THIS LOCKS DOWN
//
// `get_system_language()` used to build `std::locale("")` and catch the
// failure into `return "en"`. Measured on both libcs with LANG=en_US.UTF-8:
//
//     glibc dynamic   setlocale -> (null)          std::locale("") threw
//     musl static     setlocale -> en_US.UTF-8     std::locale("") threw
//
// musl's newlocale() supports only C/POSIX, so libstdc++ throws for every real
// locale name -- and the RELEASED Linux binary is static musl. glibc only
// works when that exact locale was generated on the target machine. So the
// "follow the system language" feature could only ever answer "en", and
// "the system really is English" was indistinguishable from "detection failed".
//
// These tests would fail against that implementation, which is the only reason
// they are worth having.

import std;
import luban.platform;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace {

void set_env_(const char* k, const char* v) {
    if (v) luban::testkit::set_env(k, v); else luban::testkit::unset_env(k);
}

// Restores whatever the harness was started with, so these tests do not leak
// a locale into the rest of the binary.
struct LocaleEnv {
    void SetUp() {
        for (auto* k : kKeys) {
            const char* v = std::getenv(k);
            saved_.emplace_back(k, v ? std::optional<std::string>{v}
                                     : std::nullopt);
            set_env_(k, nullptr);
        }
    }
    void TearDown() {
        for (auto& [k, v] : saved_) set_env_(k, v ? v->c_str() : nullptr);
    }
    static constexpr const char* kKeys[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
    std::vector<std::pair<const char*, std::optional<std::string>>> saved_;
};

}  // namespace


struct LocaleEnv__ChineseSystemIsDetectedAsChinese : LocaleEnv { void body_(); };

UTest LocaleEnv__ChineseSystemIsDetectedAsChinese_case{"LocaleEnv.ChineseSystemIsDetectedAsChinese", except{mcpplibs::mtest::platform::windows}, [] { LocaleEnv__ChineseSystemIsDetectedAsChinese f; luban::testkit::run_fixture(f); }};

void LocaleEnv__ChineseSystemIsDetectedAsChinese::body_() {
    set_env_("LANG", "zh_CN.UTF-8");
    // The whole point of the feature. The old implementation returned "en"
    // here on every released Linux binary.
    expect(eq(luban::platform::get_system_language(), "zh"));
}

struct LocaleEnv__PrecedenceIsLcAllThenLcMessagesThenLang : LocaleEnv { void body_(); };

UTest LocaleEnv__PrecedenceIsLcAllThenLcMessagesThenLang_case{"LocaleEnv.PrecedenceIsLcAllThenLcMessagesThenLang", except{mcpplibs::mtest::platform::windows}, [] { LocaleEnv__PrecedenceIsLcAllThenLcMessagesThenLang f; luban::testkit::run_fixture(f); }};

void LocaleEnv__PrecedenceIsLcAllThenLcMessagesThenLang::body_() {
    set_env_("LANG", "de_DE.UTF-8");
    expect(eq(luban::platform::get_system_language(), "de"));

    set_env_("LC_MESSAGES", "fr_FR.UTF-8");
    expect(eq(luban::platform::get_system_language(), "fr"));

    // LC_ALL overrides everything -- that is what it is for, and getting the
    // order wrong shows up only on machines that set more than one.
    set_env_("LC_ALL", "zh_CN.UTF-8");
    expect(eq(luban::platform::get_system_language(), "zh"));
}

struct LocaleEnv__CAndPosixMeanNoLocalisation : LocaleEnv { void body_(); };

UTest LocaleEnv__CAndPosixMeanNoLocalisation_case{"LocaleEnv.CAndPosixMeanNoLocalisation", except{mcpplibs::mtest::platform::windows}, [] { LocaleEnv__CAndPosixMeanNoLocalisation f; luban::testkit::run_fixture(f); }};

void LocaleEnv__CAndPosixMeanNoLocalisation::body_() {
    set_env_("LANG", "C");
    expect(eq(luban::platform::get_system_language(), "en"));
    set_env_("LANG", "POSIX");
    expect(eq(luban::platform::get_system_language(), "en"));
}

struct LocaleEnv__NothingSetFallsBackToEnglish : LocaleEnv { void body_(); };

UTest LocaleEnv__NothingSetFallsBackToEnglish_case{"LocaleEnv.NothingSetFallsBackToEnglish", except{mcpplibs::mtest::platform::windows}, [] { LocaleEnv__NothingSetFallsBackToEnglish f; luban::testkit::run_fixture(f); }};

void LocaleEnv__NothingSetFallsBackToEnglish::body_() {
    expect(eq(luban::platform::get_system_language(), "en"));
}

struct LocaleEnv__EmptyValueIsTreatedAsUnset : LocaleEnv { void body_(); };

UTest LocaleEnv__EmptyValueIsTreatedAsUnset_case{"LocaleEnv.EmptyValueIsTreatedAsUnset", except{mcpplibs::mtest::platform::windows}, [] { LocaleEnv__EmptyValueIsTreatedAsUnset f; luban::testkit::run_fixture(f); }};

void LocaleEnv__EmptyValueIsTreatedAsUnset::body_() {
    // `LANG=` is how a wrapper script clears an inherited value; treating the
    // empty string as a language would yield "".
    set_env_("LANG", "");
    expect(eq(luban::platform::get_system_language(), "en"));
}

struct LocaleEnv__TagIsCutAtTheFirstSeparatorAndLowercased : LocaleEnv { void body_(); };

UTest LocaleEnv__TagIsCutAtTheFirstSeparatorAndLowercased_case{"LocaleEnv.TagIsCutAtTheFirstSeparatorAndLowercased", except{mcpplibs::mtest::platform::windows}, [] { LocaleEnv__TagIsCutAtTheFirstSeparatorAndLowercased f; luban::testkit::run_fixture(f); }};

void LocaleEnv__TagIsCutAtTheFirstSeparatorAndLowercased::body_() {
    for (auto* tag : { "zh_CN.UTF-8", "zh-CN", "zh.UTF-8", "zh@pinyin", "ZH_CN" }) {
        set_env_("LANG", tag);
        expect(eq(luban::platform::get_system_language(), "zh")) << tag;
    }
}


UTest SystemLanguage__AlwaysAnswersSomething{"SystemLanguage.AlwaysAnswersSomething", [] {
    // Whatever the host is, the answer is a non-empty lowercase tag: callers
    // index a table with it.
    const auto lang = luban::platform::get_system_language();
    expect(!static_cast<bool>(lang.empty()));
    expect(eq(lang, std::string(lang | std::views::transform([](char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }) | std::ranges::to<std::string>())));
}};
