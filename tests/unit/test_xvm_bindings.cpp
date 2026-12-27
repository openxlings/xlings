// tests/unit/test_xvm_bindings.cpp — the version database, its JSON round-trip, and the binding tree (part 1 of 6):
// registration, selection, removal and the xim -> xvm adapter.
//
// Split by size alone (files under 2000 lines); section order and contents are those of the
// former single file. Each part makes its first xvm::VersionDB inside a test body: GCC 16 ICEs
// (finish_member_declaration, stl_map.h:107) when the first instantiation of
// std::map<std::string, xvm::VInfo> in a translation unit comes from a namespace-scope helper.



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
import xlings.core.xvm.materialize;
import xlings.core.xim.commands;
import xlings.core.xim.repo;
import xlings.core.xim.extract;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.groups;
import xlings.core.xvm.bindings;
import xlings.core.xvm.removal;
import xlings.core.xvm.registration;
import xlings.core.xvm.errors;
import xlings.core.xvm.inspect;
import xlings.core.xvm.lock;
import xlings.core.xvm.switch_plan;
import xlings.core.xvm.shim;
import xlings.core.xvm.commands;
import xlings.compat;
import xlings.core.config;
import xlings.core.home_config;
import luban.platform;
import nlohmann.json;
import xlings.core.xself;
import xlings.core.profile;
import xlings.subos.gpu;
import xlings.core.xim.downloader;
import xlings.runtime;
import xlings.capabilities;
import luban.http;
import luban.sha.sha256;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import mcpplibs.cmdline;

import mcpplibs.os;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace cap = luban::testkit::cap;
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
        luban::platform::set_env_variable(name, std::string(value));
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
// xvm types tests
// ============================================================

UTest XvmTypesTest__VDataConstruction{"XvmTypesTest.VDataConstruction", [] {
    xlings::xvm::VData vdata;
    vdata.path = "/usr/bin";
    vdata.alias.push_back("15");
    vdata.envs["GCC_HOME"] = "/usr/lib/gcc";

    expect(eq(vdata.path, "/usr/bin"));
    expect(fatal(eq(vdata.alias.size(), 1u)));
    expect(eq(vdata.alias[0], "15"));
    expect(fatal(eq(vdata.envs.size(), 1u)));
    expect(eq(vdata.envs.at("GCC_HOME"), "/usr/lib/gcc"));
}};

UTest XvmTypesTest__VInfoConstruction{"XvmTypesTest.VInfoConstruction", [] {
    xlings::xvm::VInfo info;
    info.type = "program";
    info.filename = "gcc";

    xlings::xvm::VData vdata;
    vdata.path = "/usr/bin";
    info.versions["15.1.0"] = std::move(vdata);

    info.bindings["g++"]["15.1.0"] = "g++-15";

    expect(eq(info.type, "program"));
    expect(eq(info.filename, "gcc"));
    expect(eq(info.versions.size(), 1u));
    expect(static_cast<bool>(info.versions.contains("15.1.0")));
    expect(eq(info.bindings["g++"]["15.1.0"], "g++-15"));
}};

UTest XvmTypesTest__VersionDBAndWorkspace{"XvmTypesTest.VersionDBAndWorkspace", [] {
    xlings::xvm::VersionDB db;
    expect(static_cast<bool>(db.empty()));

    xlings::xvm::VInfo info;
    info.type = "program";
    db["gcc"] = std::move(info);
    expect(eq(db.size(), 1u));

    xlings::xvm::Workspace ws;
    ws["gcc"] = "15.1.0";
    expect(eq(ws["gcc"], "15.1.0"));
}};

// ============================================================
// xvm db tests
// ============================================================
UTest XvmDbTest__AddAndRemoveVersion{"XvmDbTest.AddAndRemoveVersion", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin", "program", "gcc");
    expect(static_cast<bool>(xlings::xvm::has_target(db, "gcc")));
    expect(static_cast<bool>(xlings::xvm::has_version(db, "gcc", "15.1.0")));

    xlings::xvm::add_version(db, "gcc", "14.2.0", "/opt/gcc14/bin", "program", "gcc");
    expect(static_cast<bool>(xlings::xvm::has_version(db, "gcc", "14.2.0")));

    auto all = xlings::xvm::get_all_versions(db, "gcc");
    expect(eq(all.size(), 2u));

    expect(fatal(static_cast<bool>(xlings::xvm::remove_version(db, "gcc", "14.2.0").has_value())));
    expect(!static_cast<bool>(xlings::xvm::has_version(db, "gcc", "14.2.0")));
    expect(static_cast<bool>(xlings::xvm::has_version(db, "gcc", "15.1.0")));

    // Remove last version removes the target entirely
    expect(fatal(static_cast<bool>(xlings::xvm::remove_version(db, "gcc", "15.1.0").has_value())));
    expect(!static_cast<bool>(xlings::xvm::has_target(db, "gcc")));
}};

// The version key and the command-line coordinate put the namespace on
// OPPOSITE sides, and every renderer used to format the key form. `xlings
// install mcpp@local:0.0.27` is not a typo the user can fix -- it parses as a
// version named `local:0.0.27`, which no package has.
UTest XvmDbTest__DisplayCoordinatePutsTheNamespaceInFront{"XvmDbTest.DisplayCoordinatePutsTheNamespaceInFront", [] {
    expect(eq(xlings::xvm::display_coordinate("mcpp", "local:0.0.27"), "local:mcpp@0.0.27"));
    expect(eq(xlings::xvm::display_coordinate("VBoxHeadless", "config:7.2.8"), "config:VBoxHeadless@7.2.8"));
    expect(eq(xlings::xvm::display_coordinate("llvm", "20.1.7"), "llvm@20.1.7"));
    expect(eq(xlings::xvm::display_coordinate("gcc", ""), "gcc"));
}};

// The rendered form has to be the form the catalog accepts, or the printed
// remedy is a string that only looks like a command.
UTest XvmDbTest__DisplayCoordinateRoundTripsThroughTheCatalogParser{"XvmDbTest.DisplayCoordinateRoundTripsThroughTheCatalogParser", [] {
    struct Case { const char* target; const char* versionKey;
                  const char* ns; const char* version; };
    const Case cases[] = {
        {"mcpp", "local:0.0.27", "local", "0.0.27"},
        {"freetype", "fromsource:2.13.2", "fromsource", "2.13.2"},
        {"llvm", "20.1.7", "", "20.1.7"},
    };
    for (const auto& c : cases) {
        const auto rendered =
            xlings::xvm::display_coordinate(c.target, c.versionKey);
        const auto parsed = xlings::xim::parse_package_target(rendered);
        expect(eq(parsed.namespaceName, c.ns)) << rendered;
        expect(eq(parsed.name, c.target)) << rendered;
        expect(eq(parsed.version, c.version)) << rendered;
    }
}};

UTest XvmDbTest__FuzzyVersionMatch{"XvmDbTest.FuzzyVersionMatch", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin");
    xlings::xvm::add_version(db, "gcc", "14.2.0", "/opt/gcc14/bin");
    xlings::xvm::add_version(db, "gcc", "14.1.0", "/opt/gcc141/bin");
    xlings::xvm::add_version(db, "gcc", "13.3.0", "/opt/gcc13/bin");

    // Exact match
    expect(eq(xlings::xvm::match_version(db, "gcc", "15.1.0"), "15.1.0"));

    // Prefix match: "15" -> "15.1.0"
    expect(eq(xlings::xvm::match_version(db, "gcc", "15"), "15.1.0"));

    // Prefix match: "14" -> "14.2.0" (highest)
    expect(eq(xlings::xvm::match_version(db, "gcc", "14"), "14.2.0"));

    // Prefix match: "14.1" -> "14.1.0"
    expect(eq(xlings::xvm::match_version(db, "gcc", "14.1"), "14.1.0"));

    // No match
    expect(eq(xlings::xvm::match_version(db, "gcc", "16"), ""));
    expect(eq(xlings::xvm::match_version(db, "nonexistent", "1"), ""));
}};

