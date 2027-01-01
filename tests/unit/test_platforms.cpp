// The platform a release is for, beside its version (design 2027-01-01 §4; xpkg §4.10): what a version says, which row of
// a lock answers a machine, and which of several installed releases a request means.
import std;
import xlings.core.platforms;
import xlings.core.semver;
import xlings.core.standing;
import xlings.core.system;
import xlings.core.view.declaration;
import xlings.core.xvm.db;
import xlings.core.xvm.types;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace platforms = xlings::platforms;
namespace lock = xlings::view::lock;
namespace xvm = xlings::xvm;

namespace {

// The machine a case is about, whatever the one it runs on is.
struct On {
    std::optional<xlings::System> before;
    explicit On(std::string os, std::string arch = "x86_64") : before(xlings::use_system(xlings::System{std::move(os), std::move(arch)})) {}
    On(const On&) = delete;
    ~On() { (void)xlings::use_system(std::move(before)); }
};

using Order = std::vector<std::string>;
const Order kImagesFirst{"openkal", "linux"};
const Order kOwnFirst{"linux", "openkal"};

xvm::VersionDB beside_() {
    xvm::VersionDB db;
    for (const auto* key : {"1.0.0", "1.0.0+openkal", "1.1.0", "2.0.0+openkal"}) db["tool"].versions[key] = {};
    return db;
}

}  // namespace

UTest Platforms__AVersionSaysItsPlatformAfterIt{"Platforms.AVersionSaysItsPlatformAfterIt", tag{"area:xim"}, clause{"PLATFORM-BESIDE"}, [] {
    const On linux_{"linux"};
    expect(platforms::split("23.1.3+openkal") == platforms::Version{"openkal", "23.1.3"});
    expect(platforms::split("^23+host") == platforms::Version{"linux", "^23"});
    expect(platforms::split("+openkal") == platforms::Version{"openkal", ""});
    expect(platforms::split("23.1.3") == platforms::Version{"", "23.1.3"});
    // What names no platform is the version's own, as a distribution's build number.
    expect(platforms::split("25.0.4+7") == platforms::Version{"", "25.0.4+7"});
    expect(platforms::split("25.0.4+7+openkal") == platforms::Version{"openkal", "25.0.4+7"});
    // The machine's own is written in no record; a request that is to mean it alone names it.
    expect(eq(platforms::key("openkal", "1.0"), "1.0+openkal"));
    expect(eq(platforms::key("linux", "1.0"), "1.0"));
    expect(eq(platforms::key("host", "1.0"), "1.0"));
    expect(eq(platforms::exact("1.0"), "1.0+linux"));
    expect(eq(platforms::exact("1.0+openkal"), "1.0+openkal"));
    expect(eq(platforms::stated("xim:llvm@23", "openkal"), "xim:llvm@23+openkal"));
    expect(eq(platforms::stated("llvm@23+openkal", "host"), "llvm@23+host"));
    expect(eq(platforms::stated("llvm", "openkal"), "llvm@+openkal"));
}};

UTest Platforms__WhereImagesStartAloneTheyAreTheMachinesOwn{"Platforms.WhereImagesStartAloneTheyAreTheMachinesOwn", tag{"area:xim"}, clause{"PLATFORM-BESIDE"}, [] {
    const On images{"openkal"};
    expect(eq(platforms::own(), "openkal"));
    expect(!platforms::foreign("openkal"));
    expect(platforms::foreign("linux"));
    expect(eq(platforms::key("openkal", "1.0"), "1.0"));
    expect(eq(platforms::key("linux", "1.0"), "1.0+linux"));
    const platforms::Here here{"openkal-x86_64"};
    expect(std::ranges::equal(here.rows(), Order{"openkal-x86_64"}));
}};