// Program versions and flavors (xpkg §7.2, libxpkg 0.0.79): several distributions register `gcc`
// and `java`. A request with no flavor selects among the unflavored versions, and among the
// flavored ones only when none matches -- the one flavor that does, or nothing, naming them; a
// request ending in a flavor selects within it. Before, `16.1` matched `16.1.0` and `16.1.0-musl`
// alike and their order was where they stood.
UTest XvmDbTest__AFlavorIsSelectedWhenNamedOrWhenItIsTheOnlyAnswer{"XvmDbTest.AFlavorIsSelectedWhenNamedOrWhenItIsTheOnlyAnswer", [] {
    namespace xvm = xlings::xvm;
    xvm::VersionDB db;
    auto flavored = [&](const char* target, std::string base, std::string flavor) {
        xvm::add_version(db, target, base + "-" + flavor, "/x");
        db[target].versions[base + "-" + flavor].flavor = flavor;
    };
    xvm::add_version(db, "gcc", "16.1.0", "/x");
    xvm::add_version(db, "gcc", "16.2.0", "/x");
    flavored("gcc", "16.1.0", "musl");
    flavored("gcc", "16.1.0", "aarch64-musl");
    expect(eq(xvm::match_version(db, "gcc", "16.1"), "16.1.0"));
    expect(eq(xvm::match_version(db, "gcc", "16"), "16.2.0"));
    expect(eq(xvm::match_version(db, "gcc", "16.1-musl"), "16.1.0-musl"));
    expect(eq(xvm::match_version(db, "gcc", "16-aarch64-musl"), "16.1.0-aarch64-musl"));
    expect(eq(xvm::match_version(db, "gcc", "16.1.0-musl"), "16.1.0-musl"));
    expect(eq(xvm::pick_highest_version(db.at("gcc").versions), "16.2.0"));
    expect(static_cast<bool>(xvm::versions_matching(db, "gcc", "16.1").empty()));

    // No unflavored line: one flavor is taken, several are named and none is taken.
    flavored("java", "25.0.4", "zulu");
    expect(eq(xvm::match_version(db, "java", "25"), "25.0.4-zulu"));
    expect(eq(xvm::pick_highest_version(db.at("java").versions), "25.0.4-zulu"));
    flavored("java", "25.0.4", "temurin");
    flavored("java", "21.0.9", "temurin");
    expect(eq(xvm::match_version(db, "java", "25"), ""));
    expect(eq(xvm::versions_matching(db, "java", "25"), std::vector<std::string>{"25.0.4-temurin", "25.0.4-zulu"}));
    expect(eq(xvm::match_version(db, "java", "21"), "21.0.9-temurin"));
    expect(eq(xvm::match_version(db, "java", "25-zulu"), "25.0.4-zulu"));
    expect(eq(xvm::pick_highest_version(db.at("java").versions), ""));
    expect(eq(xvm::versions_matching(db, "java", "latest").size(), 2u));

    // A key an older xlings registered, its flavor spelled into it, is a version with none: the
    // release is told from it by its spelling, every time.
    xvm::add_version(db, "cc", "16.1.0-musl", "/x");
    xvm::add_version(db, "cc", "16.1.0", "/x");
    expect(eq(xvm::match_version(db, "cc", "16.1"), "16.1.0"));
}};

UTest XvmDbTest__GetActiveVersion{"XvmDbTest.GetActiveVersion", [] {
    xlings::xvm::Workspace ws;
    ws["gcc"] = "15.1.0";
    ws["node"] = "22.0.0";

    expect(eq(xlings::xvm::get_active_version(ws, "gcc"), "15.1.0"));
    expect(eq(xlings::xvm::get_active_version(ws, "node"), "22.0.0"));
    expect(eq(xlings::xvm::get_active_version(ws, "python"), ""));
}};

UTest XvmDbTest__GetVDataAndVInfo{"XvmDbTest.GetVDataAndVInfo", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin", "program", "gcc");

    auto* vinfo = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(vinfo, nullptr)));
    expect(eq(vinfo->type, "program"));
    expect(eq(vinfo->filename, "gcc"));

    auto* vdata = xlings::xvm::get_vdata(db, "gcc", "15.1.0");
    expect(fatal(ne(vdata, nullptr)));
    expect(eq(vdata->path, "/usr/bin"));

    expect(eq(xlings::xvm::get_vdata(db, "gcc", "99.0.0"), nullptr));
    expect(eq(xlings::xvm::get_vinfo(db, "nonexistent"), nullptr));
}};

UTest XvmDbTest__AddVersionStoresMaterializationMetadataPerVersion{"XvmDbTest.AddVersionStoresMaterializationMetadataPerVersion", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "tool", "1.0.0", "/provider-a", "program", "tool-a", "", "repo-a");
    xlings::xvm::add_version(
        db, "tool", "2.0.0", "/provider-b", "lib", "libtool-b.so", "", "repo-b");

    const auto* first =
        xlings::xvm::get_vdata(db, "tool", "repo-a:1.0.0");
    expect(fatal(ne(first, nullptr)));
    expect(eq(first->kind, "program"));
    expect(eq(first->sourceName, "tool-a"));
    expect(eq(first->destinationName, "tool"));

    const auto* second =
        xlings::xvm::get_vdata(db, "tool", "repo-b:2.0.0");
    expect(fatal(ne(second, nullptr)));
    expect(eq(second->kind, "lib"));
    expect(eq(second->sourceName, "libtool-b.so"));
    expect(eq(second->destinationName, "libtool-b.so"));

    const auto* legacyInfo = xlings::xvm::get_vinfo(db, "tool");
    expect(fatal(ne(legacyInfo, nullptr)));
    expect(eq(legacyInfo->type, "program"));
    expect(eq(legacyInfo->filename, "tool-a"));
}};

UTest XvmDbTest__AddVersionPreservesVirtualGroupWithoutProgramPayload{"XvmDbTest.AddVersionPreservesVirtualGroupWithoutProgramPayload", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "provider-root", "1.0.0", "/provider", "group");

    const auto* root =
        xlings::xvm::get_vdata(db, "provider-root", "1.0.0");
    expect(fatal(ne(root, nullptr)));
    expect(eq(root->kind, "group"));
    expect(static_cast<bool>(root->sourceName.empty()));
    expect(static_cast<bool>(root->destinationName.empty()));

    const auto* legacyInfo = xlings::xvm::get_vinfo(db, "provider-root");
    expect(fatal(ne(legacyInfo, nullptr)));
    expect(eq(legacyInfo->type, "group"));
    expect(static_cast<bool>(legacyInfo->filename.empty()));
}};

UTest XvmDbTest__GetBinding{"XvmDbTest.GetBinding", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin");
    db["gcc"].bindings["g++"]["15.1.0"] = "g++-15";
    db["gcc"].bindings["g++"]["14.2.0"] = "g++-14";

    expect(eq(xlings::xvm::get_binding(db, "gcc", "g++", "15.1.0"), "g++-15"));
    expect(eq(xlings::xvm::get_binding(db, "gcc", "g++", "14.2.0"), "g++-14"));
    expect(eq(xlings::xvm::get_binding(db, "gcc", "g++", "99.0.0"), ""));
    expect(eq(xlings::xvm::get_binding(db, "gcc", "clang", "15.1.0"), ""));
}};

UTest XvmDbTest__ExpandPath{"XvmDbTest.ExpandPath", [] {
    expect(eq(xlings::xvm::expand_path("${XLINGS_HOME}/data/xpkgs/gcc", "/home/user/.xlings"), "/home/user/.xlings/data/xpkgs/gcc"));
    expect(eq(xlings::xvm::expand_path("/absolute/path", "/home/user/.xlings"), "/absolute/path"));
    expect(eq(xlings::xvm::expand_path("${XLINGS_HOME}/a/${XLINGS_HOME}/b", "/X"), "/X/a//X/b"));
    expect(eq(xlings::xvm::expand_path("no_placeholder", "/X"), "no_placeholder"));
}};

// ============================================================
// xvm JSON serialization tests
// ============================================================

namespace {

nlohmann::json valid_binding_group_json() {
    return {
        {"provider", "repo:provider"},
        {"version", "1.0.0"},
        {"group", "provider-group"},
        {"rootTarget", "provider-root"},
        {"rootVersion", "1.0.0"},
    };
}

xlings::xvm::VData reload_vdata(const xlings::xvm::VData& data) {
    return xlings::xvm::vdata_from_json(
        xlings::xvm::vdata_to_json(data));
}

void expect_single_binding_integrity_issue(
    const xlings::xvm::VData& data,
    std::string_view code,
    std::string_view path) {
    expect(fatal(eq(data.bindingIntegrityIssues.size(), 1u)));
    expect(eq(data.bindingIntegrityIssues[0].code, code));
    expect(eq(data.bindingIntegrityIssues[0].path, path));
}

void expect_metadata_integrity_failure(
    const xlings::xvm::VData& data,
    std::string_view code,
    std::string_view path) {
    xlings::xvm::VersionDB db;
    db["subject"].type = "program";
    db["subject"].versions["1.0.0"] = data;

    auto result =
        xlings::xvm::resolve_binding_selection(db, "subject", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue));
    expect(eq(result.error().target, "subject"));
    expect(eq(result.error().version, "1.0.0"));
    expect(ne(result.error().message.find(code), std::string::npos));
    expect(ne(result.error().message.find(path), std::string::npos));
}

}  // namespace

UTest XvmJsonTest__VDataRoundTrip{"XvmJsonTest.VDataRoundTrip", [] {
    xlings::xvm::VData original;
    original.path = "/usr/bin";
    original.alias = {"15", "latest"};
    original.envs["GCC_HOME"] = "/usr/lib/gcc";
    original.envs["PATH"] = "/usr/bin";

    auto j = xlings::xvm::vdata_to_json(original);
    auto restored = xlings::xvm::vdata_from_json(j);

    expect(eq(restored.path, original.path));
    expect(eq(restored.alias, original.alias));
    expect(eq(restored.envs, original.envs));
}};

UTest XvmJsonTest__VDataMinimal{"XvmJsonTest.VDataMinimal", [] {
    xlings::xvm::VData original;
    original.path = "/usr/bin";
    // No alias, no envs

    auto j = xlings::xvm::vdata_to_json(original);
    expect(!static_cast<bool>(j.contains("alias")));
    expect(!static_cast<bool>(j.contains("envs")));

    auto restored = xlings::xvm::vdata_from_json(j);
    expect(eq(restored.path, "/usr/bin"));
    expect(static_cast<bool>(restored.alias.empty()));
    expect(static_cast<bool>(restored.envs.empty()));
}};

UTest XvmJsonTest__BindingGroupManifestAndMaterializationRoundTrip{"XvmJsonTest.BindingGroupManifestAndMaterializationRoundTrip", [] {
    xlings::xvm::VData original;
    original.path = "/pkg/gcc-15";
    original.kind = "group";
    original.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "xim:gcc",
        .providerVersion = "15.1.0",
        .group = "xim-gnu-gcc",
        .rootTarget = "xim-gnu-gcc",
        .rootVersion = "xim:15.1.0",
    };
    original.bindingMembers = {
        {"g++", "xim:15.1.0"},
        {"gcc", "xim:15.1.0"},
        {"gcc-ar", "xim:gcc-15.1.0"},
        {"xim-gnu-gcc", "xim:15.1.0"},
    };
    original.bindingHeaders = {
        {
            .sourceDir = "include/c++/15.1.0",
            .destinationPrefix = "c++/15.1.0",
        },
        {
            .sourceDir = "include-fixed",
            .destinationPrefix = "",
        },
    };

    auto j = xlings::xvm::vdata_to_json(original);
    expect(fatal(static_cast<bool>(j.contains("bindingGroup"))));
    expect(eq(j["bindingGroup"]["provider"], "xim:gcc"));
    expect(eq(j["bindingGroup"]["version"], "15.1.0"));
    expect(eq(j["bindingGroup"]["group"], "xim-gnu-gcc"));
    expect(eq(j["bindingGroup"]["rootTarget"], "xim-gnu-gcc"));
    expect(eq(j["bindingGroup"]["rootVersion"], "xim:15.1.0"));
    expect(eq(j["bindingMembers"]["gcc-ar"], "xim:gcc-15.1.0"));
    expect(eq(j["kind"], "group"));
    expect(!static_cast<bool>(j.contains("sourceName")));
    expect(!static_cast<bool>(j.contains("destinationName")));
    expect(fatal(eq(j["bindingHeaders"].size(), 2u)));
    expect(eq(j["bindingHeaders"][0]["sourceDir"], "include/c++/15.1.0"));
    expect(eq(j["bindingHeaders"][0]["destinationPrefix"], "c++/15.1.0"));
    expect(eq(j["bindingHeaders"][1]["sourceDir"], "include-fixed"));
    expect(eq(j["bindingHeaders"][1]["destinationPrefix"], ""));
    expect(!static_cast<bool>(j.contains("bindingIntegrityIssues")));

    auto restored = xlings::xvm::vdata_from_json(j);
    expect(fatal(static_cast<bool>(restored.bindingGroup.has_value())));
    expect(eq(restored.bindingGroup->provider, "xim:gcc"));
    expect(eq(restored.bindingGroup->providerVersion, "15.1.0"));
    expect(eq(restored.bindingGroup->group, "xim-gnu-gcc"));
    expect(eq(restored.bindingGroup->rootTarget, "xim-gnu-gcc"));
    expect(eq(restored.bindingGroup->rootVersion, "xim:15.1.0"));
    expect(eq(restored.bindingMembers, original.bindingMembers));
    expect(eq(restored.kind, "group"));
    expect(static_cast<bool>(restored.sourceName.empty()));
    expect(static_cast<bool>(restored.destinationName.empty()));
    expect(fatal(eq(restored.bindingHeaders.size(), 2u)));
    expect(eq(restored.bindingHeaders[0].sourceDir, "include/c++/15.1.0"));
    expect(eq(restored.bindingHeaders[0].destinationPrefix, "c++/15.1.0"));
    expect(eq(restored.bindingHeaders[1].sourceDir, "include-fixed"));
    expect(static_cast<bool>(restored.bindingHeaders[1].destinationPrefix.empty()));
    expect(static_cast<bool>(restored.bindingIntegrityIssues.empty()));
}};

UTest XvmJsonTest__LegacyVDataOmitsProviderAndMaterializationMetadata{"XvmJsonTest.LegacyVDataOmitsProviderAndMaterializationMetadata", [] {
    auto legacy = nlohmann::json::parse(R"({
        "path": "/usr/bin",
        "alias": ["15"]
    })");

    auto restored = xlings::xvm::vdata_from_json(legacy);
    expect(!static_cast<bool>(restored.bindingGroup.has_value()));
    expect(static_cast<bool>(restored.bindingMembers.empty()));
    expect(static_cast<bool>(restored.kind.empty()));
    expect(static_cast<bool>(restored.sourceName.empty()));
    expect(static_cast<bool>(restored.destinationName.empty()));
    expect(static_cast<bool>(restored.bindingHeaders.empty()));
    expect(static_cast<bool>(restored.bindingIntegrityIssues.empty()));

    auto serialized = xlings::xvm::vdata_to_json(restored);
    expect(!static_cast<bool>(serialized.contains("bindingGroup")));
    expect(!static_cast<bool>(serialized.contains("bindingMembers")));
    expect(!static_cast<bool>(serialized.contains("kind")));
    expect(!static_cast<bool>(serialized.contains("sourceName")));
    expect(!static_cast<bool>(serialized.contains("destinationName")));
    expect(!static_cast<bool>(serialized.contains("bindingHeaders")));
    expect(!static_cast<bool>(serialized.contains("bindingIntegrityIssues")));
}};

UTest XvmJsonTest__MalformedCanonicalEntriesRecordAndPersistIntegrityIssues{"XvmJsonTest.MalformedCanonicalEntriesRecordAndPersistIntegrityIssues", [] {
    auto corrupt = nlohmann::json::parse(R"({
        "path": "/pkg/provider",
        "bindingGroup": {
            "provider": "repo:provider",
            "version": "1.0.0",
            "group": "provider-group",
            "rootTarget": "provider-root",
            "rootVersion": "1.0.0"
        },
        "bindingMembers": {
            "provider-root": "1.0.0",
            "bad/member~name": 7
        },
        "bindingHeaders": [
            {
                "sourceDir": "include",
                "destinationPrefix": ""
            },
            {
                "sourceDir": false,
                "destinationPrefix": "broken"
            },
            {
                "sourceDir": "include-valid",
                "destinationPrefix": 9
            }
        ]
    })");

    auto parsed = xlings::xvm::vdata_from_json(corrupt);

    expect(fatal(eq(parsed.bindingMembers.size(), 1u)));
    expect(eq(parsed.bindingMembers.at("provider-root"), "1.0.0"));
    expect(fatal(eq(parsed.bindingHeaders.size(), 1u)));
    expect(eq(parsed.bindingHeaders.front().sourceDir, "include"));
    expect(fatal(eq(parsed.bindingIntegrityIssues.size(), 3u)));
    expect(eq(parsed.bindingIntegrityIssues[0].code, "binding-member-version-not-string"));
    expect(eq(parsed.bindingIntegrityIssues[0].path, "/bindingMembers/bad~1member~0name"));
    expect(eq(parsed.bindingIntegrityIssues[1].code, "binding-header-source-dir-not-string"));
    expect(eq(parsed.bindingIntegrityIssues[1].path, "/bindingHeaders/1/sourceDir"));
    expect(eq(parsed.bindingIntegrityIssues[2].code, "binding-header-destination-prefix-not-string"));
    expect(eq(parsed.bindingIntegrityIssues[2].path, "/bindingHeaders/2/destinationPrefix"));

    auto serialized = xlings::xvm::vdata_to_json(parsed);
    expect(fatal(static_cast<bool>(serialized.contains("bindingIntegrityIssues"))));
    expect(fatal(eq(serialized["bindingIntegrityIssues"].size(), 3u)));
    expect(eq(serialized["bindingIntegrityIssues"][0]["code"], "binding-member-version-not-string"));
    expect(eq(serialized["bindingIntegrityIssues"][0]["path"], "/bindingMembers/bad~1member~0name"));

    auto restored = xlings::xvm::vdata_from_json(serialized);
    expect(fatal(eq(restored.bindingIntegrityIssues.size(), 3u)));
    expect(eq(restored.bindingIntegrityIssues[0].code, "binding-member-version-not-string"));
    expect(eq(restored.bindingIntegrityIssues[0].path, "/bindingMembers/bad~1member~0name"));
    expect(eq(restored.bindingIntegrityIssues[1].code, "binding-header-source-dir-not-string"));
    expect(eq(restored.bindingIntegrityIssues[1].path, "/bindingHeaders/1/sourceDir"));
    expect(eq(restored.bindingIntegrityIssues[2].code, "binding-header-destination-prefix-not-string"));
    expect(eq(restored.bindingIntegrityIssues[2].path, "/bindingHeaders/2/destinationPrefix"));
}};