UTest Platforms__ATableOfConstraintsIsReadByTheOrder{"Platforms.ATableOfConstraintsIsReadByTheOrder", tag{"area:scope"}, clause{"PLATFORM-ORDER"}, [] {
    const On linux_{"linux"};
    const std::map<std::string, std::string, std::less<>> table{{"linux", "1"}, {"openkal", "2"}, {"default", "3"}};
    const auto of = [](const auto& t) {
        return [&t](std::string_view key) { const auto at = t.find(key); return at == t.end() ? std::nullopt : std::optional(at->second); };
    };
    expect(platforms::constraint(of(table)) == std::optional<std::string>("1"));
    expect(platforms::constraint(of(table), kImagesFirst) == std::optional<std::string>("2+openkal"));
    const std::map<std::string, std::string, std::less<>> rest{{"macosx", "1"}, {"default", "3"}};
    expect(platforms::constraint(of(rest), kImagesFirst) == std::optional<std::string>("3"));
}};

UTest Platforms__ARequestIsMetByTheOrderOrByThePlatformItNames{"Platforms.ARequestIsMetByTheOrderOrByThePlatformItNames", tag{"area:xvm"}, clause{"PLATFORM-STATED"}, [] {
    const On linux_{"linux"};
    const auto db = beside_();
    expect(eq(xvm::match_version(db, "tool", "1.0.0", kOwnFirst), "1.0.0"));
    expect(eq(xvm::match_version(db, "tool", "1.0.0", kImagesFirst), "1.0.0+openkal"));
    expect(eq(xvm::match_version(db, "tool", "1.0.0+openkal", kOwnFirst), "1.0.0+openkal"));
    expect(eq(xvm::match_version(db, "tool", "1.0.0+linux", kImagesFirst), "1.0.0"));
    expect(eq(xvm::match_version(db, "tool", "1", kOwnFirst), "1.1.0"));
    expect(eq(xvm::match_version(db, "tool", "1", kImagesFirst), "1.0.0+openkal"));
    // A version only one of them has is that one's, whatever the order; a platform that is named is the only one.
    expect(eq(xvm::match_version(db, "tool", "2", kOwnFirst), "2.0.0+openkal"));
    expect(eq(xvm::match_version(db, "tool", "2+linux", kOwnFirst), ""));
    expect(eq(xvm::pick_highest_version(db.at("tool").versions, kOwnFirst), "1.1.0"));
    expect(eq(xvm::pick_highest_version(db.at("tool").versions, kImagesFirst), "2.0.0+openkal"));
    // A platform and no version is its newest.
    expect(eq(xvm::match_version(db, "tool", "+openkal", kOwnFirst), "2.0.0+openkal"));
    expect(eq(xvm::match_version(db, "tool", "+linux", kImagesFirst), "1.1.0"));
    // Without an order a record's key means itself.
    expect(eq(xvm::match_version(db, "tool", "1.0.0"), "1.0.0"));
    expect(eq(xvm::match_version(db, "tool", "1.0.0+openkal"), "1.0.0+openkal"));
}};

UTest Platforms__AConstraintThatNamesAPlatformIsMetByItAlone{"Platforms.AConstraintThatNamesAPlatformIsMetByItAlone", tag{"area:xim"}, clause{"PLATFORM-STATED"}, [] {
    const On linux_{"linux"};
    expect(xlings::semver::satisfies_expr("23.1.3+openkal", "^23+openkal"));
    expect(xlings::semver::satisfies_expr("23.1.3+openkal", "^23"));
    expect(!xlings::semver::satisfies_expr("23.1.3", "^23+openkal"));
    expect(!xlings::semver::satisfies_expr("23.1.3+openkal", "^23+linux"));
    expect(!xlings::semver::satisfies_expr("22.1.0+openkal", "^23+openkal"));
}};