UTest XvmJsonTest__MalformedCanonicalContainersRecordIntegrityIssues{"XvmJsonTest.MalformedCanonicalContainersRecordIntegrityIssues", [] {
    auto corrupt = nlohmann::json::parse(R"({
        "path": "/pkg/provider",
        "bindingMembers": [],
        "bindingHeaders": {}
    })");

    auto parsed = xlings::xvm::vdata_from_json(corrupt);

    expect(fatal(eq(parsed.bindingIntegrityIssues.size(), 3u)));
    expect(eq(parsed.bindingIntegrityIssues[0].code, "binding-members-not-object"));
    expect(eq(parsed.bindingIntegrityIssues[0].path, "/bindingMembers"));
    expect(eq(parsed.bindingIntegrityIssues[1].code, "binding-headers-not-array"));
    expect(eq(parsed.bindingIntegrityIssues[1].path, "/bindingHeaders"));
    expect(eq(parsed.bindingIntegrityIssues[2].code, "binding-group-missing"));
    expect(eq(parsed.bindingIntegrityIssues[2].path, "/bindingGroup"));
}};

UTest XvmJsonTest__NonObjectBindingGroupPersistsIntegrityFailure{"XvmJsonTest.NonObjectBindingGroupPersistsIntegrityFailure", [] {
    nlohmann::json malformed{
        {"path", "/subject"},
        {"kind", "program"},
        {"bindingGroup", false},
    };

    auto parsed = xlings::xvm::vdata_from_json(malformed);
    expect_single_binding_integrity_issue(
        parsed, "binding-group-not-object", "/bindingGroup");
    expect_metadata_integrity_failure(
        parsed, "binding-group-not-object", "/bindingGroup");

    for (int cycle = 0; cycle < 3; ++cycle) {
        mcpplibs::mtest::test(std::format("{}", cycle)) = [&] {
        parsed = reload_vdata(parsed);
        expect_single_binding_integrity_issue(
            parsed, "binding-group-not-object", "/bindingGroup");
        expect_metadata_integrity_failure(
            parsed, "binding-group-not-object", "/bindingGroup");
    };
    }
}};

UTest XvmJsonTest__EveryInvalidBindingGroupFieldPersistsIntegrityFailure{"XvmJsonTest.EveryInvalidBindingGroupFieldPersistsIntegrityFailure", [] {
    const std::array<std::string_view, 5> fields{
        "provider",
        "version",
        "group",
        "rootTarget",
        "rootVersion",
    };
    const std::array<std::string_view, 3> invalidClasses{
        "missing",
        "wrong-type",
        "empty",
    };

    for (const auto field : fields) {
        for (const auto invalidClass : invalidClasses) {
            mcpplibs::mtest::test(std::format("{}", std::string(field) + ":" + std::string(invalidClass))) = [&] {
            nlohmann::json malformed{
                {"path", "/subject"},
                {"kind", "program"},
                {"bindingGroup", valid_binding_group_json()},
            };
            auto& group = malformed["bindingGroup"];
            if (invalidClass == "missing") {
                group.erase(std::string(field));
            } else if (invalidClass == "wrong-type") {
                group[std::string(field)] = false;
            } else {
                group[std::string(field)] = "";
            }
            const auto path = "/bindingGroup/" + std::string(field);

            auto parsed = xlings::xvm::vdata_from_json(malformed);
            expect_single_binding_integrity_issue(
                parsed, "binding-group-field-invalid", path);
            expect_metadata_integrity_failure(
                parsed, "binding-group-field-invalid", path);

            for (int cycle = 0; cycle < 3; ++cycle) {
                mcpplibs::mtest::test(std::format("{}", cycle)) = [&] {
                parsed = reload_vdata(parsed);
                expect_single_binding_integrity_issue(
                    parsed, "binding-group-field-invalid", path);
                expect_metadata_integrity_failure(
                    parsed, "binding-group-field-invalid", path);
    };
            }
    };
        }
    }
}};

UTest XvmJsonTest__MalformedPersistedIssueStateBecomesDurableFailure{"XvmJsonTest.MalformedPersistedIssueStateBecomesDurableFailure", [] {
    struct Case {
        std::string_view name;
        nlohmann::json issueState;
        std::string_view code;
        std::string_view path;
    };
    const std::vector<Case> cases{
        {
            "container-not-array",
            nlohmann::json::object(),
            "binding-integrity-issues-not-array",
            "/bindingIntegrityIssues",
        },
        {
            "item-not-object",
            nlohmann::json::array({false}),
            "binding-integrity-issue-not-object",
            "/bindingIntegrityIssues/0",
        },
        {
            "code-missing",
            nlohmann::json::array({
                {{"path", "/bindingGroup/provider"}},
            }),
            "binding-integrity-issue-field-invalid",
            "/bindingIntegrityIssues/0/code",
        },
        {
            "code-wrong-type",
            nlohmann::json::array({
                {
                    {"code", false},
                    {"path", "/bindingGroup/provider"},
                },
            }),
            "binding-integrity-issue-field-invalid",
            "/bindingIntegrityIssues/0/code",
        },
        {
            "code-empty",
            nlohmann::json::array({
                {
                    {"code", ""},
                    {"path", "/bindingGroup/provider"},
                },
            }),
            "binding-integrity-issue-field-invalid",
            "/bindingIntegrityIssues/0/code",
        },
        {
            "path-missing",
            nlohmann::json::array({
                {{"code", "existing-integrity-issue"}},
            }),
            "binding-integrity-issue-field-invalid",
            "/bindingIntegrityIssues/0/path",
        },
        {
            "path-wrong-type",
            nlohmann::json::array({
                {
                    {"code", "existing-integrity-issue"},
                    {"path", false},
                },
            }),
            "binding-integrity-issue-field-invalid",
            "/bindingIntegrityIssues/0/path",
        },
        {
            "path-empty",
            nlohmann::json::array({
                {
                    {"code", "existing-integrity-issue"},
                    {"path", ""},
                },
            }),
            "binding-integrity-issue-field-invalid",
            "/bindingIntegrityIssues/0/path",
        },
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.name)) = [&] {
        nlohmann::json malformed{
            {"path", "/subject"},
            {"kind", "program"},
            {"bindingIntegrityIssues", testCase.issueState},
        };

        auto parsed = xlings::xvm::vdata_from_json(malformed);
        expect_single_binding_integrity_issue(
            parsed, testCase.code, testCase.path);
        expect_metadata_integrity_failure(
            parsed, testCase.code, testCase.path);

        for (int cycle = 0; cycle < 3; ++cycle) {
            mcpplibs::mtest::test(std::format("{}", cycle)) = [&] {
            parsed = reload_vdata(parsed);
            expect_single_binding_integrity_issue(
                parsed, testCase.code, testCase.path);
            expect_metadata_integrity_failure(
                parsed, testCase.code, testCase.path);
    };
        }
    };
    }
}};

UTest XvmJsonTest__DuplicateDerivedIntegrityIssuesCollapseAcrossReloads{"XvmJsonTest.DuplicateDerivedIntegrityIssuesCollapseAcrossReloads", [] {
    nlohmann::json malformed{
        {"path", "/subject"},
        {"kind", "program"},
        {"bindingGroup", valid_binding_group_json()},
        {
            "bindingIntegrityIssues",
            nlohmann::json::array({
                {
                    {"code", "binding-group-field-invalid"},
                    {"path", "/bindingGroup/provider"},
                },
                {
                    {"code", "binding-group-field-invalid"},
                    {"path", "/bindingGroup/provider"},
                },
            }),
        },
    };
    malformed["bindingGroup"]["provider"] = "";

    auto parsed = xlings::xvm::vdata_from_json(malformed);
    for (int cycle = 0; cycle < 4; ++cycle) {
        mcpplibs::mtest::test(std::format("{}", cycle)) = [&] {
        expect_single_binding_integrity_issue(
            parsed,
            "binding-group-field-invalid",
            "/bindingGroup/provider");
        expect_metadata_integrity_failure(
            parsed,
            "binding-group-field-invalid",
            "/bindingGroup/provider");
        parsed = reload_vdata(parsed);
    };
    }
}};

UTest XvmJsonTest__EmptyBindingMemberTargetAndVersionPersistFailures{"XvmJsonTest.EmptyBindingMemberTargetAndVersionPersistFailures", [] {
    struct Case {
        std::string_view name;
        std::string target;
        std::string version;
        std::string_view code;
        std::string_view path;
    };
    const std::vector<Case> cases{
        {
            "empty-target",
            "",
            "1.0.0",
            "binding-member-target-empty",
            "/bindingMembers/",
        },
        {
            "empty-version",
            "tool",
            "",
            "binding-member-version-empty",
            "/bindingMembers/tool",
        },
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.name)) = [&] {
        nlohmann::json members = nlohmann::json::object();
        members[testCase.target] = testCase.version;
        nlohmann::json malformed{
            {"path", "/subject"},
            {"kind", "group"},
            {"bindingGroup", valid_binding_group_json()},
            {"bindingMembers", std::move(members)},
        };

        auto parsed = xlings::xvm::vdata_from_json(malformed);
        expect_single_binding_integrity_issue(
            parsed, testCase.code, testCase.path);
        expect_metadata_integrity_failure(
            parsed, testCase.code, testCase.path);
        expect(static_cast<bool>(parsed.bindingMembers.empty()));

        for (int cycle = 0; cycle < 3; ++cycle) {
            mcpplibs::mtest::test(std::format("{}", cycle)) = [&] {
            parsed = reload_vdata(parsed);
            expect_single_binding_integrity_issue(
                parsed, testCase.code, testCase.path);
            expect_metadata_integrity_failure(
                parsed, testCase.code, testCase.path);
            expect(static_cast<bool>(parsed.bindingMembers.empty()));
    };
        }
    };
    }
}};

UTest XvmJsonTest__EmptyHeaderSourcePersistsWhileEmptyDestinationIsValid{"XvmJsonTest.EmptyHeaderSourcePersistsWhileEmptyDestinationIsValid", [] {
    nlohmann::json malformed{
        {"path", "/subject"},
        {"kind", "group"},
        {"bindingGroup", valid_binding_group_json()},
        {
            "bindingHeaders",
            nlohmann::json::array({
                {
                    {"sourceDir", ""},
                    {"destinationPrefix", ""},
                },
            }),
        },
    };

    auto parsed = xlings::xvm::vdata_from_json(malformed);
    expect_single_binding_integrity_issue(
        parsed,
        "binding-header-source-dir-empty",
        "/bindingHeaders/0/sourceDir");
    expect_metadata_integrity_failure(
        parsed,
        "binding-header-source-dir-empty",
        "/bindingHeaders/0/sourceDir");
    expect(static_cast<bool>(parsed.bindingHeaders.empty()));

    for (int cycle = 0; cycle < 3; ++cycle) {
        mcpplibs::mtest::test(std::format("{}", cycle)) = [&] {
        parsed = reload_vdata(parsed);
        expect_single_binding_integrity_issue(
            parsed,
            "binding-header-source-dir-empty",
            "/bindingHeaders/0/sourceDir");
        expect_metadata_integrity_failure(
            parsed,
            "binding-header-source-dir-empty",
            "/bindingHeaders/0/sourceDir");
        expect(static_cast<bool>(parsed.bindingHeaders.empty()));
    };
    }

    malformed["bindingHeaders"][0]["sourceDir"] = "include";
    auto valid = xlings::xvm::vdata_from_json(malformed);
    expect(static_cast<bool>(valid.bindingIntegrityIssues.empty()));
    expect(fatal(eq(valid.bindingHeaders.size(), 1u)));
    expect(eq(valid.bindingHeaders[0].sourceDir, "include"));
    expect(static_cast<bool>(valid.bindingHeaders[0].destinationPrefix.empty()));
}};

UTest XvmJsonTest__PerVersionMetadataSupportsDifferentProvidersForOneTarget{"XvmJsonTest.PerVersionMetadataSupportsDifferentProvidersForOneTarget", [] {
    xlings::xvm::VersionDB original;
    original["tool"].type = "program";
    original["tool"].filename = "first-provider-tool";

    auto& first = original["tool"].versions["repo-a:1.0.0"];
    first.path = "/pkg/provider-a";
    first.kind = "program";
    first.sourceName = "tool-a";
    first.destinationName = "tool";
    first.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "repo-a:provider",
        .providerVersion = "1.0.0",
        .group = "provider-a",
        .rootTarget = "provider-a",
        .rootVersion = "repo-a:1.0.0",
    };

    auto& second = original["tool"].versions["repo-b:2.0.0"];
    second.path = "/pkg/provider-b";
    second.kind = "lib";
    second.sourceName = "libtool-b.so";
    second.destinationName = "libtool.so";
    second.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "repo-b:provider",
        .providerVersion = "2.0.0",
        .group = "provider-b",
        .rootTarget = "provider-b",
        .rootVersion = "repo-b:2.0.0",
    };

    auto restored =
        xlings::xvm::versions_from_json(xlings::xvm::versions_to_json(original));

    const auto& firstRestored =
        restored.at("tool").versions.at("repo-a:1.0.0");
    expect(eq(firstRestored.kind, "program"));
    expect(eq(firstRestored.sourceName, "tool-a"));
    expect(eq(firstRestored.destinationName, "tool"));
    expect(fatal(static_cast<bool>(firstRestored.bindingGroup.has_value())));
    expect(eq(firstRestored.bindingGroup->provider, "repo-a:provider"));

    const auto& secondRestored =
        restored.at("tool").versions.at("repo-b:2.0.0");
    expect(eq(secondRestored.kind, "lib"));
    expect(eq(secondRestored.sourceName, "libtool-b.so"));
    expect(eq(secondRestored.destinationName, "libtool.so"));
    expect(fatal(static_cast<bool>(secondRestored.bindingGroup.has_value())));
    expect(eq(secondRestored.bindingGroup->provider, "repo-b:provider"));

    expect(eq(restored.at("tool").type, "program"));
    expect(eq(restored.at("tool").filename, "first-provider-tool"));
}};

UTest XvmJsonTest__VInfoRoundTrip{"XvmJsonTest.VInfoRoundTrip", [] {
    xlings::xvm::VInfo original;
    original.type = "program";
    original.filename = "gcc";
    original.versions["15.1.0"].path = "/usr/bin";
    original.versions["15.1.0"].alias = {"15"};
    original.versions["14.2.0"].path = "/opt/gcc14/bin";
    original.bindings["g++"]["15.1.0"] = "g++-15";
    original.bindings["g++"]["14.2.0"] = "g++-14";

    auto j = xlings::xvm::vinfo_to_json(original);
    auto restored = xlings::xvm::vinfo_from_json(j);

    expect(eq(restored.type, "program"));
    expect(eq(restored.filename, "gcc"));
    expect(fatal(eq(restored.versions.size(), 2u)));
    expect(eq(restored.versions.at("15.1.0").path, "/usr/bin"));
    expect(eq(restored.versions.at("15.1.0").alias.size(), 1u));
    expect(eq(restored.versions.at("14.2.0").path, "/opt/gcc14/bin"));
    expect(fatal(eq(restored.bindings.size(), 1u)));
    expect(eq(restored.bindings.at("g++").at("15.1.0"), "g++-15"));
}};

UTest XvmJsonTest__VersionDBRoundTrip{"XvmJsonTest.VersionDBRoundTrip", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin", "program", "gcc");
    xlings::xvm::add_version(db, "gcc", "14.2.0", "/opt/gcc14/bin", "program", "gcc");
    xlings::xvm::add_version(db, "node", "22.0.0", "/opt/node22/bin", "program", "node");

    auto j = xlings::xvm::versions_to_json(db);
    auto restored = xlings::xvm::versions_from_json(j);

    expect(fatal(eq(restored.size(), 2u)));
    expect(static_cast<bool>(restored.contains("gcc")));
    expect(static_cast<bool>(restored.contains("node")));
    expect(eq(restored.at("gcc").versions.size(), 2u));
    expect(eq(restored.at("node").versions.size(), 1u));
    expect(eq(restored.at("gcc").type, "program"));
}};

UTest XvmJsonTest__WorkspaceRoundTrip{"XvmJsonTest.WorkspaceRoundTrip", [] {
    xlings::xvm::Workspace ws;
    ws["gcc"] = "15.1.0";
    ws["node"] = "22.0.0";

    auto j = xlings::xvm::workspace_to_json(ws);
    auto restored = xlings::xvm::workspace_from_json(j);

    expect(fatal(eq(restored.size(), 2u)));
    expect(eq(restored.at("gcc"), "15.1.0"));
    expect(eq(restored.at("node"), "22.0.0"));
}};