UTest Platforms__ALockHasARowForEachPlatformAndTheOrderAsksThem{"Platforms.ALockHasARowForEachPlatformAndTheOrderAsksThem", tag{"area:scope"}, clause{"SCOPE-LOCK"}, clause{"PLATFORM-ORDER"}, [] {
    const On linux_{"linux"};
    const platforms::Here here{"linux-x86_64", kImagesFirst};
    expect(std::ranges::equal(here.rows(), Order{"openkal-x86_64", "linux-x86_64"}));
    lock::Lock l;
    const std::vector<std::string> declared{"xim:tool"};
    const std::vector<lock::Node> closure{{.id = "xim:tool", .version = "2.0.0", .deps = {"xim:okrun"}, .platform = "openkal"},
                                          {.id = "xim:okrun", .version = "0.10.5"}};
    lock::record(l, here, closure, declared);
    const auto text = lock::render(l);
    expect(text.contains("id = \"xim:tool\"\nversion = \"2.0.0\"\nplatform = \"openkal-x86_64\"")) << text;
    expect(text.contains("id = \"xim:okrun\"\nversion = \"0.10.5\"\nplatform = \"linux-x86_64\"")) << text;
    const auto* row = lock::find(l, "xim:tool", here);
    expect(fatal(row != nullptr));
    expect(eq(lock::version_of(*row, here), "2.0.0+openkal"));
    // What is kept for an image holds on another system of that processor, and not on another processor.
    const platforms::Here mac{"macosx-x86_64", Order{"macosx", "openkal"}};
    expect(lock::find(l, "xim:tool", mac) != nullptr);
    expect(lock::find(l, "xim:okrun", mac) == nullptr);
    expect(lock::find(l, "xim:tool", platforms::Here{"linux-aarch64", kImagesFirst}) == nullptr);
}};

// A record's word for a release of another platform is in records; a person reads the platform beside the version, and a
// command that is shown can be run as it stands.
UTest Platforms__APersonReadsThePlatformBesideTheVersion{"Platforms.APersonReadsThePlatformBesideTheVersion", tag{"area:ui"}, clause{"PLATFORM-BESIDE"}, [] {
    const On linux_{"linux"};
    const std::vector<std::pair<std::string, std::string>> texts{
        {"xim:jq@1.9.0+openkal installed, but 'jq' still resolves to 1.8.1", "xim:jq@1.9.0 · openkal installed, but 'jq' still resolves to 1.8.1"},
        {"xlings use jq 1.9.0+openkal", "xlings use jq 1.9.0 --platform openkal"},
        {"to switch: xlings install xim:jq@1.9.0+openkal -y", "to switch: xlings install xim:jq@1.9.0 --platform openkal -y"},
        {"run `xlings remove jq@1.8.1+linux`", "run `xlings remove jq@1.8.1 --platform linux`"},
        {"run `xlings update`: jq 1.8.1+linux stays", "run `xlings update`: jq 1.8.1 · linux stays"},
        {"xlings install jq@+linux", "xlings install jq --platform linux"},
        {"'plain@+openkal' not in current index", "'plain · openkal' not in current index"},
        {"so +linux would not run here", "so linux would not run here"},
        {"xlings 2027.1.2.1+openkal is out", "xlings 2027.1.2.1 · openkal is out"},
        {"a 1.0+openkal.", "a 1.0 · openkal."},
        {"jq 1.7+openkal, 1.8+linux\nxlings use jq 1.7+openkal", "jq 1.7 · openkal, 1.8 · linux\nxlings use jq 1.7 --platform openkal"},
    };
    for (const auto& [record, person] : texts) expect(eq(platforms::said(record), person));
    // What is no release stays as it is: a path, a distribution's build number, a name.
    for (const std::string same : {"/h/data/xpkgs/xim-x-jq/1.9.0+openkal/bin", "xim-x-jq/1.9.0+openkal", "jdk 25.0.4+7", "1.0+openkal-rc", "c++ linux", "1.0+linuxbrew", "+"})
        expect(eq(platforms::said(same), same));
}};

// Where one of several versions is of another platform, each says its own; a command names a platform beside what it had.
UTest Platforms__VersionsOfSeveralPlatformsAreToldApart{"Platforms.VersionsOfSeveralPlatformsAreToldApart", tag{"area:ui"}, clause{"PLATFORM-BESIDE"}, [] {
    using Keys = std::vector<std::string>;
    const On linux_{"linux"};
    expect(platforms::told_apart({"1.1.0", "1.0.0"}) == Keys{"1.1.0", "1.0.0"});
    expect(platforms::told_apart({"2.0.0+openkal", "1.0.0"}) == Keys{"2.0.0+openkal", "1.0.0+linux"});
    expect(eq(platforms::unstated("xim:jq@1.9.0+openkal"), "xim:jq@1.9.0"));
    expect(eq(platforms::unstated("jq@+openkal"), "jq"));
    expect(eq(platforms::unstated("jq"), "jq"));
    expect(eq(platforms::unstated("jdk@25.0.4+7"), "jdk@25.0.4+7"));
}};