// ── Subos workspace: active implies installed, on read as well as write ──
//
// subos_workspace_to_json has always folded `active` into `installed[]`. The
// parser did not, so a pre-0.4.19 record ("gcc": "15.1.0") read back as "this
// subos has installed nothing" -- harmless while `use` opted a subos in
// silently, and a refusal on the very version the file calls active once it
// stopped (2026.7.31.3).
UTest XvmSubosWorkspaceJsonTest__LegacyStringFormImpliesInstalled{"XvmSubosWorkspaceJsonTest.LegacyStringFormImpliesInstalled", [] {
    auto j = nlohmann::json::parse(R"({ "gcc": "15.1.0" })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);

    expect(eq(sws.active.at("gcc"), "15.1.0"));
    expect(fatal(static_cast<bool>(sws.installed.contains("gcc"))));
    expect(eq(sws.installed.at("gcc"), std::vector<std::string>{"15.1.0"}));
}};

UTest XvmSubosWorkspaceJsonTest__ActiveIsAddedToInstalledWhenMissing{"XvmSubosWorkspaceJsonTest.ActiveIsAddedToInstalledWhenMissing", [] {
    auto j = nlohmann::json::parse(R"({
        "gcc": { "active": "16.1.0", "installed": ["15.1.0"] }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);

    auto& installed = sws.installed.at("gcc");
    expect(eq(installed.size(), 2u));
    expect(ne(std::find(installed.begin(), installed.end(), "16.1.0"), installed.end()));
    expect(ne(std::find(installed.begin(), installed.end(), "15.1.0"), installed.end()));
}};

UTest XvmSubosWorkspaceJsonTest__InstalledIsNotDuplicated{"XvmSubosWorkspaceJsonTest.InstalledIsNotDuplicated", [] {
    auto j = nlohmann::json::parse(R"({
        "gcc": { "active": "15.1.0", "installed": ["15.1.0", "16.1.0"] }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);
    expect(eq(sws.installed.at("gcc").size(), 2u));
}};

UTest XvmSubosWorkspaceJsonTest__InstalledOnlyEntryKeepsNoActive{"XvmSubosWorkspaceJsonTest.InstalledOnlyEntryKeepsNoActive", [] {
    // The one shape that must NOT gain an active version out of nowhere.
    auto j = nlohmann::json::parse(R"({
        "gcc": { "installed": ["15.1.0", "16.1.0"] }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);
    expect(!static_cast<bool>(sws.active.contains("gcc")));
    expect(eq(sws.installed.at("gcc").size(), 2u));
}};

UTest XvmSubosWorkspaceJsonTest__PlatformConditionalFormImpliesInstalled{"XvmSubosWorkspaceJsonTest.PlatformConditionalFormImpliesInstalled", [] {
    auto j = nlohmann::json::parse(R"({
        "node": { "default": "22.17.1", "linux": "20.19.0",
                  "windows": "22.18.0", "macosx": "21.0.0" }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);

    expect(fatal(static_cast<bool>(sws.active.contains("node"))));
    const auto active = sws.active.at("node");
    expect(fatal(static_cast<bool>(sws.installed.contains("node"))));
    expect(eq(sws.installed.at("node"), std::vector<std::string>{active}));
}};

UTest XvmSubosWorkspaceJsonTest__RoundTripIsAFixedPoint{"XvmSubosWorkspaceJsonTest.RoundTripIsAFixedPoint", [] {
    auto j = nlohmann::json::parse(R"({ "gcc": "15.1.0" })");
    auto once = xlings::xvm::subos_workspace_from_json(j);
    auto written = xlings::xvm::subos_workspace_to_json(once);
    auto twice = xlings::xvm::subos_workspace_from_json(written);

    expect(eq(once.active, twice.active));
    expect(eq(once.installed, twice.installed));
    expect(eq(written, xlings::xvm::subos_workspace_to_json(twice)));
}};

UTest XvmJsonTest__FromJsonEmptyObject{"XvmJsonTest.FromJsonEmptyObject", [] {
    auto j = nlohmann::json::object();
    auto db = xlings::xvm::versions_from_json(j);
    expect(static_cast<bool>(db.empty()));

    auto ws = xlings::xvm::workspace_from_json(j);
    expect(static_cast<bool>(ws.empty()));
}};

UTest XvmJsonTest__FromJsonNonObject{"XvmJsonTest.FromJsonNonObject", [] {
    auto j = nlohmann::json::array();
    auto db = xlings::xvm::versions_from_json(j);
    expect(static_cast<bool>(db.empty()));

    auto ws = xlings::xvm::workspace_from_json(j);
    expect(static_cast<bool>(ws.empty()));
}};

UTest XvmJsonTest__WorkspacePlatformAwareManifestParsing{"XvmJsonTest.WorkspacePlatformAwareManifestParsing", [] {
    auto j = nlohmann::json::parse(R"({
        "node": {
            "default": "22.17.1",
            "linux": "20.19.0",
            "windows": "22.18.0"
        },
        "python": {
            "default": "3.12.9"
        },
        "rust": {
            "windows": "1.86.0"
        }
    })");

    auto ws = xlings::xvm::workspace_from_json(j);

    expect(eq(ws.at("node"), os::is_linux ? "20.19.0" : os::is_windows ? "22.18.0" : "22.17.1"));

    expect(eq(ws.at("python"), "3.12.9"));
    if constexpr (os::is_windows) expect(eq(ws.at("rust"), "1.86.0"));
    else expect(static_cast<bool>(ws.find("rust") == ws.end()));
}};

UTest XvmJsonTest__FullConfigJsonRoundTrip{"XvmJsonTest.FullConfigJsonRoundTrip", [] {
    // Simulate a complete .xlings.json
    std::string configJson = R"({
        "lang": "en",
        "mirror": "GLOBAL",
        "activeSubos": "default",
        "versions": {
            "gcc": {
                "type": "program",
                "filename": "gcc",
                "versions": {
                    "15.1.0": { "path": "/usr/bin", "alias": ["15"] },
                    "14.2.0": { "path": "/opt/gcc14/bin" }
                },
                "bindings": {
                    "g++": { "15.1.0": "g++-15", "14.2.0": "g++-14" }
                }
            },
            "node": {
                "type": "program",
                "filename": "node",
                "versions": {
                    "22.0.0": { "path": "/opt/node22/bin", "envs": {"NODE_HOME": "/opt/node22"} }
                }
            }
        }
    })";

    auto json = nlohmann::json::parse(configJson);
    auto db = xlings::xvm::versions_from_json(json["versions"]);

    expect(fatal(eq(db.size(), 2u)));

    // Check gcc
    auto* gcc = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc, nullptr)));
    expect(eq(gcc->type, "program"));
    expect(eq(gcc->filename, "gcc"));
    expect(fatal(eq(gcc->versions.size(), 2u)));
    expect(eq(gcc->versions.at("15.1.0").path, "/usr/bin"));
    expect(fatal(eq(gcc->versions.at("15.1.0").alias.size(), 1u)));
    expect(eq(gcc->versions.at("15.1.0").alias[0], "15"));
    expect(eq(gcc->versions.at("14.2.0").path, "/opt/gcc14/bin"));
    expect(eq(gcc->bindings.at("g++").at("15.1.0"), "g++-15"));

    // Check node
    auto* node_vdata = xlings::xvm::get_vdata(db, "node", "22.0.0");
    expect(fatal(ne(node_vdata, nullptr)));
    expect(eq(node_vdata->path, "/opt/node22/bin"));
    expect(eq(node_vdata->envs.at("NODE_HOME"), "/opt/node22"));

    // Fuzzy match
    expect(eq(xlings::xvm::match_version(db, "gcc", "15"), "15.1.0"));
    expect(eq(xlings::xvm::match_version(db, "gcc", "14"), "14.2.0"));

    // Serialize back and verify
    auto j2 = xlings::xvm::versions_to_json(db);
    auto db2 = xlings::xvm::versions_from_json(j2);
    expect(eq(db2.size(), db.size()));
}};

// ============================================================
// xvm VData new fields (includedir/libdir) tests
// ============================================================
UTest XvmVDataFieldsTest__IncludedirLibdirConstruction{"XvmVDataFieldsTest.IncludedirLibdirConstruction", [] {
    xlings::xvm::VData vdata;
    vdata.path = "/usr/bin";
    vdata.includedir = "/opt/glibc/2.39/include";
    vdata.libdir = "/opt/glibc/2.39/lib64";

    expect(eq(vdata.includedir, "/opt/glibc/2.39/include"));
    expect(eq(vdata.libdir, "/opt/glibc/2.39/lib64"));
}};

UTest XvmVDataFieldsTest__IncludedirLibdirJsonRoundTrip{"XvmVDataFieldsTest.IncludedirLibdirJsonRoundTrip", [] {
    xlings::xvm::VData original;
    original.path = "/opt/openssl/3.1.5";
    original.includedir = "/opt/openssl/3.1.5/include";
    original.libdir = "/opt/openssl/3.1.5/lib64";
    original.alias = {"3.1"};

    auto j = xlings::xvm::vdata_to_json(original);
    expect(eq(j["includedir"].get<std::string>(), "/opt/openssl/3.1.5/include"));
    expect(eq(j["libdir"].get<std::string>(), "/opt/openssl/3.1.5/lib64"));

    auto restored = xlings::xvm::vdata_from_json(j);
    expect(eq(restored.path, original.path));
    expect(eq(restored.includedir, original.includedir));
    expect(eq(restored.libdir, original.libdir));
    expect(eq(restored.alias, original.alias));
}};

UTest XvmVDataFieldsTest__EmptyIncludedirLibdirNotSerialized{"XvmVDataFieldsTest.EmptyIncludedirLibdirNotSerialized", [] {
    xlings::xvm::VData vdata;
    vdata.path = "/usr/bin";
    // includedir and libdir are empty

    auto j = xlings::xvm::vdata_to_json(vdata);
    expect(!static_cast<bool>(j.contains("includedir")));
    expect(!static_cast<bool>(j.contains("libdir")));

    auto restored = xlings::xvm::vdata_from_json(j);
    expect(static_cast<bool>(restored.includedir.empty()));
    expect(static_cast<bool>(restored.libdir.empty()));
}};

UTest XvmVDataFieldsTest__FullConfigWithNewFields{"XvmVDataFieldsTest.FullConfigWithNewFields", [] {
    std::string configJson = R"({
        "versions": {
            "glibc": {
                "type": "program",
                "versions": {
                    "2.39": {
                        "path": "/opt/glibc/2.39",
                        "includedir": "/opt/glibc/2.39/include",
                        "libdir": "/opt/glibc/2.39/lib64"
                    }
                }
            }
        }
    })";

    auto json = nlohmann::json::parse(configJson);
    auto db = xlings::xvm::versions_from_json(json["versions"]);

    auto* vdata = xlings::xvm::get_vdata(db, "glibc", "2.39");
    expect(fatal(ne(vdata, nullptr)));
    expect(eq(vdata->path, "/opt/glibc/2.39"));
    expect(eq(vdata->includedir, "/opt/glibc/2.39/include"));
    expect(eq(vdata->libdir, "/opt/glibc/2.39/lib64"));

    // Round-trip
    auto j2 = xlings::xvm::versions_to_json(db);
    auto db2 = xlings::xvm::versions_from_json(j2);
    auto* vdata2 = xlings::xvm::get_vdata(db2, "glibc", "2.39");
    expect(fatal(ne(vdata2, nullptr)));
    expect(eq(vdata2->includedir, "/opt/glibc/2.39/include"));
    expect(eq(vdata2->libdir, "/opt/glibc/2.39/lib64"));
}};

// ============================================================
// xvm "latest" version resolution tests
// ============================================================
UTest XvmDbTest__MatchLatestPicksHighest{"XvmDbTest.MatchLatestPicksHighest", [] {
    // "latest" isn't handled by match_version — it's handled in cmd_use.
    // But we can verify the underlying sort logic by checking match_version
    // with empty prefix returns nothing (since "" doesn't prefix-match digits),
    // confirming that "latest" needs special handling.
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "tool", "0.1.3", "/a");
    xlings::xvm::add_version(db, "tool", "0.1.4", "/b");
    xlings::xvm::add_version(db, "tool", "1.0.0", "/c");

    // "latest" should not match any version via fuzzy match
    expect(eq(xlings::xvm::match_version(db, "tool", "latest"), ""));

    // Verify get_all_versions returns all, so cmd_use can sort and pick highest
    auto all = xlings::xvm::get_all_versions(db, "tool");
    expect(eq(all.size(), 3u));
}};

UTest XvmDbTest__NamespacedVersionMatch{"XvmDbTest.NamespacedVersionMatch", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "xim:15.1.0", "/a");
    xlings::xvm::add_version(db, "gcc", "xim:14.2.0", "/b");
    xlings::xvm::add_version(db, "gcc", "13.3.0", "/c");

    // Namespace-qualified match
    expect(eq(xlings::xvm::match_version(db, "gcc", "xim:15"), "xim:15.1.0"));
    expect(eq(xlings::xvm::match_version(db, "gcc", "xim:14"), "xim:14.2.0"));

    // Bare prefix prefers bare versions
    expect(eq(xlings::xvm::match_version(db, "gcc", "13"), "13.3.0"));
}};

// ============================================================
// xvm binding tree tests
// ============================================================

namespace {

xlings::xvm::BindingGroupRef make_binding_group_ref(
    std::string provider,
    std::string providerVersion,
    std::string group,
    std::string rootTarget,
    std::string rootVersion) {
    return {
        .provider = std::move(provider),
        .providerVersion = std::move(providerVersion),
        .group = std::move(group),
        .rootTarget = std::move(rootTarget),
        .rootVersion = std::move(rootVersion),
    };
}

xlings::xvm::VData& add_provider_group_member(
    xlings::xvm::VersionDB& db,
    const std::string& target,
    const std::string& version,
    const xlings::xvm::BindingGroupRef& group,
    const std::string& kind,
    const std::string& sourceName = "",
    const std::string& destinationName = "") {
    auto& data = db[target].versions[version];
    data.path = "/pkg/" + group.providerVersion;
    data.kind = kind;
    data.sourceName = sourceName;
    data.destinationName = destinationName;
    data.bindingGroup = group;
    return data;
}

void expect_binding_error(
    const std::expected<xlings::xvm::BindingSelection,
                        xlings::xvm::BindingError>& result,
    xlings::xvm::BindingErrorKind kind,
    std::string_view target,
    std::string_view version) {
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, kind));
    expect(eq(result.error().target, target));
    expect(eq(result.error().version, version));
    expect(!static_cast<bool>(result.error().message.empty()));
}

struct BindingGroupIdentityFieldCase {
    std::string_view path;
    std::string xlings::xvm::BindingGroupRef::* member;
};

const std::array<BindingGroupIdentityFieldCase, 5>
    binding_group_identity_fields{
        BindingGroupIdentityFieldCase{
            "/bindingGroup/provider",
            &xlings::xvm::BindingGroupRef::provider,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/version",
            &xlings::xvm::BindingGroupRef::providerVersion,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/group",
            &xlings::xvm::BindingGroupRef::group,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/rootTarget",
            &xlings::xvm::BindingGroupRef::rootTarget,
        },
        BindingGroupIdentityFieldCase{
            "/bindingGroup/rootVersion",
            &xlings::xvm::BindingGroupRef::rootVersion,
        },
    };

void expect_binding_metadata_error(
    const std::expected<xlings::xvm::BindingSelection,
                        xlings::xvm::BindingError>& result,
    std::string_view target,
    std::string_view version,
    std::string_view code,
    std::string_view path) {
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue));
    expect(eq(result.error().target, target));
    expect(eq(result.error().version, version));
    expect(ne(result.error().message.find(code), std::string::npos));
    expect(ne(result.error().message.find(path), std::string::npos));
}

}  // namespace

UTest XvmRegistrationTest__RegistersChildBeforeRootWithNamespacedTransformedVersions{"XvmRegistrationTest.RegistersChildBeforeRootWithNamespacedTransformedVersions", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const xlings::xvm::RegistrationBatch batch{
        .provider = "xim:gcc",
        .providerVersion = "15.1.0",
        .nodes = {
            {
                .target = "gcc-ar",
                .version = "xim:gcc-15.1.0",
                .path = "/pkg/gcc/15.1.0/bin",
                .kind = "program",
                .sourceName = "gcc-ar-15",
                .destinationName = "gcc-ar",
                .binding = xlings::xvm::RegistrationBinding{
                    .rootTarget = "xim-gnu-gcc",
                    .rootVersion = "xim:15.1.0",
                },
            },
            {
                .target = "xim-gnu-gcc",
                .version = "xim:15.1.0",
                .path = "/pkg/gcc/15.1.0",
                .kind = "group",
            },
        },
    };

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->size(), 2u)));
    const auto& root =
        db.at("xim-gnu-gcc").versions.at("xim:15.1.0");
    const auto& child =
        db.at("gcc-ar").versions.at("xim:gcc-15.1.0");
    expect(fatal(static_cast<bool>(root.bindingGroup.has_value())));
    expect(fatal(static_cast<bool>(child.bindingGroup.has_value())));
    expect(eq(root.bindingGroup->group, "xim-gnu-gcc"));
    expect(eq(root.bindingGroup->rootTarget, "xim-gnu-gcc"));
    expect(eq(root.bindingGroup->rootVersion, "xim:15.1.0"));
    expect(eq(child.bindingGroup->provider, root.bindingGroup->provider));
    expect(eq(child.bindingGroup->providerVersion, root.bindingGroup->providerVersion));
    expect(eq(child.bindingGroup->group, root.bindingGroup->group));
    expect(eq(child.bindingGroup->rootTarget, root.bindingGroup->rootTarget));
    expect(eq(child.bindingGroup->rootVersion, root.bindingGroup->rootVersion));
    expect(eq(root.bindingMembers, (std::map<std::string, std::string>{
            {"gcc-ar", "xim:gcc-15.1.0"},
            {"xim-gnu-gcc", "xim:15.1.0"},
        })));
    expect(eq(db.at("xim-gnu-gcc")
            .bindings.at("gcc-ar").at("xim:15.1.0"), "xim:gcc-15.1.0"));
    expect(eq(db.at("gcc-ar")
            .bindings.at("xim-gnu-gcc").at("xim:gcc-15.1.0"), "xim:15.1.0"));
    expect(eq(workspace.at("gcc-ar"), "xim:gcc-15.1.0"));
    expect(eq(workspace.at("xim-gnu-gcc"), "xim:15.1.0"));
    expect(eq(installed.at("gcc-ar"), (std::vector<std::string>{"xim:gcc-15.1.0"})));
    expect(eq(installed.at("xim-gnu-gcc"), (std::vector<std::string>{"xim:15.1.0"})));
}};