// A declaration says which version, and which platform only where it states one: then `use` changes between those it admits.
UTest Platforms__ADeclarationThatStatesNoPlatformAdmitsEach{"Platforms.ADeclarationThatStatesNoPlatformAdmitsEach", tag{"area:xvm"}, clause{"PLATFORM-BESIDE"}, [] {
    const On linux_{"linux"};
    const auto db = beside_();
    for (const auto& order : {kOwnFirst, kImagesFirst}) {
        expect(xvm::declaration_selects(db, "tool", "1.0.0", "1.0.0", order));
        expect(xvm::declaration_selects(db, "tool", "1.0.0", "1.0.0+openkal", order));
        expect(!xvm::declaration_selects(db, "tool", "1.0.0", "1.1.0", order));
        expect(!xvm::declaration_selects(db, "tool", "1.0.0", "2.0.0+openkal", order));
        // A range is met by the newest it admits, on each of them.
        expect(xvm::declaration_selects(db, "tool", "^1", "1.1.0", order));
        expect(!xvm::declaration_selects(db, "tool", "^1", "1.0.0", order));
        expect(xvm::declaration_selects(db, "tool", "^1", "1.0.0+openkal", order));
        // And one that states a platform admits that one's alone.
        expect(!xvm::declaration_selects(db, "tool", "1.0.0+openkal", "1.0.0", order));
        expect(xvm::declaration_selects(db, "tool", "1.0.0+linux", "1.0.0", order));
        expect(!xvm::declaration_selects(db, "tool", "1.0.0+linux", "1.0.0+openkal", order));
    }
}};

// What a build tool asks before it opens a home: the nearest declaration that states an order says it, and a person's own
// home in a Luban system goes by the system's.
UTest Platforms__AProgramAsksTheOrderWhereItStands{"Platforms.AProgramAsksTheOrderWhereItStands", tag{"area:xim"}, clause{"PLATFORM-ORDER"}, [] {
    namespace fs = std::filesystem;
    namespace standing = xlings::standing;
    const On linux_{"linux"};
    const auto root = fs::temp_directory_path() / "xlings_standing_test";
    fs::remove_all(root);
    const auto declares = [&](const fs::path& file, std::string_view text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file) << text;
    };
    const auto home = root / "home", system = root / "system", project = root / "project";
    fs::create_directories(home / "subos/current");
    fs::create_directories(project);
    const standing::System luban{system, "h1"};
    expect(standing::declared_platforms({.home = home, .project = project}, std::nullopt).empty());
    declares(system / "subos/h1/xlings.toml", "[subos]\nplatforms = [\"openkal\", \"host\"]\n");
    expect(standing::declared_platforms({.home = home, .project = project}, std::nullopt).empty());
    expect(standing::declared_platforms({.home = home, .project = project}, luban) == kImagesFirst);
    expect(standing::declared_platforms({.home = system}, luban) == kImagesFirst);
    expect(standing::declared_platforms({}, luban) == kImagesFirst);
    // Each nearer one is asked first; a platform nothing starts here is left out, unless a runner is stated for it.
    declares(home / "subos/current/xlings.toml", "[subos]\nplatforms = [\"host\", \"openkal\"]\n");
    declares(home / "subos/two/xlings.toml", "[subos]\nplatforms = [\"windows\", \"openkal\"]\n");
    expect(standing::declared_platforms({.home = home}, luban) == kOwnFirst);
    expect(standing::declared_platforms({.home = home, .active = "two"}, luban) == Order{"openkal"});
    declares(home / "subos/two/xlings.toml", "[subos]\nplatforms = [\"windows\", \"openkal\"]\n[runners]\nwindows-x86_64 = \"xim:wine@9\"\n");
    expect(standing::declared_platforms({.home = home, .active = "two"}, luban) == Order{"windows", "openkal"});
    declares(project / "xlings.toml", "[subos]\nplatforms = [\"openkal\", \"host\"]\n");
    expect(standing::declared_platforms({.home = home, .project = project}, luban) == kImagesFirst);
}};