namespace {

xlings::xvm::RegistrationNode make_registration_node(
    std::string target,
    std::string version,
    std::string kind = "program") {
    return {
        .target = std::move(target),
        .version = std::move(version),
        .path = "/pkg/provider/1.0.0",
        .kind = std::move(kind),
        .sourceName = "payload",
        .destinationName = "tool",
    };
}

xlings::xvm::RegistrationBinding make_registration_binding(
    std::string rootTarget,
    std::string rootVersion,
    std::string group = {}) {
    return {
        .rootTarget = std::move(rootTarget),
        .rootVersion = std::move(rootVersion),
        .group = std::move(group),
    };
}

xlings::xvm::RegistrationBatch make_registration_batch(
    std::vector<xlings::xvm::RegistrationNode> nodes) {
    return {
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .nodes = std::move(nodes),
    };
}

void expect_registration_error(
    const std::expected<
        std::vector<xlings::xvm::RegisteredMember>,
        xlings::xvm::RegistrationError>& result,
    xlings::xvm::RegistrationErrorKind kind,
    std::string_view path,
    std::string_view target = {},
    std::string_view version = {}) {
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, kind));
    expect(eq(result.error().path, path));
    expect(eq(result.error().target, target));
    expect(eq(result.error().version, version));
    expect(!static_cast<bool>(result.error().message.empty()));
}

void expect_registration_state_unchanged(
    const xlings::xvm::VersionDB& db,
    const xlings::xvm::Workspace& workspace,
    const xlings::xvm::WorkspaceInstalled& installed,
    const nlohmann::json& dbBefore,
    const xlings::xvm::Workspace& workspaceBefore,
    const xlings::xvm::WorkspaceInstalled& installedBefore) {
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}

}  // namespace

UTest XvmRegistrationTest__RootFirstAndRootLastSerializeIdentically{"XvmRegistrationTest.RootFirstAndRootLastSerializeIdentically", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto child = make_registration_node("tool", "repo:tool-1.0.0");
    child.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");

    xlings::xvm::VersionDB rootFirstDb;
    xlings::xvm::Workspace rootFirstWorkspace;
    xlings::xvm::WorkspaceInstalled rootFirstInstalled;
    auto rootFirst = xlings::xvm::apply_registration_batch(
        rootFirstDb, rootFirstWorkspace, rootFirstInstalled,
        make_registration_batch({root, child}));
    expect(fatal(static_cast<bool>(rootFirst.has_value()))) << rootFirst.error().message;

    xlings::xvm::VersionDB rootLastDb;
    xlings::xvm::Workspace rootLastWorkspace;
    xlings::xvm::WorkspaceInstalled rootLastInstalled;
    auto rootLast = xlings::xvm::apply_registration_batch(
        rootLastDb, rootLastWorkspace, rootLastInstalled,
        make_registration_batch({child, root}));
    expect(fatal(static_cast<bool>(rootLast.has_value()))) << rootLast.error().message;

    expect(eq(xlings::xvm::versions_to_json(rootFirstDb), xlings::xvm::versions_to_json(rootLastDb)));
    expect(eq(rootFirstWorkspace, rootLastWorkspace));
    expect(eq(rootFirstInstalled, rootLastInstalled));
}};

UTest XvmRegistrationErrorTest__RejectsPhantomRootWithoutMutation{"XvmRegistrationErrorTest.RejectsPhantomRootWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    db["sentinel"].versions["0"].path = "/sentinel";
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    auto child = make_registration_node("tool", "repo:1.0.0");
    child.binding =
        make_registration_binding("missing-root", "repo:1.0.0");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, make_registration_batch({child}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::RootNotInBatch,
        "/nodes/0/binding", "missing-root", "repo:1.0.0");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

UTest XvmRegistrationErrorTest__RejectsSelfBindingWithoutMutation{"XvmRegistrationErrorTest.RejectsSelfBindingWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto node = make_registration_node("root", "repo:1.0.0", "group");
    node.sourceName.clear();
    node.destinationName.clear();
    node.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, make_registration_batch({node}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::SelfBinding,
        "/nodes/0/binding", "root", "repo:1.0.0");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationErrorTest__RejectsDuplicateExactNodeWithoutMutation{"XvmRegistrationErrorTest.RejectsDuplicateExactNodeWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto node = make_registration_node("tool", "repo:1.0.0");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({node, node}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::DuplicateNode,
        "/nodes/1", "tool", "repo:1.0.0");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationErrorTest__RejectsTwoVersionsOfOneTargetInOneGroupWithoutMutation{"XvmRegistrationErrorTest.RejectsTwoVersionsOfOneTargetInOneGroupWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto first = make_registration_node("tool", "repo:tool-1.0.0");
    first.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    auto second = make_registration_node("tool", "repo:tool-alt-1.0.0");
    second.binding = first.binding;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root, first, second}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::TargetVersionConflict,
        "/nodes/2", "tool", "repo:tool-alt-1.0.0");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationErrorTest__RejectsOneGroupLabelWithTwoRoots{"XvmRegistrationErrorTest.RejectsOneGroupLabelWithTwoRoots", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto childA = make_registration_node("tool-a", "repo:a");
    childA.binding =
        make_registration_binding("root-a", "repo:a", "shared");
    auto childB = make_registration_node("tool-b", "repo:b");
    childB.binding =
        make_registration_binding("root-b", "repo:b", "shared");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({rootA, childA, rootB, childB}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::GroupConflict,
        "/nodes/3/binding/group", "tool-b", "repo:b");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationErrorTest__RejectsOneRootAssignedToTwoGroups{"XvmRegistrationErrorTest.RejectsOneRootAssignedToTwoGroups", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto childA = make_registration_node("tool-a", "repo:a");
    childA.binding =
        make_registration_binding("root", "repo:1.0.0", "group-a");
    auto childB = make_registration_node("tool-b", "repo:b");
    childB.binding =
        make_registration_binding("root", "repo:1.0.0", "group-b");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root, childA, childB}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::GroupConflict,
        "/nodes/2/binding/group", "tool-b", "repo:b");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

UTest XvmRegistrationErrorTest__RejectsInvalidBatchNodeAndBindingIdentity{"XvmRegistrationErrorTest.RejectsInvalidBatchNodeAndBindingIdentity", [] {
    struct Case {
        xlings::xvm::RegistrationBatch batch;
        xlings::xvm::RegistrationErrorKind kind;
        std::string path;
        std::string target;
        std::string version;
    };

    auto validNode = make_registration_node("tool", "repo:1.0.0");
    auto emptyProvider = make_registration_batch({validNode});
    emptyProvider.provider.clear();
    auto emptyRelease = make_registration_batch({validNode});
    emptyRelease.providerVersion.clear();
    auto emptyTargetNode = validNode;
    emptyTargetNode.target.clear();
    auto emptyVersionNode = validNode;
    emptyVersionNode.version.clear();
    auto emptyRootNode = validNode;
    emptyRootNode.binding =
        make_registration_binding("", "repo:1.0.0");
    auto emptyRootVersionNode = validNode;
    emptyRootVersionNode.binding =
        make_registration_binding("root", "");

    const std::vector<Case> cases{
        {
            std::move(emptyProvider),
            xlings::xvm::RegistrationErrorKind::InvalidBatchIdentity,
            "/provider", "", "",
        },
        {
            std::move(emptyRelease),
            xlings::xvm::RegistrationErrorKind::InvalidBatchIdentity,
            "/providerVersion", "", "",
        },
        {
            make_registration_batch({emptyTargetNode}),
            xlings::xvm::RegistrationErrorKind::InvalidNodeIdentity,
            "/nodes/0/target", "", "repo:1.0.0",
        },
        {
            make_registration_batch({emptyVersionNode}),
            xlings::xvm::RegistrationErrorKind::InvalidNodeIdentity,
            "/nodes/0/version", "tool", "",
        },
        {
            make_registration_batch({emptyRootNode}),
            xlings::xvm::RegistrationErrorKind::InvalidBindingIdentity,
            "/nodes/0/binding/rootTarget", "tool", "repo:1.0.0",
        },
        {
            make_registration_batch({emptyRootVersionNode}),
            xlings::xvm::RegistrationErrorKind::InvalidBindingIdentity,
            "/nodes/0/binding/rootVersion", "tool", "repo:1.0.0",
        },
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        xlings::xvm::Workspace workspace;
        xlings::xvm::WorkspaceInstalled installed;

        auto result = xlings::xvm::apply_registration_batch(
            db, workspace, installed, testCase.batch);

        expect_registration_error(
            result, testCase.kind, testCase.path,
            testCase.target, testCase.version);
        expect(static_cast<bool>(db.empty()));
        expect(static_cast<bool>(workspace.empty()));
        expect(static_cast<bool>(installed.empty()));
    };
    }
}};
