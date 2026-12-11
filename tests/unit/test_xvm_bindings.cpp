// tests/unit/test_xvm_bindings.cpp — the version database, its JSON round-trip, and the binding tree:
// registration, selection, removal and the xim -> xvm adapter.
//
// Split out of the former single 12.7k-line test_main.cpp. Section order
// and contents are unchanged; only the file boundary is new.
//
// Why the version database, its JSON round-trip and the binding tree share
// one file: GCC 16 ICEs (in finish_member_declaration, stl_map.h:107) when
// the first instantiation of std::map<std::string, xvm::VInfo> in a
// translation unit is required from a namespace-scope helper -- which is
// what the binding-tree fixtures are. The db and JSON sections instantiate
// it inside TEST bodies first, which is the accident that kept the old
// single test_main.cpp compiling. Splitting them apart reproduces the ICE,
// and an ICE additionally leaves a truncated .gcm behind that fails
// unrelated targets with "Bad file data". Keep them together until the
// compiler bug is fixed.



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
import xlings.core.compact;
import xlings.core.config;
import xlings.core.home_config;
import xlings.platform;
import xlings.libs.json;
import xlings.core.xself;
import xlings.core.profile;
import xlings.subos.gpu;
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
// xvm types tests
// ============================================================
Suite XvmTypesTest__VDataConstruction{"XvmTypesTest.VDataConstruction", [] {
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

Suite XvmTypesTest__VInfoConstruction{"XvmTypesTest.VInfoConstruction", [] {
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

Suite XvmTypesTest__VersionDBAndWorkspace{"XvmTypesTest.VersionDBAndWorkspace", [] {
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
Suite XvmDbTest__AddAndRemoveVersion{"XvmDbTest.AddAndRemoveVersion", [] {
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
Suite XvmDbTest__DisplayCoordinatePutsTheNamespaceInFront{"XvmDbTest.DisplayCoordinatePutsTheNamespaceInFront", [] {
    expect(eq(xlings::xvm::display_coordinate("mcpp", "local:0.0.27"), "local:mcpp@0.0.27"));
    expect(eq(xlings::xvm::display_coordinate("VBoxHeadless", "config:7.2.8"), "config:VBoxHeadless@7.2.8"));
    expect(eq(xlings::xvm::display_coordinate("llvm", "20.1.7"), "llvm@20.1.7"));
    expect(eq(xlings::xvm::display_coordinate("gcc", ""), "gcc"));
}};

// The rendered form has to be the form the catalog accepts, or the printed
// remedy is a string that only looks like a command.
Suite XvmDbTest__DisplayCoordinateRoundTripsThroughTheCatalogParser{"XvmDbTest.DisplayCoordinateRoundTripsThroughTheCatalogParser", [] {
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

Suite XvmDbTest__FuzzyVersionMatch{"XvmDbTest.FuzzyVersionMatch", [] {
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

Suite XvmDbTest__GetActiveVersion{"XvmDbTest.GetActiveVersion", [] {
    xlings::xvm::Workspace ws;
    ws["gcc"] = "15.1.0";
    ws["node"] = "22.0.0";

    expect(eq(xlings::xvm::get_active_version(ws, "gcc"), "15.1.0"));
    expect(eq(xlings::xvm::get_active_version(ws, "node"), "22.0.0"));
    expect(eq(xlings::xvm::get_active_version(ws, "python"), ""));
}};

Suite XvmDbTest__GetVDataAndVInfo{"XvmDbTest.GetVDataAndVInfo", [] {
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

Suite XvmDbTest__AddVersionStoresMaterializationMetadataPerVersion{"XvmDbTest.AddVersionStoresMaterializationMetadataPerVersion", [] {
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

Suite XvmDbTest__AddVersionPreservesVirtualGroupWithoutProgramPayload{"XvmDbTest.AddVersionPreservesVirtualGroupWithoutProgramPayload", [] {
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

Suite XvmDbTest__GetBinding{"XvmDbTest.GetBinding", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/usr/bin");
    db["gcc"].bindings["g++"]["15.1.0"] = "g++-15";
    db["gcc"].bindings["g++"]["14.2.0"] = "g++-14";

    expect(eq(xlings::xvm::get_binding(db, "gcc", "g++", "15.1.0"), "g++-15"));
    expect(eq(xlings::xvm::get_binding(db, "gcc", "g++", "14.2.0"), "g++-14"));
    expect(eq(xlings::xvm::get_binding(db, "gcc", "g++", "99.0.0"), ""));
    expect(eq(xlings::xvm::get_binding(db, "gcc", "clang", "15.1.0"), ""));
}};

Suite XvmDbTest__ExpandPath{"XvmDbTest.ExpandPath", [] {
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

Suite XvmJsonTest__VDataRoundTrip{"XvmJsonTest.VDataRoundTrip", [] {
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

Suite XvmJsonTest__VDataMinimal{"XvmJsonTest.VDataMinimal", [] {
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

Suite XvmJsonTest__BindingGroupManifestAndMaterializationRoundTrip{"XvmJsonTest.BindingGroupManifestAndMaterializationRoundTrip", [] {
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

Suite XvmJsonTest__LegacyVDataOmitsProviderAndMaterializationMetadata{"XvmJsonTest.LegacyVDataOmitsProviderAndMaterializationMetadata", [] {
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

Suite XvmJsonTest__MalformedCanonicalEntriesRecordAndPersistIntegrityIssues{"XvmJsonTest.MalformedCanonicalEntriesRecordAndPersistIntegrityIssues", [] {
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

Suite XvmJsonTest__MalformedCanonicalContainersRecordIntegrityIssues{"XvmJsonTest.MalformedCanonicalContainersRecordIntegrityIssues", [] {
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

Suite XvmJsonTest__NonObjectBindingGroupPersistsIntegrityFailure{"XvmJsonTest.NonObjectBindingGroupPersistsIntegrityFailure", [] {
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

Suite XvmJsonTest__EveryInvalidBindingGroupFieldPersistsIntegrityFailure{"XvmJsonTest.EveryInvalidBindingGroupFieldPersistsIntegrityFailure", [] {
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

Suite XvmJsonTest__MalformedPersistedIssueStateBecomesDurableFailure{"XvmJsonTest.MalformedPersistedIssueStateBecomesDurableFailure", [] {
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

Suite XvmJsonTest__DuplicateDerivedIntegrityIssuesCollapseAcrossReloads{"XvmJsonTest.DuplicateDerivedIntegrityIssuesCollapseAcrossReloads", [] {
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

Suite XvmJsonTest__EmptyBindingMemberTargetAndVersionPersistFailures{"XvmJsonTest.EmptyBindingMemberTargetAndVersionPersistFailures", [] {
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

Suite XvmJsonTest__EmptyHeaderSourcePersistsWhileEmptyDestinationIsValid{"XvmJsonTest.EmptyHeaderSourcePersistsWhileEmptyDestinationIsValid", [] {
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

Suite XvmJsonTest__PerVersionMetadataSupportsDifferentProvidersForOneTarget{"XvmJsonTest.PerVersionMetadataSupportsDifferentProvidersForOneTarget", [] {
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

Suite XvmJsonTest__VInfoRoundTrip{"XvmJsonTest.VInfoRoundTrip", [] {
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

Suite XvmJsonTest__VersionDBRoundTrip{"XvmJsonTest.VersionDBRoundTrip", [] {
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

Suite XvmJsonTest__WorkspaceRoundTrip{"XvmJsonTest.WorkspaceRoundTrip", [] {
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
Suite XvmSubosWorkspaceJsonTest__LegacyStringFormImpliesInstalled{"XvmSubosWorkspaceJsonTest.LegacyStringFormImpliesInstalled", [] {
    auto j = nlohmann::json::parse(R"({ "gcc": "15.1.0" })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);

    expect(eq(sws.active.at("gcc"), "15.1.0"));
    expect(fatal(static_cast<bool>(sws.installed.contains("gcc"))));
    expect(eq(sws.installed.at("gcc"), std::vector<std::string>{"15.1.0"}));
}};

Suite XvmSubosWorkspaceJsonTest__ActiveIsAddedToInstalledWhenMissing{"XvmSubosWorkspaceJsonTest.ActiveIsAddedToInstalledWhenMissing", [] {
    auto j = nlohmann::json::parse(R"({
        "gcc": { "active": "16.1.0", "installed": ["15.1.0"] }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);

    auto& installed = sws.installed.at("gcc");
    expect(eq(installed.size(), 2u));
    expect(ne(std::find(installed.begin(), installed.end(), "16.1.0"), installed.end()));
    expect(ne(std::find(installed.begin(), installed.end(), "15.1.0"), installed.end()));
}};

Suite XvmSubosWorkspaceJsonTest__InstalledIsNotDuplicated{"XvmSubosWorkspaceJsonTest.InstalledIsNotDuplicated", [] {
    auto j = nlohmann::json::parse(R"({
        "gcc": { "active": "15.1.0", "installed": ["15.1.0", "16.1.0"] }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);
    expect(eq(sws.installed.at("gcc").size(), 2u));
}};

Suite XvmSubosWorkspaceJsonTest__InstalledOnlyEntryKeepsNoActive{"XvmSubosWorkspaceJsonTest.InstalledOnlyEntryKeepsNoActive", [] {
    // The one shape that must NOT gain an active version out of nowhere.
    auto j = nlohmann::json::parse(R"({
        "gcc": { "installed": ["15.1.0", "16.1.0"] }
    })");
    auto sws = xlings::xvm::subos_workspace_from_json(j);
    expect(!static_cast<bool>(sws.active.contains("gcc")));
    expect(eq(sws.installed.at("gcc").size(), 2u));
}};

Suite XvmSubosWorkspaceJsonTest__PlatformConditionalFormImpliesInstalled{"XvmSubosWorkspaceJsonTest.PlatformConditionalFormImpliesInstalled", [] {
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

Suite XvmSubosWorkspaceJsonTest__RoundTripIsAFixedPoint{"XvmSubosWorkspaceJsonTest.RoundTripIsAFixedPoint", [] {
    auto j = nlohmann::json::parse(R"({ "gcc": "15.1.0" })");
    auto once = xlings::xvm::subos_workspace_from_json(j);
    auto written = xlings::xvm::subos_workspace_to_json(once);
    auto twice = xlings::xvm::subos_workspace_from_json(written);

    expect(eq(once.active, twice.active));
    expect(eq(once.installed, twice.installed));
    expect(eq(written, xlings::xvm::subos_workspace_to_json(twice)));
}};

Suite XvmJsonTest__FromJsonEmptyObject{"XvmJsonTest.FromJsonEmptyObject", [] {
    auto j = nlohmann::json::object();
    auto db = xlings::xvm::versions_from_json(j);
    expect(static_cast<bool>(db.empty()));

    auto ws = xlings::xvm::workspace_from_json(j);
    expect(static_cast<bool>(ws.empty()));
}};

Suite XvmJsonTest__FromJsonNonObject{"XvmJsonTest.FromJsonNonObject", [] {
    auto j = nlohmann::json::array();
    auto db = xlings::xvm::versions_from_json(j);
    expect(static_cast<bool>(db.empty()));

    auto ws = xlings::xvm::workspace_from_json(j);
    expect(static_cast<bool>(ws.empty()));
}};

Suite XvmJsonTest__WorkspacePlatformAwareManifestParsing{"XvmJsonTest.WorkspacePlatformAwareManifestParsing", [] {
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

Suite XvmJsonTest__FullConfigJsonRoundTrip{"XvmJsonTest.FullConfigJsonRoundTrip", [] {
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
Suite XvmVDataFieldsTest__IncludedirLibdirConstruction{"XvmVDataFieldsTest.IncludedirLibdirConstruction", [] {
    xlings::xvm::VData vdata;
    vdata.path = "/usr/bin";
    vdata.includedir = "/opt/glibc/2.39/include";
    vdata.libdir = "/opt/glibc/2.39/lib64";

    expect(eq(vdata.includedir, "/opt/glibc/2.39/include"));
    expect(eq(vdata.libdir, "/opt/glibc/2.39/lib64"));
}};

Suite XvmVDataFieldsTest__IncludedirLibdirJsonRoundTrip{"XvmVDataFieldsTest.IncludedirLibdirJsonRoundTrip", [] {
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

Suite XvmVDataFieldsTest__EmptyIncludedirLibdirNotSerialized{"XvmVDataFieldsTest.EmptyIncludedirLibdirNotSerialized", [] {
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

Suite XvmVDataFieldsTest__FullConfigWithNewFields{"XvmVDataFieldsTest.FullConfigWithNewFields", [] {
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
Suite XvmDbTest__MatchLatestPicksHighest{"XvmDbTest.MatchLatestPicksHighest", [] {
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

Suite XvmDbTest__NamespacedVersionMatch{"XvmDbTest.NamespacedVersionMatch", [] {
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

Suite XvmRegistrationTest__RegistersChildBeforeRootWithNamespacedTransformedVersions{"XvmRegistrationTest.RegistersChildBeforeRootWithNamespacedTransformedVersions", [] {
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

Suite XvmRegistrationTest__RootFirstAndRootLastSerializeIdentically{"XvmRegistrationTest.RootFirstAndRootLastSerializeIdentically", [] {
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

Suite XvmRegistrationErrorTest__RejectsPhantomRootWithoutMutation{"XvmRegistrationErrorTest.RejectsPhantomRootWithoutMutation", [] {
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

Suite XvmRegistrationErrorTest__RejectsSelfBindingWithoutMutation{"XvmRegistrationErrorTest.RejectsSelfBindingWithoutMutation", [] {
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

Suite XvmRegistrationErrorTest__RejectsDuplicateExactNodeWithoutMutation{"XvmRegistrationErrorTest.RejectsDuplicateExactNodeWithoutMutation", [] {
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

Suite XvmRegistrationErrorTest__RejectsTwoVersionsOfOneTargetInOneGroupWithoutMutation{"XvmRegistrationErrorTest.RejectsTwoVersionsOfOneTargetInOneGroupWithoutMutation", [] {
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

Suite XvmRegistrationErrorTest__RejectsOneGroupLabelWithTwoRoots{"XvmRegistrationErrorTest.RejectsOneGroupLabelWithTwoRoots", [] {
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

Suite XvmRegistrationErrorTest__RejectsOneRootAssignedToTwoGroups{"XvmRegistrationErrorTest.RejectsOneRootAssignedToTwoGroups", [] {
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

Suite XvmRegistrationErrorTest__RejectsInvalidBatchNodeAndBindingIdentity{"XvmRegistrationErrorTest.RejectsInvalidBatchNodeAndBindingIdentity", [] {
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

Suite XvmRegistrationErrorTest__RejectsInvalidNodePayloadAtIndexedPathWithoutMutation{"XvmRegistrationErrorTest.RejectsInvalidNodePayloadAtIndexedPathWithoutMutation", [] {
    struct Case {
        xlings::xvm::RegistrationNode node;
        std::string path;
    };

    auto unsupported =
        make_registration_node("archive", "repo:archive", "archive");
    auto emptyProgramSource =
        make_registration_node("program", "repo:program", "program");
    emptyProgramSource.sourceName.clear();
    auto emptyProgramDestination =
        make_registration_node("program", "repo:program", "program");
    emptyProgramDestination.destinationName.clear();
    auto emptyLibrarySource =
        make_registration_node("library", "repo:library", "lib");
    emptyLibrarySource.sourceName.clear();
    auto emptyLibraryDestination =
        make_registration_node("library", "repo:library", "lib");
    emptyLibraryDestination.destinationName.clear();

    const std::vector<Case> cases{
        {
            std::move(unsupported),
            "/nodes/0/kind",
        },
        {
            std::move(emptyProgramSource),
            "/nodes/0/sourceName",
        },
        {
            std::move(emptyProgramDestination),
            "/nodes/0/destinationName",
        },
        {
            std::move(emptyLibrarySource),
            "/nodes/0/sourceName",
        },
        {
            std::move(emptyLibraryDestination),
            "/nodes/0/destinationName",
        },
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        db["sentinel"].versions["0"].path = "/sentinel";
        xlings::xvm::Workspace workspace{{"sentinel", "0"}};
        xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
        const auto dbBefore = xlings::xvm::versions_to_json(db);
        const auto workspaceBefore = workspace;
        const auto installedBefore = installed;

        auto result = xlings::xvm::apply_registration_batch(
            db, workspace, installed,
            make_registration_batch({testCase.node}));

        expect_registration_error(
            result,
            xlings::xvm::RegistrationErrorKind::InvalidNodePayload,
            testCase.path, testCase.node.target, testCase.node.version);
        expect_registration_state_unchanged(
            db, workspace, installed,
            dbBefore, workspaceBefore, installedBefore);
    };
    }
}};

Suite XvmRegistrationOwnershipTest__RejectsPersistedGroupLabelWithDifferentRootWithoutMutation{"XvmRegistrationOwnershipTest.RejectsPersistedGroupLabelWithDifferentRootWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef existingGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "old-root",
        .rootVersion = "repo:old-root",
    };
    auto& oldRoot = db["old-root"].versions["repo:old-root"];
    oldRoot.path = "/pkg/provider/old";
    oldRoot.kind = "group";
    oldRoot.bindingGroup = existingGroup;
    oldRoot.bindingMembers = {
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;

    auto newRoot =
        make_registration_node("new-root", "repo:new-root", "group");
    auto newTool =
        make_registration_node("new-tool", "repo:new-tool");
    newTool.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({newRoot, newTool}));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::GroupConflict,
        "/nodes/1/binding/group", "new-tool", "repo:new-tool");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__RejectsPersistedGroupLabelWithDuplicateRootsWithoutMutation{"XvmRegistrationOwnershipTest.RejectsPersistedGroupLabelWithDuplicateRootsWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef oldGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "old-root",
        .rootVersion = "repo:old-root",
    };
    auto& oldRoot = db["old-root"].versions["repo:old-root"];
    oldRoot.path = "/pkg/provider/old";
    oldRoot.kind = "group";
    oldRoot.bindingGroup = oldGroup;
    oldRoot.bindingMembers = {
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;

    const xlings::xvm::BindingGroupRef otherGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "other-root",
        .rootVersion = "repo:other-root",
    };
    auto& otherRoot = db["other-root"].versions["repo:other-root"];
    otherRoot.path = "/pkg/provider/other";
    otherRoot.kind = "group";
    otherRoot.bindingGroup = otherGroup;
    otherRoot.bindingMembers = {
        {"other-root", "repo:other-root"},
    };
    otherRoot.bindingMembersDeclared = true;

    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("fresh", "repo:fresh"),
        }));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::GroupConflict,
        "/bindingGroups/shared", "other-root", "repo:other-root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__MissingPersistedRootStillRequiresEveryOwnedMemberWithoutMutation{"XvmRegistrationOwnershipTest.MissingPersistedRootStillRequiresEveryOwnedMemberWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef existingGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "shared",
        .rootTarget = "root",
        .rootVersion = "repo:root",
    };
    auto& oldMember = db["old-member"].versions["repo:old-member"];
    oldMember.path = "/pkg/provider/old";
    oldMember.kind = "program";
    oldMember.sourceName = "old-member";
    oldMember.destinationName = "old-member";
    oldMember.bindingGroup = existingGroup;

    auto root = make_registration_node("root", "repo:root", "group");
    auto newMember =
        make_registration_node("new-member", "repo:new-member");
    newMember.binding =
        make_registration_binding("root", "repo:root", "shared");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root, newMember}));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteOwnedGroup,
        "/nodes/1/binding/group",
        "old-member", "repo:old-member");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__MissingPersistedRootRejectsDifferentIncomingGroupWithoutMutation{"XvmRegistrationOwnershipTest.MissingPersistedRootRejectsDifferentIncomingGroupWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const auto oldGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "old-group",
        "shared-root", "repo:root");
    add_provider_group_member(
        db, "old-member", "repo:old-member", oldGroup,
        "program", "old-member", "old-member");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto root =
        make_registration_node("shared-root", "repo:root", "group");
    auto newMember =
        make_registration_node("new-member", "repo:new-member");
    newMember.binding = make_registration_binding(
        "shared-root", "repo:root", "new-group");

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root, newMember}));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/bindingGroups/old-group", "shared-root", "repo:root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__RejectsPersistedTwoLabelsForOneRootWithoutMutation{"XvmRegistrationOwnershipTest.RejectsPersistedTwoLabelsForOneRootWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    const auto alphaGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "alpha",
        "shared-root", "repo:root");
    auto& root = add_provider_group_member(
        db, "shared-root", "repo:root", alphaGroup, "group");
    root.bindingMembers = {
        {"shared-root", "repo:root"},
    };
    root.bindingMembersDeclared = true;
    const auto betaGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "beta",
        "shared-root", "repo:root");
    add_provider_group_member(
        db, "beta-member", "repo:beta", betaGroup,
        "program", "beta-member", "beta-member");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("fresh", "repo:fresh"),
        }));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/bindingGroups/beta", "shared-root", "repo:root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__CompleteSameOwnerRootMigrationIsAtomicAndOrderIndependent{"XvmRegistrationOwnershipTest.CompleteSameOwnerRootMigrationIsAtomicAndOrderIndependent", [] {
    const auto oldGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "shared",
        "old-root", "repo:old-root");
    xlings::xvm::VersionDB initialDb;
    auto& oldRoot = add_provider_group_member(
        initialDb, "old-root", "repo:old-root", oldGroup, "group");
    oldRoot.bindingMembers = {
        {"old-a", "repo:old-a"},
        {"old-b", "repo:old-b"},
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;
    oldRoot.bindingHeaders = {
        {
            .sourceDir = "/pkg/old/include",
            .destinationPrefix = "old",
        },
    };
    oldRoot.bindingHeadersDeclared = true;
    add_provider_group_member(
        initialDb, "old-a", "repo:old-a", oldGroup,
        "program", "old-a", "old-a");
    add_provider_group_member(
        initialDb, "old-b", "repo:old-b", oldGroup,
        "program", "old-b", "old-b");
    initialDb["old-root"].bindings["old-a"]["repo:old-root"] =
        "repo:old-a";
    initialDb["old-a"].bindings["old-root"]["repo:old-a"] =
        "repo:old-root";
    initialDb["old-root"].bindings["old-b"]["repo:old-root"] =
        "repo:old-b";
    initialDb["old-b"].bindings["old-root"]["repo:old-b"] =
        "repo:old-root";
    const xlings::xvm::Workspace initialWorkspace{
        {"old-a", "repo:old-a"},
        {"old-b", "repo:old-b"},
        {"old-root", "repo:old-root"},
    };
    const xlings::xvm::WorkspaceInstalled initialInstalled{
        {"old-a", {"repo:old-a"}},
        {"old-b", {"repo:old-b"}},
        {"old-root", {"repo:old-root"}},
    };

    auto newRoot =
        make_registration_node("new-root", "repo:new-root", "group");
    auto migratedOldRoot =
        make_registration_node("old-root", "repo:old-root", "group");
    migratedOldRoot.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto migratedA =
        make_registration_node("old-a", "repo:old-a");
    migratedA.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto migratedB =
        make_registration_node("old-b", "repo:old-b");
    migratedB.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto forwardBatch = make_registration_batch({
        migratedA,
        newRoot,
        migratedOldRoot,
        migratedB,
    });
    auto reverseBatch = forwardBatch;
    std::ranges::reverse(reverseBatch.nodes);

    auto forwardDb = initialDb;
    auto forwardWorkspace = initialWorkspace;
    auto forwardInstalled = initialInstalled;
    auto forward = xlings::xvm::apply_registration_batch(
        forwardDb, forwardWorkspace, forwardInstalled, forwardBatch);
    auto reverseDb = initialDb;
    auto reverseWorkspace = initialWorkspace;
    auto reverseInstalled = initialInstalled;
    auto reverse = xlings::xvm::apply_registration_batch(
        reverseDb, reverseWorkspace, reverseInstalled, reverseBatch);

    expect(fatal(static_cast<bool>(forward.has_value()))) << forward.error().message;
    expect(fatal(static_cast<bool>(reverse.has_value()))) << reverse.error().message;
    expect(eq(xlings::xvm::versions_to_json(forwardDb), xlings::xvm::versions_to_json(reverseDb)));
    expect(eq(forwardWorkspace, reverseWorkspace));
    expect(eq(forwardInstalled, reverseInstalled));

    const std::map<std::string, std::string> expectedMembers{
        {"new-root", "repo:new-root"},
        {"old-a", "repo:old-a"},
        {"old-b", "repo:old-b"},
        {"old-root", "repo:old-root"},
    };
    const auto& migratedRoot =
        forwardDb.at("new-root").versions.at("repo:new-root");
    expect(eq(migratedRoot.bindingMembers, expectedMembers));
    expect(static_cast<bool>(migratedRoot.bindingHeaders.empty()));

    for (const auto& [target, version] : expectedMembers) {
        const auto& member = forwardDb.at(target).versions.at(version);
        expect(fatal(static_cast<bool>(member.bindingGroup.has_value())));
        expect(eq(member.bindingGroup->group, "shared"));
        expect(eq(member.bindingGroup->rootTarget, "new-root"));
        expect(eq(member.bindingGroup->rootVersion, "repo:new-root"));
    }
    std::size_t sharedRefCount = 0;
    std::set<std::pair<std::string, std::string>> sharedRoots;
    for (const auto& [_, info] : forwardDb) {
        for (const auto& versionEntry : info.versions) {
            const auto& data = versionEntry.second;
            if (!data.bindingGroup
                || data.bindingGroup->provider != "repo:provider"
                || data.bindingGroup->providerVersion != "1.0.0"
                || data.bindingGroup->group != "shared") {
                continue;
            }
            ++sharedRefCount;
            sharedRoots.emplace(
                data.bindingGroup->rootTarget,
                data.bindingGroup->rootVersion);
        }
    }
    expect(eq(sharedRefCount, expectedMembers.size()));
    expect(eq(sharedRoots, (std::set<std::pair<std::string, std::string>>{
            {"new-root", "repo:new-root"},
        })));

    const auto& migratedOldRootData =
        forwardDb.at("old-root").versions.at("repo:old-root");
    expect(static_cast<bool>(migratedOldRootData.bindingMembers.empty()));
    expect(!static_cast<bool>(migratedOldRootData.bindingMembersDeclared));
    expect(static_cast<bool>(migratedOldRootData.bindingHeaders.empty()));
    expect(!static_cast<bool>(migratedOldRootData.bindingHeadersDeclared));
    expect(!static_cast<bool>(forwardDb.at("old-root").bindings.contains("old-a")));
    expect(!static_cast<bool>(forwardDb.at("old-root").bindings.contains("old-b")));
    expect(!static_cast<bool>(forwardDb.at("old-a").bindings.contains("old-root")));
    expect(!static_cast<bool>(forwardDb.at("old-b").bindings.contains("old-root")));
    expect(eq(forwardDb.at("old-root")
            .bindings.at("new-root").at("repo:old-root"), "repo:new-root"));
}};

Suite XvmRegistrationOwnershipTest__RootMigrationRejectsOmittedManifestOnlyMemberWithoutMutation{"XvmRegistrationOwnershipTest.RootMigrationRejectsOmittedManifestOnlyMemberWithoutMutation", [] {
    const auto oldGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "shared",
        "old-root", "repo:old-root");
    xlings::xvm::VersionDB db;
    auto& oldRoot = add_provider_group_member(
        db, "old-root", "repo:old-root", oldGroup, "group");
    oldRoot.bindingMembers = {
        {"manifest-only", "repo:manifest-only"},
        {"old-member", "repo:old-member"},
        {"old-root", "repo:old-root"},
    };
    oldRoot.bindingMembersDeclared = true;
    add_provider_group_member(
        db, "old-member", "repo:old-member", oldGroup,
        "program", "old-member", "old-member");
    auto& manifestOnly =
        db["manifest-only"].versions["repo:manifest-only"];
    manifestOnly.path = "/pkg/provider/1.0.0";
    manifestOnly.kind = "program";
    manifestOnly.sourceName = "manifest-only";
    manifestOnly.destinationName = "manifest-only";

    auto newRoot =
        make_registration_node("new-root", "repo:new-root", "group");
    auto migratedOldRoot =
        make_registration_node("old-root", "repo:old-root", "group");
    migratedOldRoot.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    auto migratedMember =
        make_registration_node("old-member", "repo:old-member");
    migratedMember.binding = make_registration_binding(
        "new-root", "repo:new-root", "shared");
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            migratedOldRoot,
            migratedMember,
            newRoot,
        }));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteOwnedGroup,
        "/nodes/0", "manifest-only", "repo:manifest-only");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__RejectsOtherProviderExactCollisionWithoutMutation{"XvmRegistrationOwnershipTest.RejectsOtherProviderExactCollisionWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    auto& existing = db["tool"].versions["repo:1.0.0"];
    existing.path = "/other/tool";
    existing.kind = "program";
    existing.sourceName = "other-tool";
    existing.destinationName = "tool";
    existing.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "other:provider",
        .providerVersion = "1.0.0",
        .group = "tool",
        .rootTarget = "tool",
        .rootVersion = "repo:1.0.0",
    };
    existing.bindingMembers = {{"tool", "repo:1.0.0"}};
    existing.bindingMembersDeclared = true;
    xlings::xvm::Workspace workspace{{"tool", "repo:1.0.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"tool", {"repo:1.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("tool", "repo:1.0.0"),
        }));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::OwnershipConflict,
        "/nodes/0", "tool", "repo:1.0.0");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__RejectsSameProviderDifferentReleaseCollisionWithoutMutation{"XvmRegistrationOwnershipTest.RejectsSameProviderDifferentReleaseCollisionWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    auto& existing = db["tool"].versions["repo:1.0.0"];
    existing.path = "/provider/old";
    existing.kind = "program";
    existing.sourceName = "old-tool";
    existing.destinationName = "tool";
    existing.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "repo:provider",
        .providerVersion = "0.9.0",
        .group = "tool",
        .rootTarget = "tool",
        .rootVersion = "repo:1.0.0",
    };
    existing.bindingMembers = {{"tool", "repo:1.0.0"}};
    existing.bindingMembersDeclared = true;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const auto dbBefore = xlings::xvm::versions_to_json(db);

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("tool", "repo:1.0.0"),
        }));

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::OwnershipConflict,
        "/nodes/0", "tool", "repo:1.0.0");
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

Suite XvmRegistrationOwnershipTest__SameOwnerReregistrationIsIdempotent{"XvmRegistrationOwnershipTest.SameOwnerReregistrationIsIdempotent", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto child = make_registration_node("tool", "repo:tool-1.0.0");
    child.sourceName = "tool-real";
    child.destinationName = "tool";
    child.alias = {"--driver-mode=gcc"};
    child.envs = {{"TOOLCHAIN_ROOT", "/pkg/provider/1.0.0"}};
    child.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    const auto batch = make_registration_batch({child, root});

    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    const auto dbAfterFirst = xlings::xvm::versions_to_json(db);
    const auto workspaceAfterFirst = workspace;
    const auto installedAfterFirst = installed;

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;
    expect(eq(xlings::xvm::versions_to_json(db), dbAfterFirst));
    expect(eq(workspace, workspaceAfterFirst));
    expect(eq(installed, installedAfterFirst));
    expect(eq(db.at("root").bindings.at("tool").size(), 1u));
    expect(eq(db.at("tool").bindings.at("root").size(), 1u));
}};

namespace {

void seed_complete_legacy_registration_group(
    xlings::xvm::VersionDB& db) {
    auto& rootInfo = db["legacy-root"];
    rootInfo.type = "program";
    rootInfo.filename = "legacy-root-real";
    auto& root = rootInfo.versions["repo:1.0.0"];
    root.path = "/pkg/provider/1.0.0";
    root.alias = {"root-alias"};
    root.envs = {{"ROOT_ENV", "root"}};

    auto& childInfo = db["tool"];
    childInfo.type = "program";
    childInfo.filename = "tool-real";
    auto& child = childInfo.versions["repo:tool-1.0.0"];
    child.path = "/pkg/provider/1.0.0";
    child.alias = {"tool-alias"};
    child.envs = {{"TOOL_ENV", "tool"}};

    rootInfo.bindings["tool"]["repo:1.0.0"] =
        "repo:tool-1.0.0";
    childInfo.bindings["legacy-root"]["repo:tool-1.0.0"] =
        "repo:1.0.0";
}

xlings::xvm::RegistrationBatch complete_legacy_adoption_batch() {
    auto root =
        make_registration_node("legacy-root", "repo:1.0.0");
    root.sourceName = "legacy-root-real";
    root.destinationName = "legacy-root";
    root.alias = {"root-alias"};
    root.envs = {{"ROOT_ENV", "root"}};
    auto child =
        make_registration_node("tool", "repo:tool-1.0.0");
    child.sourceName = "tool-real";
    child.destinationName = "tool";
    child.alias = {"tool-alias"};
    child.envs = {{"TOOL_ENV", "tool"}};
    child.binding = make_registration_binding(
        "legacy-root", "repo:1.0.0");
    return make_registration_batch({child, root});
}

}  // namespace

Suite XvmRegistrationOwnershipTest__AdoptsCompatibleCompleteLegacyGroup{"XvmRegistrationOwnershipTest.AdoptsCompatibleCompleteLegacyGroup", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, complete_legacy_adoption_batch());

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    auto selection = xlings::xvm::resolve_binding_selection(
        db, "tool", "repo:tool-1.0.0");
    expect(fatal(static_cast<bool>(selection.has_value()))) << selection.error().message;
    expect(eq(selection->members, (std::map<std::string, std::string>{
            {"legacy-root", "repo:1.0.0"},
            {"tool", "repo:tool-1.0.0"},
        })));
    expect(eq(db.at("tool")
            .versions.at("repo:tool-1.0.0")
            .bindingGroup->provider, "repo:provider"));
}};

Suite XvmRegistrationOwnershipTest__AdoptsOwnerlessLegacyGroupWithNormalizedVirtualPayload{"XvmRegistrationOwnershipTest.AdoptsOwnerlessLegacyGroupWithNormalizedVirtualPayload", [] {
    xlings::xvm::VersionDB db;
    auto& info = db["virtual"];
    info.type = "group";
    auto& legacy = info.versions["repo:virtual"];
    legacy.path = "/pkg/provider/1.0.0";
    legacy.kind = "group";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto group =
        make_registration_node("virtual", "repo:virtual", "group");
    group.sourceName = "ignored-payload";
    group.destinationName = "ignored-shim";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({group}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& adopted = db.at("virtual").versions.at("repo:virtual");
    expect(static_cast<bool>(adopted.sourceName.empty()));
    expect(static_cast<bool>(adopted.destinationName.empty()));
    expect(fatal(static_cast<bool>(adopted.bindingGroup.has_value())));
    expect(eq(adopted.bindingGroup->group, "virtual"));
}};

// An owner-less entry is one an OLD client wrote, before registrations
// recorded who owns them. Refusing to overwrite it protected a claim that
// does not exist: nobody owns it, so nobody can be asked to release it. The
// refusal's own hint said "uninstall it before reinstalling", and for exactly
// these entries `remove` keeps them (#443) -- so the two ends met and the
// user's only exit was hand-editing the state file (#422).
//
// Adopting the entry in place is that exit. Measured shape from a real home:
// an llvm@20.1.7 whose recorded path used Windows backslashes ON LINUX, i.e.
// a registration that is not merely different but wrong. Refusing to replace
// it preserves the damage.
Suite XvmRegistrationOwnershipTest__AdoptsIncompatibleLegacyPayloadInPlace{"XvmRegistrationOwnershipTest.AdoptsIncompatibleLegacyPayloadInPlace", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace{{"tool", "repo:tool-1.0.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"tool", {"repo:tool-1.0.0"}},
    };
    auto batch = complete_legacy_adoption_batch();
    batch.nodes[0].path = "/different/payload";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& adopted = db.at("tool").versions.at("repo:tool-1.0.0");
    expect(eq(adopted.path, "/different/payload"));
}};

// Adoption must leave the entry OWNED. That is what makes this a repair
// rather than a hole: the next provider that tries to take the same
// name@version now meets OwnershipConflict, which the owner-less entry could
// never raise.
Suite XvmRegistrationOwnershipTest__AdoptedLegacyEntryBecomesOwned{"XvmRegistrationOwnershipTest.AdoptedLegacyEntryBecomesOwned", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes[0].path = "/different/payload";

    expect(fatal(static_cast<bool>(xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch).has_value())));

    const auto& adopted = db.at("tool").versions.at("repo:tool-1.0.0");
    expect(fatal(static_cast<bool>(adopted.bindingGroup.has_value())));
    expect(eq(adopted.bindingGroup->provider, "repo:provider"));
    expect(eq(adopted.bindingGroup->providerVersion, "1.0.0"));
}};

// Silent adoption would be its own defect -- the payload behind a name
// changed and nothing said so. The batch reports which members it took over
// and on which field they differed, so the installer can print it.
Suite XvmRegistrationOwnershipTest__ReportsWhichLegacyEntriesWereAdopted{"XvmRegistrationOwnershipTest.ReportsWhichLegacyEntriesWereAdopted", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes[0].path = "/different/payload";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    auto adopted = std::ranges::find_if(*result, [](const auto& member) {
        return member.target == "tool";
    });
    expect(fatal(ne(adopted, result->end())));
    expect(static_cast<bool>(adopted->adoptedLegacy));
    expect(eq(adopted->adoptedLegacyField, "path"));
}};

// A re-registration that changes nothing is not an adoption, and must not be
// announced as one.
Suite XvmRegistrationOwnershipTest__UnchangedLegacyEntryIsNotReportedAdopted{"XvmRegistrationOwnershipTest.UnchangedLegacyEntryIsNotReportedAdopted", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, complete_legacy_adoption_batch());

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    for (const auto& member : *result) {
        expect(!static_cast<bool>(member.adoptedLegacy)) << member.target;
    }
}};

// An omitted member that is plainly this package's own leftover is DETACHED,
// not refused over.
//
// The refusal that used to live here could not tell "the recipe on this
// platform does not produce that name" from "the batch is wrong", and the
// first is real: a home carried over from Windows records `cl`, `lib`, `link`
// and `rc` against an llvm payload that a Linux recipe never registers. With
// the refusal in place neither install nor remove could touch the package
// again. Detaching keeps the record (so nothing is destroyed here) and drops
// only its edge into this release; `self doctor` is what decides whether the
// leftover is prunable.
Suite XvmRegistrationOwnershipTest__DetachesOwnerLessLegacyMemberSharingThePayload{"XvmRegistrationOwnershipTest.DetachesOwnerLessLegacyMemberSharingThePayload", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());   // drop `tool`
    std::vector<xlings::xvm::DetachedLegacyMember> detached;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch, &detached);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(detached.size(), 1u)));
    expect(eq(detached[0].target, "tool"));
    expect(eq(detached[0].version, "repo:tool-1.0.0"));
    // The record survives -- detaching is not deleting.
    expect(fatal(static_cast<bool>(db.contains("tool"))));
    expect(static_cast<bool>(db.at("tool").versions.contains("repo:tool-1.0.0")));
    // ...but it no longer claims to be part of the release.
    expect(static_cast<bool>(db.at("tool").bindings.empty()));
    expect(!static_cast<bool>(db.at("legacy-root").bindings.contains("tool")));
}};

// A Windows-style record must be recognised as the same payload on Linux;
// otherwise the exact case this exists for -- separators from another
// platform -- falls through to the refusal.
Suite XvmRegistrationOwnershipTest__DetachesLegacyMemberRecordedWithForeignSeparators{"XvmRegistrationOwnershipTest.DetachesLegacyMemberRecordedWithForeignSeparators", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    db.at("tool").versions.at("repo:tool-1.0.0").path =
        "\\pkg\\provider\\1.0.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());
    std::vector<xlings::xvm::DetachedLegacyMember> detached;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch, &detached);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(detached.size(), 1u)));
    expect(eq(detached[0].target, "tool"));
}};

// Evidence, not resemblance: a member whose payload is somewhere else is not
// this package's leftover, so the batch is still refused whole.
Suite XvmRegistrationOwnershipTest__RejectsIncompleteLegacyComponentFromAnotherPayload{"XvmRegistrationOwnershipTest.RejectsIncompleteLegacyComponentFromAnotherPayload", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    db.at("tool").versions.at("repo:tool-1.0.0").path = "/pkg/elsewhere/1.0.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());
    const auto dbBefore = xlings::xvm::versions_to_json(db);

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteLegacyComponent,
        "/nodes/0", "tool", "repo:tool-1.0.0");
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

// An ACTIVE member is detached too, and stays active.
//
// Requiring the member to be inactive was the first shape of this and it
// vetoed the case the change exists for: on the measured home `cl`, `lib`,
// `link` and `rc` are all active, so the refusal survived intact. Detaching
// does not deregister and does not deactivate -- the shim dispatches exactly
// where it did before. Only the claim of membership in a release that no
// longer registers the name goes away.
Suite XvmRegistrationOwnershipTest__DetachesAnActiveOwnerLessLegacyMemberWithoutDeactivatingIt{"XvmRegistrationOwnershipTest.DetachesAnActiveOwnerLessLegacyMemberWithoutDeactivatingIt", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace{{"tool", "repo:tool-1.0.0"}};
    xlings::xvm::WorkspaceInstalled installed;
    auto batch = complete_legacy_adoption_batch();
    batch.nodes.erase(batch.nodes.begin());
    std::vector<xlings::xvm::DetachedLegacyMember> detached;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch, &detached);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(detached.size(), 1u)));
    expect(eq(detached[0].target, "tool"));
    expect(static_cast<bool>(db.at("tool").versions.contains("repo:tool-1.0.0")));
    expect(fatal(static_cast<bool>(workspace.contains("tool"))));
    expect(eq(workspace.at("tool"), "repo:tool-1.0.0"));
}};

Suite XvmRegistrationOwnershipTest__RejectsIncomingOnlyLegacyEdgeWithoutMutation{"XvmRegistrationOwnershipTest.RejectsIncomingOnlyLegacyEdgeWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    auto& toolInfo = db["tool"];
    toolInfo.type = "program";
    toolInfo.filename = "payload";
    auto& tool = toolInfo.versions["repo:tool"];
    tool.path = "/pkg/provider/1.0.0";

    auto& peerInfo = db["peer"];
    peerInfo.type = "program";
    peerInfo.filename = "peer";
    peerInfo.versions["repo:peer"].path = "/pkg/peer";
    peerInfo.bindings["tool"]["repo:peer"] = "repo:tool";

    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({
            make_registration_node("tool", "repo:tool"),
        }));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/nodes/0", "peer", "repo:peer");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationOwnershipTest__RejectsIncompleteSameOwnerGroupReconfiguration{"XvmRegistrationOwnershipTest.RejectsIncompleteSameOwnerGroupReconfiguration", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef group{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "toolchain",
        .rootTarget = "root",
        .rootVersion = "repo:1.0.0",
    };
    auto& root = db["root"].versions["repo:1.0.0"];
    root.path = "/pkg/provider/1.0.0";
    root.kind = "group";
    root.bindingGroup = group;
    root.bindingMembers = {
        {"root", "repo:1.0.0"},
        {"tool", "repo:tool-1.0.0"},
    };
    root.bindingMembersDeclared = true;
    auto& child = db["tool"].versions["repo:tool-1.0.0"];
    child.path = "/pkg/provider/1.0.0";
    child.kind = "program";
    child.sourceName = "tool-real";
    child.destinationName = "tool";
    child.bindingGroup = group;
    db["root"].bindings["tool"]["repo:1.0.0"] =
        "repo:tool-1.0.0";
    db["tool"].bindings["root"]["repo:tool-1.0.0"] =
        "repo:1.0.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    auto replacement =
        make_registration_node("root", "repo:1.0.0", "group");
    replacement.sourceName.clear();
    replacement.destinationName.clear();

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({replacement}));

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::IncompleteOwnedGroup,
        "/nodes/0", "tool", "repo:tool-1.0.0");
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

Suite XvmRegistrationReconfigureTest__ReplacesCurrentExactEdgesAndPreservesAnotherVersion{"XvmRegistrationReconfigureTest.ReplacesCurrentExactEdgesAndPreservesAnotherVersion", [] {
    xlings::xvm::VersionDB db;
    const xlings::xvm::BindingGroupRef currentGroup{
        .provider = "repo:provider",
        .providerVersion = "1.0.0",
        .group = "toolchain",
        .rootTarget = "root",
        .rootVersion = "repo:1.0.0",
    };
    auto& currentRoot = db["root"].versions["repo:1.0.0"];
    currentRoot.path = "/pkg/provider/1.0.0";
    currentRoot.kind = "group";
    currentRoot.bindingGroup = currentGroup;
    currentRoot.bindingMembers = {
        {"root", "repo:1.0.0"},
        {"tool", "repo:tool-1.0.0"},
    };
    currentRoot.bindingMembersDeclared = true;
    auto& currentTool = db["tool"].versions["repo:tool-1.0.0"];
    currentTool.path = "/pkg/provider/1.0.0";
    currentTool.kind = "program";
    currentTool.sourceName = "tool-real";
    currentTool.destinationName = "tool";
    currentTool.bindingGroup = currentGroup;
    db["root"].bindings["tool"]["repo:1.0.0"] =
        "repo:tool-1.0.0";
    db["tool"].bindings["root"]["repo:tool-1.0.0"] =
        "repo:1.0.0";

    auto& stale = db["stale"].versions["repo:stale-1.0.0"];
    stale.path = "/pkg/stale";
    stale.kind = "program";
    stale.sourceName = "stale";
    stale.destinationName = "stale";
    db["root"].bindings["stale"]["repo:1.0.0"] =
        "repo:stale-1.0.0";
    db["stale"].bindings["root"]["repo:stale-1.0.0"] =
        "repo:1.0.0";

    const xlings::xvm::BindingGroupRef oldGroup{
        .provider = "repo:provider",
        .providerVersion = "0.9.0",
        .group = "toolchain",
        .rootTarget = "root",
        .rootVersion = "repo:0.9.0",
    };
    auto& oldRoot = db["root"].versions["repo:0.9.0"];
    oldRoot.path = "/pkg/provider/0.9.0";
    oldRoot.kind = "group";
    oldRoot.bindingGroup = oldGroup;
    oldRoot.bindingMembers = {
        {"root", "repo:0.9.0"},
        {"tool", "repo:tool-0.9.0"},
    };
    oldRoot.bindingMembersDeclared = true;
    auto& oldTool = db["tool"].versions["repo:tool-0.9.0"];
    oldTool.path = "/pkg/provider/0.9.0";
    oldTool.kind = "program";
    oldTool.sourceName = "tool-old";
    oldTool.destinationName = "tool";
    oldTool.alias = {"--old"};
    oldTool.envs = {{"OLD", "1"}};
    oldTool.bindingGroup = oldGroup;
    db["root"].bindings["tool"]["repo:0.9.0"] =
        "repo:tool-0.9.0";
    db["tool"].bindings["root"]["repo:tool-0.9.0"] =
        "repo:0.9.0";
    const auto oldRootBefore = xlings::xvm::vdata_to_json(oldRoot);
    const auto oldToolBefore = xlings::xvm::vdata_to_json(oldTool);
    const auto staleBefore = xlings::xvm::vdata_to_json(stale);

    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto tool =
        make_registration_node("tool", "repo:tool-1.0.0");
    tool.sourceName = "tool-real";
    tool.destinationName = "tool";
    tool.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({tool, root}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.at("root").bindings.contains("stale")));
    expect(!static_cast<bool>(db.at("stale").bindings.contains("root")));
    expect(eq(xlings::xvm::vdata_to_json(
            db.at("root").versions.at("repo:0.9.0")), oldRootBefore));
    expect(eq(xlings::xvm::vdata_to_json(
            db.at("tool").versions.at("repo:tool-0.9.0")), oldToolBefore));
    expect(eq(xlings::xvm::vdata_to_json(
            db.at("stale").versions.at("repo:stale-1.0.0")), staleBefore));
    expect(eq(db.at("root")
            .bindings.at("tool").at("repo:0.9.0"), "repo:tool-0.9.0"));
    expect(eq(db.at("tool")
            .bindings.at("root").at("repo:tool-0.9.0"), "repo:0.9.0"));
}};

Suite XvmRegistrationTest__KeepsProviderReleaseGroupsIndependent{"XvmRegistrationTest.KeepsProviderReleaseGroupsIndependent", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto toolA = make_registration_node("tool", "repo:tool-a");
    toolA.sourceName = "tool-a";
    toolA.binding =
        make_registration_binding("root-a", "repo:a", "group-a");
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolB = make_registration_node("tool", "repo:tool-b");
    toolB.sourceName = "tool-b";
    toolB.binding =
        make_registration_binding("root-b", "repo:b", "group-b");
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({toolB, rootA, toolA, rootB}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    auto selectedA =
        xlings::xvm::resolve_binding_selection(db, "root-a", "repo:a");
    auto selectedB =
        xlings::xvm::resolve_binding_selection(db, "root-b", "repo:b");
    expect(fatal(static_cast<bool>(selectedA.has_value()))) << selectedA.error().message;
    expect(fatal(static_cast<bool>(selectedB.has_value()))) << selectedB.error().message;
    expect(eq(selectedA->members, (std::map<std::string, std::string>{
            {"root-a", "repo:a"},
            {"tool", "repo:tool-a"},
        })));
    expect(eq(selectedB->members, (std::map<std::string, std::string>{
            {"root-b", "repo:b"},
            {"tool", "repo:tool-b"},
        })));
}};

Suite XvmRegistrationTest__SameTargetIndependentGroupsIgnoreBatchNodeOrder{"XvmRegistrationTest.SameTargetIndependentGroupsIgnoreBatchNodeOrder", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto toolA =
        make_registration_node("tool", "repo:tool-a", "program");
    toolA.sourceName = "tool-a";
    toolA.destinationName = "tool";
    toolA.binding =
        make_registration_binding("root-a", "repo:a", "group-a");
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolB = make_registration_node("tool", "repo:tool-b", "lib");
    toolB.sourceName = "libtool-b.so.1";
    toolB.destinationName = "libtool.so.1";
    toolB.binding =
        make_registration_binding("root-b", "repo:b", "group-b");

    xlings::xvm::VersionDB forwardDb;
    xlings::xvm::Workspace forwardWorkspace;
    xlings::xvm::WorkspaceInstalled forwardInstalled;
    auto forward = xlings::xvm::apply_registration_batch(
        forwardDb, forwardWorkspace, forwardInstalled,
        make_registration_batch({rootA, toolA, rootB, toolB}));
    expect(fatal(static_cast<bool>(forward.has_value()))) << forward.error().message;

    xlings::xvm::VersionDB reverseDb;
    xlings::xvm::Workspace reverseWorkspace;
    xlings::xvm::WorkspaceInstalled reverseInstalled;
    auto reverse = xlings::xvm::apply_registration_batch(
        reverseDb, reverseWorkspace, reverseInstalled,
        make_registration_batch({toolB, rootB, toolA, rootA}));
    expect(fatal(static_cast<bool>(reverse.has_value()))) << reverse.error().message;

    expect(eq(xlings::xvm::versions_to_json(forwardDb), xlings::xvm::versions_to_json(reverseDb)));
    expect(eq(forwardWorkspace, reverseWorkspace));
    expect(eq(forwardInstalled, reverseInstalled));
}};

Suite XvmRegistrationHeaderTest__RoutesExplicitHeaderToNamedGroupRoot{"XvmRegistrationHeaderTest.RoutesExplicitHeaderToNamedGroupRoot", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto toolA = make_registration_node("tool-a", "repo:a");
    toolA.binding =
        make_registration_binding("root-a", "repo:a", "group-a");
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolB = make_registration_node("tool-b", "repo:b");
    toolB.binding =
        make_registration_binding("root-b", "repo:b", "group-b");
    auto batch =
        make_registration_batch({rootA, toolA, rootB, toolB});
    batch.headers = {
        {
            .sourceDir = "include/compiler",
            .destinationPrefix = "compiler",
            .group = "group-b",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(static_cast<bool>(db.at("root-a").versions.at("repo:a").bindingHeaders.empty()));
    const auto& routed =
        db.at("root-b").versions.at("repo:b").bindingHeaders;
    expect(fatal(eq(routed.size(), 1u)));
    expect(eq(routed[0].sourceDir, "include/compiler"));
    expect(eq(routed[0].destinationPrefix, "compiler"));
}};

Suite XvmRegistrationHeaderTest__AcceptsUngroupedHeaderForSingleGroup{"XvmRegistrationHeaderTest.AcceptsUngroupedHeaderForSingleGroup", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& data =
        db.at("root").versions.at("repo:1.0.0");
    expect(fatal(eq(data.bindingHeaders.size(), 1u)));
    expect(eq(data.bindingHeaders[0].sourceDir, "include"));
    expect(static_cast<bool>(data.bindingHeaders[0].destinationPrefix.empty()));
    expect(static_cast<bool>(data.bindingHeadersDeclared));
}};

// A recipe that registers several independent targets and then declares
// headers is ordinary — a package exposing both a program and a library, for
// instance. Every ungrouped node becomes its own singleton group, so the
// "exactly one candidate group" rule alone rejects those recipes outright.
// The package's own target breaks the tie: headers shipped by package `p`
// belong with `p`.
// Installing a release must not split the workspace across two of them.
// The activation decision has to be made once per release: if any member is
// already active, install leaves the whole release alone; a member that is
// new in this release must not be activated on its own.
Suite XvmRegistrationTest__InstallDoesNotSplitTheWorkspaceAcrossReleases{"XvmRegistrationTest.InstallDoesNotSplitTheWorkspaceAcrossReleases", [] {
    auto oldGcc = make_registration_node("gcc", "15.1.0");
    auto oldCxx = make_registration_node("g++", "15.1.0");
    oldCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "15.1.0"};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, make_registration_batch({oldGcc, oldCxx}));
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));
    expect(fatal(eq(workspace.at("g++"), "15.1.0")));

    // The next release adds a member the previous one did not have.
    auto newGcc = make_registration_node("gcc", "16.1.0");
    auto newCxx = make_registration_node("g++", "16.1.0");
    newCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto newAr = make_registration_node("gcc-ar", "16.1.0");
    newAr.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto batch = make_registration_batch({newGcc, newCxx, newAr});
    batch.providerVersion = "16.1.0";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    // Install without an explicit use must not change what is active.
    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"));
    expect(!static_cast<bool>(workspace.contains("gcc-ar")))
        << "a member new in 16.1.0 was activated while the rest stayed on "
           "15.1.0 — the workspace now spans two releases";
}};

// The precondition installer.cppm's ProgramShim guard is built on, pinned
// here so a future change to `activateGroup` cannot quietly turn that guard
// into dead code.
//
// A release that publishes an alternate flavor of an already-active name
// anchors it on a root of its own -- `xim-musl-gnu-gcc` for musl-gcc's
// gcc-flavor group. Nothing contests that root, but it is a member of the
// group that lost the activation vote, so it is registered as installed and
// never activated. Writing a shim for it was issue #452: the file can only
// print "no active version", `self doctor` called it an orphan, and `--fix`
// deleted a file the next install put straight back.
Suite XvmRegistrationTest__AnUncontestedRootStillLosesWithItsGroup{"XvmRegistrationTest.AnUncontestedRootStillLosesWithItsGroup", [] {
    auto glibcGcc = make_registration_node("gcc", "15.1.0");
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, make_registration_batch({glibcGcc}));
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));

    // The flavor release: a virtual root plus the same `gcc` name at a
    // suffixed version.
    auto root = make_registration_node("xim-musl-gnu-gcc", "15.1.0-musl");
    auto flavorGcc = make_registration_node("gcc", "15.1.0-musl");
    flavorGcc.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "xim-musl-gnu-gcc", .rootVersion = "15.1.0-musl"};
    auto batch = make_registration_batch({root, flavorGcc});
    batch.providerVersion = "15.1.0-musl";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"))
        << "the flavor took a name the glibc release still owns";
    expect(!static_cast<bool>(workspace.contains("xim-musl-gnu-gcc")))
        << "the root was activated on its own, splitting the release";
    const auto& rootVersions = installed.at("xim-musl-gnu-gcc");
    expect(eq(rootVersions.size(), 1u));
    expect(eq(rootVersions.front(), "15.1.0-musl"))
        << "the root must still be registered — it is what the members bind to";
    expect(static_cast<bool>(xlings::xvm::is_binding_root(
        db, "xim-musl-gnu-gcc", "15.1.0-musl")));
}};

// The measured break: `codex` reporting
// `/usr/bin/env: 'node': No such file or directory` on a home where node was
// installed, its payload intact, and its shim never written.
//
// node's release registers `node`, `npm` and `npx`. A separately installed
// npm package held `npm`. The activation vote was "is ANY member name already
// active", so one contested name suppressed the whole release and `node` --
// which nothing else on the machine provides -- came out installed and
// unreachable. Nothing reported it: `xlings list` showed the package as
// installed, and `self doctor` had no check that looked at the selection.
Suite XvmRegistrationTest__AForeignProvidersClaimDoesNotVetoItsSiblings{"XvmRegistrationTest.AForeignProvidersClaimDoesNotVetoItsSiblings", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    // A standalone npm package takes the `npm` name first.
    auto standaloneNpm = make_registration_node("npm", "11.2.0");
    auto npmBatch = make_registration_batch({standaloneNpm});
    npmBatch.provider = "xim:npm";
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, npmBatch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("npm"), "11.2.0")));

    // Then the node release arrives, which also registers `npm`.
    auto nodeRoot = make_registration_node("node", "24.15.0");
    auto nodeNpm = make_registration_node("npm", "node-24.15.0");
    nodeNpm.binding = make_registration_binding("node", "24.15.0", "node");
    auto nodeNpx = make_registration_node("npx", "node-24.15.0");
    nodeNpx.binding = make_registration_binding("node", "24.15.0", "node");
    auto nodeBatch = make_registration_batch({nodeRoot, nodeNpm, nodeNpx});
    nodeBatch.provider = "xim:node";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, nodeBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("npm"), "11.2.0"))
        << "installing node took a name another provider owns";
    expect(fatal(static_cast<bool>(workspace.contains("node"))))
        << "node is installed and unreachable: no active version, so no shim";
    expect(eq(workspace.at("node"), "24.15.0"));
    expect(fatal(static_cast<bool>(workspace.contains("npx"))))
        << "npx is uncontested too and lost the same vote";
    expect(eq(workspace.at("npx"), "node-24.15.0"));
}};

// The other side of the same rule. A contest with the SAME provider is an
// older release of this very package, and moving some names to the new one
// while the rest stay behind is the split the binding-group model exists to
// prevent. Choosing between two releases of one package is `use`, not
// install.
Suite XvmRegistrationTest__TheSameProvidersOlderReleaseStillVetoesTheGroup{"XvmRegistrationTest.TheSameProvidersOlderReleaseStillVetoesTheGroup", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto oldGcc = make_registration_node("gcc", "15.1.0");
    auto oldCxx = make_registration_node("g++", "15.1.0");
    oldCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "15.1.0"};
    auto firstBatch = make_registration_batch({oldGcc, oldCxx});
    firstBatch.provider = "xim:gcc";
    firstBatch.providerVersion = "15.1.0";
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, firstBatch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));

    // 16.1.0 from the same provider, and it adds a name 15.1.0 did not have.
    auto newGcc = make_registration_node("gcc", "16.1.0");
    auto newCxx = make_registration_node("g++", "16.1.0");
    newCxx.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto newAr = make_registration_node("gcc-ar", "16.1.0");
    newAr.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "gcc", .rootVersion = "16.1.0"};
    auto secondBatch = make_registration_batch({newGcc, newCxx, newAr});
    secondBatch.provider = "xim:gcc";
    secondBatch.providerVersion = "16.1.0";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, secondBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"));
    expect(!static_cast<bool>(workspace.contains("gcc-ar")))
        << "an uncontested NEW member of a same-provider release was "
           "activated on its own — the workspace now spans two releases";
}};

// #452 must not come back through the new door.
//
// A flavor release anchors itself on a virtual root: a `group` entry with no
// command behind it. When the contest is cross-provider the veto no longer
// fires, so the only thing standing between this group and activation is the
// kind check -- and activating the root would write a shim that can only
// print "no active version", which `--fix` then deletes and the next install
// recreates.
Suite XvmRegistrationTest__AGroupWhoseOnlyFreeMemberIsAnAnchorStaysInactive{"XvmRegistrationTest.AGroupWhoseOnlyFreeMemberIsAnAnchorStaysInactive", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto glibcGcc = make_registration_node("gcc", "15.1.0");
    auto glibcBatch = make_registration_batch({glibcGcc});
    glibcBatch.provider = "xim:gcc";
    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, glibcBatch);
    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(fatal(eq(workspace.at("gcc"), "15.1.0")));

    // musl-gcc: a DIFFERENT provider, so `gcc` does not veto. Its only other
    // member is the anchor.
    auto root = make_registration_node("xim-musl-gnu-gcc", "15.1.0-musl",
                                       "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto flavorGcc = make_registration_node("gcc", "15.1.0-musl");
    flavorGcc.binding = make_registration_binding(
        "xim-musl-gnu-gcc", "15.1.0-musl", "gcc-flavor");
    auto flavorBatch = make_registration_batch({root, flavorGcc});
    flavorBatch.provider = "xim:musl-gcc";

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, flavorBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"))
        << "the flavor took a name the glibc release still owns";
    expect(!static_cast<bool>(workspace.contains("xim-musl-gnu-gcc")))
        << "a virtual anchor was activated on its own — issue #452, whose "
           "shim can only ever print \"no active version\"";
}};

// `install --use` says the user typed the switch. Taking a contested name is
// then not a surprise, it is the request.
Suite XvmRegistrationTest__UseAfterInstallStillTakesAContestedName{"XvmRegistrationTest.UseAfterInstallStillTakesAContestedName", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto standaloneNpm = make_registration_node("npm", "11.2.0");
    auto npmBatch = make_registration_batch({standaloneNpm});
    npmBatch.provider = "xim:npm";
    expect(fatal(static_cast<bool>(xlings::xvm::apply_registration_batch(
        db, workspace, installed, npmBatch).has_value())));

    auto nodeRoot = make_registration_node("node", "24.15.0");
    auto nodeNpm = make_registration_node("npm", "node-24.15.0");
    nodeNpm.binding = make_registration_binding("node", "24.15.0", "node");
    auto nodeBatch = make_registration_batch({nodeRoot, nodeNpm});
    nodeBatch.provider = "xim:node";
    nodeBatch.useAfterInstall = true;

    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, nodeBatch);
    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;

    expect(eq(workspace.at("npm"), "node-24.15.0"))
        << "--use was ignored for a contested name";
    expect(eq(workspace.at("node"), "24.15.0"));
}};

Suite XvmRegistrationHeaderTest__UngroupedHeaderFallsBackToThePrimaryTarget{"XvmRegistrationHeaderTest.UngroupedHeaderFallsBackToThePrimaryTarget", [] {
    auto program = make_registration_node("openssl", "repo:3.1.5");
    auto library = make_registration_node("libssl", "repo:3.1.5");
    library.kind = "lib";
    auto batch = make_registration_batch({program, library});
    batch.primaryTarget = "openssl";
    batch.headers = {{.sourceDir = "include"}};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& owner = db.at("openssl").versions.at("repo:3.1.5");
    expect(fatal(eq(owner.bindingHeaders.size(), 1u)));
    expect(eq(owner.bindingHeaders[0].sourceDir, "include"));
    expect(static_cast<bool>(db.at("libssl").versions.at("repo:3.1.5").bindingHeaders.empty()))
        << "headers leaked onto a group that does not own them";
}};

// The tie-break is the package's own target, not "pick the first group".
// When the package registers nothing under its own name there is genuinely
// no owner to infer, and guessing would attach headers to an arbitrary group.
Suite XvmRegistrationHeaderTest__UngroupedHeaderStaysAmbiguousWhenPrimaryTargetIsNotRegistered{"XvmRegistrationHeaderTest.UngroupedHeaderStaysAmbiguousWhenPrimaryTargetIsNotRegistered", [] {
    auto first = make_registration_node("first", "repo:first");
    auto second = make_registration_node("second", "repo:second");
    auto batch = make_registration_batch({first, second});
    batch.primaryTarget = "not-registered";
    batch.headers = {{.sourceDir = "include"}};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous,
        "/headers/0/group", "not-registered");
    expect(ne(result.error().message.find("primaryTarget"), std::string::npos))
        << "the error must say how to resolve it, got: " << result.error().message;
}};

// The same target bound into two different groups: naming it no longer
// identifies one owner, so the header is still ambiguous. (Registering one
// target at two versions *without* bindings is rejected earlier as a
// GroupConflict, so two roots are what actually reaches this branch.)
Suite XvmRegistrationHeaderTest__UngroupedHeaderStaysAmbiguousWhenPrimaryTargetSpansGroups{"XvmRegistrationHeaderTest.UngroupedHeaderStaysAmbiguousWhenPrimaryTargetSpansGroups", [] {
    auto rootA = make_registration_node("root-a", "repo:a", "group");
    rootA.sourceName.clear();
    rootA.destinationName.clear();
    auto rootB = make_registration_node("root-b", "repo:b", "group");
    rootB.sourceName.clear();
    rootB.destinationName.clear();
    auto toolA = make_registration_node("tool", "repo:1.0.0");
    toolA.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "root-a", .rootVersion = "repo:a"};
    auto toolB = make_registration_node("tool", "repo:2.0.0");
    toolB.binding = xlings::xvm::RegistrationBinding{
        .rootTarget = "root-b", .rootVersion = "repo:b"};
    auto batch = make_registration_batch({rootA, rootB, toolA, toolB});
    batch.primaryTarget = "tool";
    batch.headers = {{.sourceDir = "include"}};
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous,
        "/headers/0/group", "tool");
    expect(ne(result.error().message.find("spans"), std::string::npos))
        << result.error().message;
}};

Suite XvmRegistrationHeaderErrorTest__RejectsAmbiguousUngroupedHeaderWithoutMutation{"XvmRegistrationHeaderErrorTest.RejectsAmbiguousUngroupedHeaderWithoutMutation", [] {
    auto first = make_registration_node("first", "repo:first");
    auto second = make_registration_node("second", "repo:second");
    auto batch = make_registration_batch({first, second});
    batch.headers = {
        {
            .sourceDir = "include",
        },
    };
    xlings::xvm::VersionDB db;
    db["sentinel"].versions["0"].path = "/sentinel";
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{{"sentinel", {"0"}}};
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous,
        "/headers/0/group");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmRegistrationHeaderErrorTest__RejectsMissingExplicitHeaderGroupWithoutMutation{"XvmRegistrationHeaderErrorTest.RejectsMissingExplicitHeaderGroupWithoutMutation", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "include",
            .group = "missing-group",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::HeaderGroupNotFound,
        "/headers/0/group", "missing-group");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

Suite XvmRegistrationHeaderErrorTest__RejectsEmptyHeaderSourceWithoutMutation{"XvmRegistrationHeaderErrorTest.RejectsEmptyHeaderSourceWithoutMutation", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result, xlings::xvm::RegistrationErrorKind::InvalidHeader,
        "/headers/0/sourceDir");
    expect(static_cast<bool>(db.empty()));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

Suite XvmRegistrationHeaderTest__HeaderNeverCreatesTargetOrVersion{"XvmRegistrationHeaderTest.HeaderNeverCreatesTargetOrVersion", [] {
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName.clear();
    root.destinationName.clear();
    auto batch = make_registration_batch({root});
    batch.headers = {
        {
            .sourceDir = "phantom-header-target",
            .destinationPrefix = "sdk",
        },
    };
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(eq(db.size(), 1u));
    expect(!static_cast<bool>(db.contains("phantom-header-target")));
    expect(eq(db.at("root")
            .versions.at("repo:1.0.0")
            .bindingHeaders.size(), 1u));
}};

Suite XvmRegistrationStateTest__RegistersEveryMemberOnceAndHonorsActivationPolicy{"XvmRegistrationStateTest.RegistersEveryMemberOnceAndHonorsActivationPolicy", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace{
        {"root", "repo:0.9.0"},
        {"tool", "repo:tool-0.9.0"},
        {"runtime", "repo:runtime-0.9.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"root", {"repo:0.9.0"}},
        {
            "tool",
            {
                "repo:tool-0.9.0",
                "repo:tool-1.0.0",
                "repo:tool-1.0.0",
            },
        },
        {"runtime", {"repo:runtime-0.9.0"}},
    };
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName = "must-not-be-a-shim";
    root.destinationName = "must-not-be-a-shim";
    auto tool =
        make_registration_node("tool", "repo:tool-1.0.0");
    tool.sourceName = "tool-real";
    tool.destinationName = "tool";
    tool.binding = make_registration_binding(
        "root", "repo:1.0.0", "toolchain");
    auto runtime = make_registration_node(
        "runtime", "repo:runtime-1.0.0", "lib");
    runtime.sourceName = "libruntime.so.1.0";
    runtime.destinationName = "libruntime.so.1";
    runtime.binding = tool.binding;
    auto batch = make_registration_batch({runtime, root, tool});

    auto first = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(first.has_value()))) << first.error().message;
    expect(eq(first->size(), 3u));
    expect(eq(workspace.at("root"), "repo:0.9.0"));
    expect(eq(workspace.at("tool"), "repo:tool-0.9.0"));
    expect(eq(workspace.at("runtime"), "repo:runtime-0.9.0"));
    expect(eq(std::ranges::count(
            installed.at("root"), "repo:1.0.0"), 1));
    expect(eq(std::ranges::count(
            installed.at("tool"), "repo:tool-1.0.0"), 1));
    expect(eq(std::ranges::count(
            installed.at("runtime"), "repo:runtime-1.0.0"), 1));

    batch.useAfterInstall = true;
    auto second = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect(fatal(static_cast<bool>(second.has_value()))) << second.error().message;
    expect(eq(workspace.at("root"), "repo:1.0.0"));
    expect(eq(workspace.at("tool"), "repo:tool-1.0.0"));
    expect(eq(workspace.at("runtime"), "repo:runtime-1.0.0"));
    expect(eq(std::ranges::count(
            installed.at("tool"), "repo:tool-1.0.0"), 1));
}};

Suite XvmRegistrationStateTest__VirtualGroupRetainsEmptyPayloadAndNoSelfEdge{"XvmRegistrationStateTest.VirtualGroupRetainsEmptyPayloadAndNoSelfEdge", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto root = make_registration_node("root", "repo:1.0.0", "group");
    root.sourceName = "bogus-executable";
    root.destinationName = "bogus-shim";

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed,
        make_registration_batch({root}));

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& data =
        db.at("root").versions.at("repo:1.0.0");
    expect(eq(data.kind, "group"));
    expect(static_cast<bool>(data.sourceName.empty()));
    expect(static_cast<bool>(data.destinationName.empty()));
    expect(!static_cast<bool>(db.at("root").bindings.contains("root")));
    expect(eq(workspace.at("root"), "repo:1.0.0"));
    expect(eq(installed.at("root"), (std::vector<std::string>{"repo:1.0.0"})));
}};

Suite XvmRegistrationStateTest__FinalComponentValidationFailurePreservesEveryStateObject{"XvmRegistrationStateTest.FinalComponentValidationFailurePreservesEveryStateObject", [] {
    xlings::xvm::VersionDB db;
    db["sentinel"].versions["0"].path = "/sentinel";
    const auto staleGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "stale-group",
        "future-root", "repo:root");
    add_provider_group_member(
        db, "stale-member", "repo:stale-member", staleGroup,
        "program", "stale-member", "stale-member");
    xlings::xvm::Workspace workspace{
        {"future-root", "repo:previous"},
        {"sentinel", "0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"future-root", {"repo:previous"}},
        {"sentinel", {"0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto root =
        make_registration_node("future-root", "repo:root", "group");
    auto freshMember =
        make_registration_node("fresh-member", "repo:fresh-member");
    freshMember.binding = make_registration_binding(
        "future-root", "repo:root", "replacement-group");
    auto batch = make_registration_batch({root, freshMember});
    batch.useAfterInstall = true;

    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, batch);

    expect_registration_error(
        result,
        xlings::xvm::RegistrationErrorKind::BindingValidationFailed,
        "/bindingGroups/stale-group", "future-root", "repo:root");
    expect_registration_state_unchanged(
        db, workspace, installed,
        dbBefore, workspaceBefore, installedBefore);
}};

Suite XvmBindingSelectionTest__ProviderGroupResolvesRootAndLeafExactly{"XvmBindingSelectionTest.ProviderGroupResolvesRootAndLeafExactly", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "xim-gnu-gcc",
        "xim-gnu-gcc", "xim:15.1.0");
    const std::map<std::string, std::string> expected{
        {"g++", "xim:15.1.0"},
        {"gcc", "xim:15.1.0"},
        {"gcc-ar", "xim:gcc-15.1.0"},
        {"libstdc++.so.6", "xim:gcc-15.1.0"},
        {"xim-gnu-gcc", "xim:15.1.0"},
    };

    auto& root = add_provider_group_member(
        db, "xim-gnu-gcc", "xim:15.1.0", group, "group");
    root.bindingMembers = expected;
    root.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };
    add_provider_group_member(
        db, "gcc", "xim:15.1.0", group, "program", "gcc-15", "gcc");
    add_provider_group_member(
        db, "g++", "xim:15.1.0", group, "program", "g++-15", "g++");
    add_provider_group_member(
        db, "gcc-ar", "xim:gcc-15.1.0", group,
        "program", "gcc-ar-15", "gcc-ar");
    add_provider_group_member(
        db, "libstdc++.so.6", "xim:gcc-15.1.0", group,
        "lib", "libstdc++.so.6.0.34", "libstdc++.so.6");

    auto fromLeaf = xlings::xvm::resolve_binding_selection(
        db, "gcc", "xim:15.1.0");
    expect(fatal(static_cast<bool>(fromLeaf.has_value()))) << fromLeaf.error().message;
    expect(eq(fromLeaf->source, xlings::xvm::BindingSource::ProviderGroup));
    expect(eq(fromLeaf->members, expected));

    auto fromRoot = xlings::xvm::resolve_binding_selection(
        db, "xim-gnu-gcc", "xim:15.1.0");
    expect(fatal(static_cast<bool>(fromRoot.has_value()))) << fromRoot.error().message;
    expect(eq(fromRoot->source, xlings::xvm::BindingSource::ProviderGroup));
    expect(eq(fromRoot->members, expected));
}};

Suite XvmBindingSelectionTest__ProviderScopeSeparatesGroupsForSameTarget{"XvmBindingSelectionTest.ProviderScopeSeparatesGroupsForSameTarget", [] {
    xlings::xvm::VersionDB db;
    db["cc"].type = "program";
    db["cc"].filename = "first-writer-cc";

    const auto groupA = make_binding_group_ref(
        "repo-a:toolchain", "1.0.0", "toolchain-a",
        "repo-a:root", "repo-a:1.0.0");
    auto& rootA = add_provider_group_member(
        db, "repo-a:root", "repo-a:1.0.0", groupA, "group");
    rootA.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
        {"repo-a:root", "repo-a:1.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:1.0.0", groupA,
        "program", "cc-a", "cc");

    const auto groupB = make_binding_group_ref(
        "repo-b:toolchain", "2.0.0", "toolchain-b",
        "repo-b:root", "repo-b:2.0.0");
    auto& rootB = add_provider_group_member(
        db, "repo-b:root", "repo-b:2.0.0", groupB, "group");
    rootB.bindingMembers = {
        {"cc", "repo-b:2.0.0"},
        {"repo-b:root", "repo-b:2.0.0"},
    };
    auto& ccB = add_provider_group_member(
        db, "cc", "repo-b:2.0.0", groupB,
        "lib", "libcc-b.so.2", "libcc.so");

    expect(fatal(eq(ccB.kind, "lib")));
    expect(eq(ccB.sourceName, "libcc-b.so.2"));
    expect(eq(ccB.destinationName, "libcc.so"));

    auto selectedA = xlings::xvm::resolve_binding_selection(
        db, "cc", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(selectedA.has_value()))) << selectedA.error().message;
    expect(eq(selectedA->members, (std::map<std::string, std::string>{
                  {"cc", "repo-a:1.0.0"},
                  {"repo-a:root", "repo-a:1.0.0"},
              })));

    auto selectedB = xlings::xvm::resolve_binding_selection(
        db, "cc", "repo-b:2.0.0");
    expect(fatal(static_cast<bool>(selectedB.has_value()))) << selectedB.error().message;
    expect(eq(selectedB->members, (std::map<std::string, std::string>{
                  {"cc", "repo-b:2.0.0"},
                  {"repo-b:root", "repo-b:2.0.0"},
              })));
}};

Suite XvmBindingSelectionTest__SameProviderVersionSeparatesGroupRootsAndMembers{"XvmBindingSelectionTest.SameProviderVersionSeparatesGroupRootsAndMembers", [] {
    xlings::xvm::VersionDB db;
    const auto groupA = make_binding_group_ref(
        "repo:toolchain", "1.0.0", "c-tools",
        "c-root", "repo:c-root");
    auto& rootA = add_provider_group_member(
        db, "c-root", "repo:c-root", groupA, "group");
    rootA.bindingMembers = {
        {"c-root", "repo:c-root"},
        {"cc", "repo:cc"},
    };
    add_provider_group_member(
        db, "cc", "repo:cc", groupA, "program", "cc", "cc");

    const auto groupB = make_binding_group_ref(
        "repo:toolchain", "1.0.0", "fortran-tools",
        "fortran-root", "repo:fortran-root");
    auto& rootB = add_provider_group_member(
        db, "fortran-root", "repo:fortran-root", groupB, "group");
    rootB.bindingMembers = {
        {"cc", "repo:fc"},
        {"fortran-root", "repo:fortran-root"},
    };
    add_provider_group_member(
        db, "cc", "repo:fc", groupB, "program", "fc", "fc");

    auto selectedA =
        xlings::xvm::resolve_binding_selection(db, "cc", "repo:cc");
    expect(fatal(static_cast<bool>(selectedA.has_value()))) << selectedA.error().message;
    expect(eq(selectedA->members, (std::map<std::string, std::string>{
                  {"c-root", "repo:c-root"},
                  {"cc", "repo:cc"},
              })));

    auto selectedB =
        xlings::xvm::resolve_binding_selection(db, "cc", "repo:fc");
    expect(fatal(static_cast<bool>(selectedB.has_value()))) << selectedB.error().message;
    expect(eq(selectedB->members, (std::map<std::string, std::string>{
                  {"cc", "repo:fc"},
                  {"fortran-root", "repo:fortran-root"},
              })));

    rootA.bindingMembers["cc"] = "repo:fc";
    auto crossGroup =
        xlings::xvm::resolve_binding_selection(db, "c-root", "repo:c-root");
    expect_binding_error(
        crossGroup, xlings::xvm::BindingErrorKind::MemberReferenceMismatch,
        "cc", "repo:fc");
}};

Suite XvmBindingSelectionErrorTest__RejectsBindingMembersWithoutGroup{"XvmBindingSelectionErrorTest.RejectsBindingMembersWithoutGroup", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["tool"].versions["1.0.0"];
    data.kind = "program";
    data.bindingMembers = {
        {"tool", "1.0.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::PartialProviderMetadata,
        "tool", "1.0.0");
}};

Suite XvmBindingSelectionErrorTest__RejectsBindingHeadersWithoutGroup{"XvmBindingSelectionErrorTest.RejectsBindingHeadersWithoutGroup", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["tool"].versions["1.0.0"];
    data.kind = "program";
    data.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::PartialProviderMetadata,
        "tool", "1.0.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsBindingMembersOnNonRoot{"XvmBindingSelectionErrorTest.ProviderGroupRejectsBindingMembersOnNonRoot", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
        {"tool", "1.0.0"},
    };
    auto& member = add_provider_group_member(
        db, "tool", "1.0.0", group, "program");
    member.bindingMembers = {
        {"nested-tool", "1.0.0"},
    };

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "tool", "1.0.0",
        "binding-metadata-on-non-root", "/bindingMembers");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsBindingHeadersOnNonRoot{"XvmBindingSelectionErrorTest.ProviderGroupRejectsBindingHeadersOnNonRoot", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
        {"tool", "1.0.0"},
    };
    auto& member = add_provider_group_member(
        db, "tool", "1.0.0", group, "program");
    member.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
    };

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "tool", "1.0.0",
        "binding-metadata-on-non-root", "/bindingHeaders");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsPersistedEmptyNonRootMetadataFields{"XvmBindingSelectionErrorTest.ProviderGroupRejectsPersistedEmptyNonRootMetadataFields", [] {
    struct Case {
        std::string_view field;
        nlohmann::json emptyValue;
    };
    const std::array<Case, 2> cases{
        Case{"bindingMembers", nlohmann::json::object()},
        Case{"bindingHeaders", nlohmann::json::array()},
    };

    for (const auto& testCase : cases) {
        mcpplibs::mtest::test(std::format("{}", testCase.field)) = [&] {
        nlohmann::json memberJson{
            {"path", "/pkg/1.0.0"},
            {"kind", "program"},
            {"bindingGroup", valid_binding_group_json()},
            {std::string(testCase.field), testCase.emptyValue},
        };
        auto member = xlings::xvm::vdata_from_json(memberJson);
        auto persisted = xlings::xvm::vdata_to_json(member);
        expect(fatal(static_cast<bool>(persisted.contains(testCase.field))));
        member = reload_vdata(member);

        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        db["tool"].versions["1.0.0"] = std::move(member);

        auto result = xlings::xvm::resolve_binding_selection(
            db, "provider-root", "1.0.0");

        expect_binding_metadata_error(
            result, "tool", "1.0.0",
            "binding-metadata-on-non-root",
            "/" + std::string(testCase.field));
    };
    }
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsEmptyRootManifestTargetBeforeLookup{"XvmBindingSelectionErrorTest.ProviderGroupRejectsEmptyRootManifestTargetBeforeLookup", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"", "existing-empty-target-version"},
        {"provider-root", "1.0.0"},
    };
    add_provider_group_member(
        db, "", "existing-empty-target-version", group, "program");

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "provider-root", "1.0.0",
        "binding-member-target-empty", "/bindingMembers/");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsEmptyRootManifestVersionBeforeLookup{"XvmBindingSelectionErrorTest.ProviderGroupRejectsEmptyRootManifestVersionBeforeLookup", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
        {"tool/member~alias", ""},
    };
    add_provider_group_member(
        db, "tool/member~alias", "", group, "program");

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "provider-root", "1.0.0",
        "binding-member-version-empty",
        "/bindingMembers/tool~1member~0alias");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsEmptyRootHeaderSource{"XvmBindingSelectionErrorTest.ProviderGroupRejectsEmptyRootHeaderSource", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider-root", "1.0.0");
    auto& root = add_provider_group_member(
        db, "provider-root", "1.0.0", group, "group");
    root.bindingMembers = {
        {"provider-root", "1.0.0"},
    };
    root.bindingHeaders = {
        {
            .sourceDir = "include",
            .destinationPrefix = "",
        },
        {
            .sourceDir = "",
            .destinationPrefix = "",
        },
    };

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect_binding_metadata_error(
        result, "provider-root", "1.0.0",
        "binding-header-source-dir-empty",
        "/bindingHeaders/1/sourceDir");
}};

Suite XvmBindingSelectionErrorTest__RejectsEveryEmptyStartingGroupIdentityField{"XvmBindingSelectionErrorTest.RejectsEveryEmptyStartingGroupIdentityField", [] {
    for (const auto& testCase : binding_group_identity_fields) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        auto& start = add_provider_group_member(
            db, "tool", "1.0.0", group, "program");
        ((*start.bindingGroup).*testCase.member).clear();

        auto result = xlings::xvm::resolve_binding_selection(
            db, "tool", "1.0.0");

        expect_binding_metadata_error(
            result, "tool", "1.0.0",
            "binding-group-field-invalid", testCase.path);
    };
    }
}};

Suite XvmBindingSelectionErrorTest__RejectsEveryEmptyRootGroupIdentityField{"XvmBindingSelectionErrorTest.RejectsEveryEmptyRootGroupIdentityField", [] {
    for (const auto& testCase : binding_group_identity_fields) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        ((*root.bindingGroup).*testCase.member).clear();
        add_provider_group_member(
            db, "tool", "1.0.0", group, "program");

        auto result = xlings::xvm::resolve_binding_selection(
            db, "tool", "1.0.0");

        expect_binding_metadata_error(
            result, "provider-root", "1.0.0",
            "binding-group-field-invalid", testCase.path);
    };
    }
}};

Suite XvmBindingSelectionErrorTest__RejectsEveryEmptyMemberGroupIdentityField{"XvmBindingSelectionErrorTest.RejectsEveryEmptyMemberGroupIdentityField", [] {
    for (const auto& testCase : binding_group_identity_fields) {
        mcpplibs::mtest::test(std::format("{}", testCase.path)) = [&] {
        xlings::xvm::VersionDB db;
        const auto group = make_binding_group_ref(
            "repo:provider", "1.0.0", "provider-group",
            "provider-root", "1.0.0");
        auto& root = add_provider_group_member(
            db, "provider-root", "1.0.0", group, "group");
        root.bindingMembers = {
            {"provider-root", "1.0.0"},
            {"tool", "1.0.0"},
        };
        auto& member = add_provider_group_member(
            db, "tool", "1.0.0", group, "program");
        ((*member.bindingGroup).*testCase.member).clear();

        auto result = xlings::xvm::resolve_binding_selection(
            db, "provider-root", "1.0.0");

        expect_binding_metadata_error(
            result, "tool", "1.0.0",
            "binding-group-field-invalid", testCase.path);
    };
    }
}};

Suite XvmBindingSelectionErrorTest__LegacyRejectsProviderAwareNodeReachedByTraversal{"XvmBindingSelectionErrorTest.LegacyRejectsProviderAwareNodeReachedByTraversal", [] {
    xlings::xvm::VersionDB db;
    db["legacy"].type = "program";
    db["legacy"].versions["1.0.0"].path = "/legacy";
    db["provider"].type = "program";
    auto& provider = db["provider"].versions["1.0.0"];
    provider.path = "/provider";
    provider.bindingGroup = make_binding_group_ref(
        "repo:provider", "1.0.0", "provider-group",
        "provider", "1.0.0");
    db["legacy"].bindings["provider"]["1.0.0"] = "1.0.0";
    db["provider"].bindings["legacy"]["1.0.0"] = "1.0.0";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "legacy", "1.0.0");

    expect_binding_error(
        result,
        xlings::xvm::BindingErrorKind::ProviderMetadataInLegacyGraph,
        "provider", "1.0.0");
}};

Suite XvmBindingSelectionTest__QueryContextReusesLegacyIncomingIndex{"XvmBindingSelectionTest.QueryContextReusesLegacyIncomingIndex", [] {
    xlings::xvm::VersionDB db;
    constexpr std::size_t kComponentCount = 100;
    for (std::size_t index = 0; index < kComponentCount; ++index) {
        const auto suffix = std::format("{:03}", index);
        const auto member = "member-" + suffix;
        const auto owner = "owner-" + suffix;
        db[member].type = "program";
        db[member].versions["1.0.0"].kind = "program";
        db[owner].type = "program";
        db[owner].versions["1.0.0"].kind = "program";
        db[member].bindings[owner]["1.0.0"] = "1.0.0";
        db[owner].bindings[member]["1.0.0"] = "1.0.0";
    }
    xlings::xvm::BindingSelectionResolver resolver{db};

    const auto first = resolver.resolve("member-000", "1.0.0");
    const auto last = resolver.resolve("member-099", "1.0.0");

    expect(fatal(static_cast<bool>(first.has_value())));
    expect(fatal(static_cast<bool>(last.has_value())));
    expect(eq(resolver.legacy_incoming_index_builds(), 1u));
}};

Suite XvmBindingSelectionErrorTest__ProviderResolutionRejectsPersistedIntegrityIssue{"XvmBindingSelectionErrorTest.ProviderResolutionRejectsPersistedIntegrityIssue", [] {
    auto corruptRoot = nlohmann::json::parse(R"({
        "path": "/provider",
        "kind": "group",
        "bindingGroup": {
            "provider": "repo:provider",
            "version": "1.0.0",
            "group": "provider-group",
            "rootTarget": "provider-root",
            "rootVersion": "1.0.0"
        },
        "bindingMembers": {
            "provider-root": "1.0.0",
            "tool": false
        }
    })");
    auto persisted = xlings::xvm::vdata_to_json(
        xlings::xvm::vdata_from_json(corruptRoot));
    xlings::xvm::VersionDB db;
    db["provider-root"].versions["1.0.0"] =
        xlings::xvm::vdata_from_json(persisted);

    auto result = xlings::xvm::resolve_binding_selection(
        db, "provider-root", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue,
        "provider-root", "1.0.0");
    expect(ne(result.error().message.find(
                  "binding-member-version-not-string"), std::string::npos));
    expect(ne(result.error().message.find("/bindingMembers/tool"), std::string::npos));
}};

Suite XvmBindingSelectionErrorTest__LegacyResolutionRejectsPersistedIntegrityIssue{"XvmBindingSelectionErrorTest.LegacyResolutionRejectsPersistedIntegrityIssue", [] {
    auto corruptLegacy = nlohmann::json::parse(R"({
        "path": "/legacy",
        "bindingHeaders": [false]
    })");
    auto persisted = xlings::xvm::vdata_to_json(
        xlings::xvm::vdata_from_json(corruptLegacy));
    xlings::xvm::VersionDB db;
    db["legacy"].type = "program";
    db["legacy"].versions["1.0.0"] =
        xlings::xvm::vdata_from_json(persisted);

    auto result =
        xlings::xvm::resolve_binding_selection(db, "legacy", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::MetadataIntegrityIssue,
        "legacy", "1.0.0");
    expect(ne(result.error().message.find("binding-header-not-object"), std::string::npos));
    expect(ne(result.error().message.find("/bindingHeaders/0"), std::string::npos));
}};

Suite XvmBindingSelectionErrorTest__RejectsMissingStartingTarget{"XvmBindingSelectionErrorTest.RejectsMissingStartingTarget", [] {
    xlings::xvm::VersionDB db;

    auto result =
        xlings::xvm::resolve_binding_selection(db, "missing", "1.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::TargetNotFound,
        "missing", "1.0.0");
}};

Suite XvmBindingSelectionErrorTest__RejectsMissingStartingVersion{"XvmBindingSelectionErrorTest.RejectsMissingStartingVersion", [] {
    xlings::xvm::VersionDB db;
    db["tool"].versions["1.0.0"].path = "/tool";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "2.0.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound,
        "tool", "2.0.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsMissingRootVersion{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMissingRootVersion", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    db["root"].versions["14.2.0"].kind = "group";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound,
        "root", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRequiresRootSelfReference{"XvmBindingSelectionErrorTest.ProviderGroupRequiresRootSelfReference", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingGroup->rootTarget = "not-root";
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::RootReferenceMismatch,
        "root", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRequiresMatchingRootIdentity{"XvmBindingSelectionErrorTest.ProviderGroupRequiresMatchingRootIdentity", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto otherGroup = group;
    otherGroup.provider = "other:gcc";
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", otherGroup, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::GroupIdentityMismatch,
        "root", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRequiresRootInManifest{"XvmBindingSelectionErrorTest.ProviderGroupRequiresRootInManifest", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::RootMissingFromManifest,
        "root", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRequiresStartInManifest{"XvmBindingSelectionErrorTest.ProviderGroupRequiresStartInManifest", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "program", "gcc", "gcc");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::StartMemberMissing,
        "gcc", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsMissingManifestTarget{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMissingManifestTarget", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"missing", "15.1.0"},
        {"root", "15.1.0"},
    };

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::TargetNotFound,
        "missing", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsMissingManifestVersion{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMissingManifestVersion", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };
    add_provider_group_member(
        db, "gcc", "14.2.0", group, "program", "gcc", "gcc");

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound,
        "gcc", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupRejectsMemberBackReference{"XvmBindingSelectionErrorTest.ProviderGroupRejectsMemberBackReference", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };
    auto otherGroup = group;
    otherGroup.group = "other";
    add_provider_group_member(
        db, "gcc", "15.1.0", otherGroup, "program", "gcc", "gcc");

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::MemberReferenceMismatch,
        "gcc", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__ProviderGroupUsesPerVersionKind{"XvmBindingSelectionErrorTest.ProviderGroupUsesPerVersionKind", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "xim:gcc", "15.1.0", "gcc", "root", "15.1.0");
    auto& root =
        add_provider_group_member(db, "root", "15.1.0", group, "group");
    root.bindingMembers = {
        {"gcc", "15.1.0"},
        {"root", "15.1.0"},
    };
    add_provider_group_member(
        db, "gcc", "15.1.0", group, "archive", "gcc", "gcc");
    db["gcc"].type = "program";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "root", "15.1.0");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::UnsupportedKind,
        "gcc", "15.1.0");
}};

Suite XvmBindingSelectionErrorTest__LegacyRejectsMissingDestinationVersion{"XvmBindingSelectionErrorTest.LegacyRejectsMissingDestinationVersion", [] {
    xlings::xvm::VersionDB db;
    db["a"].type = "program";
    db["a"].versions["1"].path = "/a";
    db["b"].type = "program";
    db["b"].versions["1"].path = "/b";
    db["a"].bindings["b"]["1"] = "2";
    db["b"].bindings["a"]["2"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound, "b", "2");
}};

Suite XvmBindingSelectionErrorTest__LegacyRejectsAsymmetricEdge{"XvmBindingSelectionErrorTest.LegacyRejectsAsymmetricEdge", [] {
    xlings::xvm::VersionDB db;
    db["a"].type = "program";
    db["a"].versions["1"].path = "/a";
    db["b"].type = "program";
    db["b"].versions["1"].path = "/b";
    db["a"].bindings["b"]["1"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::AsymmetricEdge, "b", "1");
}};

Suite XvmBindingSelectionErrorTest__LegacyRejectsIncomingOnlyEdgeFromStartingNode{"XvmBindingSelectionErrorTest.LegacyRejectsIncomingOnlyEdgeFromStartingNode", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["peer"].type = "program";
    db["peer"].versions["1"].path = "/peer";
    db["peer"].bindings["tool"]["1"] = "1";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::AsymmetricEdge, "peer", "1");
}};

Suite XvmBindingSelectionErrorTest__LegacyIncomingEdgeRejectsMissingSourceVersion{"XvmBindingSelectionErrorTest.LegacyIncomingEdgeRejectsMissingSourceVersion", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["peer"].type = "program";
    db["peer"].versions["1"].path = "/peer";
    db["peer"].bindings["tool"]["2"] = "1";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::VersionNotFound, "peer", "2");
}};

Suite XvmBindingSelectionErrorTest__LegacyIncomingEdgeReportsMismatchedReciprocalSourceExactly{"XvmBindingSelectionErrorTest.LegacyIncomingEdgeReportsMismatchedReciprocalSourceExactly", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["peer"].type = "program";
    db["peer"].versions["1"].path = "/peer/1";
    db["peer"].versions["2"].path = "/peer/2";
    db["peer"].bindings["tool"]["1"] = "1";
    db["tool"].bindings["peer"]["1"] = "2";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::AsymmetricEdge, "peer", "1");
}};

Suite XvmBindingSelectionErrorTest__LegacyRejectsSelfEdge{"XvmBindingSelectionErrorTest.LegacyRejectsSelfEdge", [] {
    xlings::xvm::VersionDB db;
    db["a"].type = "program";
    db["a"].versions["1"].path = "/a";
    db["a"].bindings["a"]["1"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::SelfEdge, "a", "1");
}};

Suite XvmBindingSelectionErrorTest__LegacyRejectsTargetVersionConflict{"XvmBindingSelectionErrorTest.LegacyRejectsTargetVersionConflict", [] {
    xlings::xvm::VersionDB db;
    for (const auto& [target, version] :
         std::vector<std::pair<std::string, std::string>>{
             {"a", "1"}, {"a", "2"}, {"b", "1"}, {"c", "1"}}) {
        db[target].type = "program";
        db[target].versions[version].path = "/" + target + "/" + version;
    }
    db["a"].bindings["b"]["1"] = "1";
    db["b"].bindings["a"]["1"] = "1";
    db["b"].bindings["c"]["1"] = "1";
    db["c"].bindings["b"]["1"] = "1";
    db["c"].bindings["a"]["1"] = "2";
    db["a"].bindings["c"]["2"] = "1";

    auto result = xlings::xvm::resolve_binding_selection(db, "a", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::ConflictingTargetVersion,
        "a", "2");
}};

Suite XvmBindingSelectionErrorTest__LegacyFallsBackToVInfoKind{"XvmBindingSelectionErrorTest.LegacyFallsBackToVInfoKind", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "archive";
    db["tool"].versions["1"].path = "/tool";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::UnsupportedKind,
        "tool", "1");
}};

Suite XvmBindingSelectionErrorTest__LegacyPrefersVDataKindOverVInfo{"XvmBindingSelectionErrorTest.LegacyPrefersVDataKindOverVInfo", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1"].path = "/tool";
    db["tool"].versions["1"].kind = "archive";

    auto result =
        xlings::xvm::resolve_binding_selection(db, "tool", "1");

    expect_binding_error(
        result, xlings::xvm::BindingErrorKind::UnsupportedKind,
        "tool", "1");
}};

Suite XvmDbTest__AddVersionWithBinding{"XvmDbTest.AddVersionWithBinding", [] {
    xlings::xvm::VersionDB db;

    // Simulate installing gcc package: xim-gnu-gcc is the parent package,
    // gcc, g++, gcc-ar are binding targets
    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "gcc-ar", "gcc-15.1.0", "/pkg/gcc-15", "program", "gcc-ar", "gcc-ar", "", "xim-gnu-gcc@15.1.0");

    // Verify bidirectional bindings exist
    // xim-gnu-gcc should know about gcc, g++, gcc-ar
    auto* parent = xlings::xvm::get_vinfo(db, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(fatal(static_cast<bool>(parent->bindings.contains("gcc"))));
    expect(fatal(static_cast<bool>(parent->bindings.contains("g++"))));
    expect(fatal(static_cast<bool>(parent->bindings.contains("gcc-ar"))));
    expect(eq(parent->bindings.at("gcc").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("g++").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("gcc-ar").at("15.1.0"), "gcc-15.1.0"));

    // gcc should know about xim-gnu-gcc
    auto* gcc_info = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(fatal(static_cast<bool>(gcc_info->bindings.contains("xim-gnu-gcc"))));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("15.1.0"), "15.1.0"));

    // gcc-ar should know about xim-gnu-gcc with correct version mapping
    auto* ar_info = xlings::xvm::get_vinfo(db, "gcc-ar");
    expect(fatal(ne(ar_info, nullptr)));
    expect(fatal(static_cast<bool>(ar_info->bindings.contains("xim-gnu-gcc"))));
    expect(eq(ar_info->bindings.at("xim-gnu-gcc").at("gcc-15.1.0"), "15.1.0"));
}};

Suite XvmDbTest__AddVersionWithBindingMultipleVersions{"XvmDbTest.AddVersionWithBindingMultipleVersions", [] {
    xlings::xvm::VersionDB db;

    // Install gcc 15.1.0
    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");

    // Install gcc 14.2.0
    xlings::xvm::add_version(db, "xim-gnu-gcc", "14.2.0", "/pkg/gcc-14");
    xlings::xvm::add_version(db, "gcc", "14.2.0", "/pkg/gcc-14", "program", "gcc", "gcc", "", "xim-gnu-gcc@14.2.0");
    xlings::xvm::add_version(db, "g++", "14.2.0", "/pkg/gcc-14", "program", "g++", "g++", "", "xim-gnu-gcc@14.2.0");

    // Parent should have version mappings for both versions
    auto* parent = xlings::xvm::get_vinfo(db, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(eq(parent->bindings.at("gcc").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("gcc").at("14.2.0"), "14.2.0"));
    expect(eq(parent->bindings.at("g++").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("g++").at("14.2.0"), "14.2.0"));

    // Each child should map back to both parent versions
    auto* gcc_info = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("15.1.0"), "15.1.0"));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("14.2.0"), "14.2.0"));
}};

Suite XvmExactRemovalTest__RemovesOnlyExactVersionReciprocalEdges{"XvmExactRemovalTest.RemovesOnlyExactVersionReciprocalEdges", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain-15");
    xlings::xvm::add_version(
        db, "cc", "15.1.0", "/pkg/toolchain-15",
        "program", "cc-15", "cc", "", "toolchain@15.1.0");
    xlings::xvm::add_version(
        db, "toolchain", "14.2.0", "/pkg/toolchain-14");
    xlings::xvm::add_version(
        db, "cc", "14.2.0", "/pkg/toolchain-14",
        "program", "cc-14", "cc", "", "toolchain@14.2.0");

    expect(fatal(static_cast<bool>(xlings::xvm::remove_version(db, "cc", "15.1.0").has_value())));

    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(!static_cast<bool>(db.at("cc").versions.contains("15.1.0")));
    expect(static_cast<bool>(db.at("cc").versions.contains("14.2.0")));
    expect(fatal(static_cast<bool>(db.at("cc").bindings.contains("toolchain"))));
    expect(eq(db.at("cc").bindings.at("toolchain").size(), 1u));
    expect(eq(db.at("cc").bindings.at("toolchain").at("14.2.0"), "14.2.0"));

    expect(fatal(static_cast<bool>(db.at("toolchain").bindings.contains("cc"))));
    expect(eq(db.at("toolchain").bindings.at("cc").size(), 1u));
    expect(eq(db.at("toolchain").bindings.at("cc").at("14.2.0"), "14.2.0"));
}};

Suite XvmExactRemovalTest__AmbiguousBareVersionFailsWithoutMutation{"XvmExactRemovalTest.AmbiguousBareVersionFailsWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "cc", "1.0.0", "/pkg/repo-a", "program",
        "cc-a", "cc", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "1.0.0", "/pkg/repo-b", "program",
        "cc-b", "cc", "repo-b");
    const auto before = xlings::xvm::versions_to_json(db);

    auto result = xlings::xvm::remove_version(db, "cc", "1.0.0");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AmbiguousVersion));
    expect(eq(result.error().target, "cc"));
    expect(eq(result.error().version, "1.0.0"));
    expect(static_cast<bool>(result.error().peerTarget.empty()));
    expect(static_cast<bool>(result.error().peerVersion.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), before));
}};

Suite XvmRemovalBatchTest__LateAsymmetricEdgeFailsWithoutPartialMutation{"XvmRemovalBatchTest.LateAsymmetricEdgeFailsWithoutPartialMutation", [] {
    xlings::xvm::VersionDB db;
    db["safe"].versions["repo:safe-1"].path = "/pkg/safe";
    db["a"].versions["repo:a-1"].path = "/pkg/a";
    db["b"].versions["repo:b-1"].path = "/pkg/b";
    db["a"].bindings["b"]["repo:a-1"] = "repo:b-1";
    db["b"].bindings["a"]["repo:b-1"] = "repo:wrong-a";
    xlings::xvm::Workspace workspace{
        {"safe", "repo:safe-1"},
        {"a", "repo:a-1"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"safe", {"repo:safe-1"}},
        {"a", {"repo:a-1"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "safe",
            .version = "repo:safe-1",
        },
        {
            .op = "remove",
            .name = "a",
            .version = "repo:a-1",
        },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AsymmetricEdge));
    expect(eq(result.error().target, "a"));
    expect(eq(result.error().version, "repo:a-1"));
    expect(eq(result.error().peerTarget, "b"));
    expect(eq(result.error().peerVersion, "repo:b-1"));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XvmExactRemovalTest__UnpairedIncomingEdgeFailsWithoutMutation{"XvmExactRemovalTest.UnpairedIncomingEdgeFailsWithoutMutation", [] {
    xlings::xvm::VersionDB db;
    db["a"].versions["repo:a-1"].path = "/pkg/a";
    db["b"].versions["repo:b-1"].path = "/pkg/b";
    db["b"].bindings["a"]["repo:b-1"] = "repo:a-1";
    const auto before = xlings::xvm::versions_to_json(db);

    auto result =
        xlings::xvm::remove_version(db, "a", "repo:a-1");

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AsymmetricEdge));
    expect(eq(result.error().target, "a"));
    expect(eq(result.error().version, "repo:a-1"));
    expect(eq(result.error().peerTarget, "b"));
    expect(eq(result.error().peerVersion, "repo:b-1"));
    expect(eq(xlings::xvm::versions_to_json(db), before));
}};

// ── Group-coherent reactivation after removal ────────────────────────
//
// Removing the active release has to leave the workspace coherent: every
// member of a toolchain either moves to the same surviving release together,
// or the whole group goes inactive. Picking a replacement per target is how
// `gcc` ends up on GCC 15 while `g++` lands on musl's 15 -- the mixed state
// the whole binding-group model exists to prevent, reintroduced at the moment
// of removal.

namespace {

// Register `members` as one provider release, rooted at the first entry.
void add_provider_group_(xlings::xvm::VersionDB& db,
                         std::string_view provider,
                         std::string_view providerVersion,
                         std::string_view group,
                         const std::vector<std::pair<std::string, std::string>>& members) {
    const auto& [rootTarget, rootVersion] = members.front();
    const xlings::xvm::BindingGroupRef ref{
        .provider = std::string(provider),
        .providerVersion = std::string(providerVersion),
        .group = std::string(group),
        .rootTarget = rootTarget,
        .rootVersion = rootVersion,
    };
    std::map<std::string, std::string> manifest;
    for (const auto& [target, version] : members) manifest[target] = version;

    for (const auto& [target, version] : members) {
        auto& info = db[target];
        if (info.type.empty()) info.type = "program";
        auto& data = info.versions[version];
        data.path = std::string("/pkg/") + std::string(provider);
        data.kind = "program";
        data.sourceName = target;
        data.destinationName = target;
        data.bindingGroup = ref;
    }
    auto& root = db[rootTarget].versions[rootVersion];
    root.bindingMembers = manifest;
    root.bindingMembersDeclared = true;
}

}  // namespace

// A recipe's removal list is derived from the payload on disk, and the payload
// does not have to have been produced on this platform. A Windows llvm payload
// sitting in a Linux home makes `uninstall()` ask for `clang++.exe`; nothing
// registered that name here, and refusing it used to take the whole batch down
// -- so the package could be neither installed nor removed.
Suite XvmRemovalSelectionTest__UnregisteredRecipeTargetIsANoOp{"XvmRemovalSelectionTest.UnregisteredRecipeTargetIsANoOp", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:llvm", "20.1.7", "llvm",
                        {{"llvm", "20.1.7"}, {"clang", "20.1.7"}});
    xlings::xvm::Workspace workspace{{"llvm", "20.1.7"}, {"clang", "20.1.7"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"llvm", {"20.1.7"}}, {"clang", {"20.1.7"}}};
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "llvm", .version = "20.1.7"},
        {.op = "remove", .name = "clang++.exe", .version = ""},
    };
    auto context = xlings::xvm::snapshot_removal_context(db, "llvm", "20.1.7");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.contains("llvm")));
    expect(!static_cast<bool>(db.contains("clang")));
}};

// The protection that matters is that another package's entry SURVIVES, and
// the selection filter is what delivers it -- not the refusal. llvm's recipe
// names `cc` unconditionally; gcc registered it. Skipping the op leaves gcc
// intact and lets llvm come out, which refusing did not.
Suite XvmRemovalSelectionTest__RegisteredOutOfSelectionTargetIsSkipped{"XvmRemovalSelectionTest.RegisteredOutOfSelectionTargetIsSkipped", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:llvm", "20.1.7", "llvm",
                        {{"llvm", "20.1.7"}, {"clang", "20.1.7"}});
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"gcc", "15.1.0"}});
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "llvm", .version = "20.1.7"},
        {.op = "remove", .name = "gcc", .version = "15.1.0"},
    };
    auto context = xlings::xvm::snapshot_removal_context(db, "llvm", "20.1.7");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.contains("llvm"))) << "the release being removed survived";
    expect(static_cast<bool>(db.contains("gcc"))) << "another package's entry was deleted";
    expect(static_cast<bool>(db.at("gcc").versions.contains("15.1.0")));
}};

Suite XvmRemovalFallbackTest__IncoherentSurvivorDeactivatesTheWholeGroup{"XvmRemovalFallbackTest.IncoherentSurvivorDeactivatesTheWholeGroup", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:gcc", "16.1.0", "gcc",
                        {{"gcc", "16.1.0"}, {"g++", "16.1.0"}});
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    // musl also provides a `g++`. It is installed, but its own group is not
    // complete here -- only the g++ member of it is present.
    add_provider_group_(db, "pkgindex:musl", "1.2.5", "musl",
                        {{"g++", "musl:15.1.0"}});

    xlings::xvm::Workspace workspace{{"gcc", "16.1.0"}, {"g++", "16.1.0"}};
    // g++ lists the musl build last on purpose: an insertion-order-driven
    // fallback picks it, which is exactly the bug.
    xlings::xvm::WorkspaceInstalled installed{
        {"gcc", {"15.1.0", "16.1.0"}},
        {"g++", {"15.1.0", "16.1.0", "musl:15.1.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "gcc", .version = "16.1.0"},
        {.op = "remove", .name = "g++", .version = "16.1.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    expect(fatal(static_cast<bool>(workspace.contains("gcc"))));
    expect(fatal(static_cast<bool>(workspace.contains("g++"))));
    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"))
        << "g++ fell back to a different provider than gcc";
}};

Suite XvmRemovalFallbackTest__CoherentSurvivingGroupIsActivatedWholesale{"XvmRemovalFallbackTest.CoherentSurvivingGroupIsActivatedWholesale", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:gcc", "16.1.0", "gcc",
                        {{"gcc", "16.1.0"}, {"g++", "16.1.0"}, {"gcc-ar", "16.1.0"}});
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}, {"gcc-ar", "15.1.0"}});
    xlings::xvm::Workspace workspace{
        {"gcc", "16.1.0"}, {"g++", "16.1.0"}, {"gcc-ar", "16.1.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"gcc", {"15.1.0", "16.1.0"}},
        {"g++", {"15.1.0", "16.1.0"}},
        {"gcc-ar", {"15.1.0", "16.1.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "gcc", .version = "16.1.0"},
        {.op = "remove", .name = "g++", .version = "16.1.0"},
        {.op = "remove", .name = "gcc-ar", .version = "16.1.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    expect(eq(workspace.at("gcc"), "15.1.0"));
    expect(eq(workspace.at("g++"), "15.1.0"));
    expect(eq(workspace.at("gcc-ar"), "15.1.0"));
}};

Suite XvmRemovalFallbackTest__NoCompleteSurvivorLeavesEveryMemberInactive{"XvmRemovalFallbackTest.NoCompleteSurvivorLeavesEveryMemberInactive", [] {
    xlings::xvm::VersionDB db;
    add_provider_group_(db, "pkgindex:gcc", "16.1.0", "gcc",
                        {{"gcc", "16.1.0"}, {"g++", "16.1.0"}});
    // 15 is only half installed: its manifest names gcc and g++, but only
    // g++ is registered. Rooted at g++ so the manifest survives the gap.
    add_provider_group_(db, "pkgindex:gcc", "15.1.0", "gcc",
                        {{"g++", "15.1.0"}, {"gcc", "15.1.0"}});
    db.at("gcc").versions.erase("15.1.0");
    xlings::xvm::Workspace workspace{{"gcc", "16.1.0"}, {"g++", "16.1.0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"gcc", {"16.1.0"}},
        {"g++", {"15.1.0", "16.1.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "gcc", .version = "16.1.0"},
        {.op = "remove", .name = "g++", .version = "16.1.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    // g++ 15 survives on disk, but activating it alone would leave a `g++`
    // with no matching `gcc`. Better inactive than incoherent.
    expect(!static_cast<bool>(workspace.contains("gcc")));
    expect(!static_cast<bool>(workspace.contains("g++")))
        << "a lone member was activated without the rest of its group";
}};

Suite XvmRemovalFallbackTest__ResultDoesNotDependOnInstalledOrder{"XvmRemovalFallbackTest.ResultDoesNotDependOnInstalledOrder", [] {
    const auto run = [](std::vector<std::string> gccOrder) {
        xlings::xvm::VersionDB db;
        for (const auto* v : {"14.1.0", "15.1.0", "16.1.0"}) {
            add_provider_group_(db, "pkgindex:gcc", v, "gcc",
                                {{"gcc", v}, {"g++", v}});
        }
        xlings::xvm::Workspace workspace{{"gcc", "16.1.0"}, {"g++", "16.1.0"}};
        xlings::xvm::WorkspaceInstalled installed{
            {"gcc", gccOrder},
            {"g++", {"14.1.0", "15.1.0", "16.1.0"}},
        };
        const std::vector<xlings::xvm::RemovalOperation> operations{
            {.op = "remove", .name = "gcc", .version = "16.1.0"},
            {.op = "remove", .name = "g++", .version = "16.1.0"},
        };
        auto result = xlings::xvm::apply_removal_batch(
            db, workspace, installed, operations, {});
        expect(static_cast<bool>(result.has_value()));
        return workspace;
    };

    // installed[] is append-ordered by whatever the user happened to install
    // first. The surviving release must not depend on it.
    const auto ascending = run({"14.1.0", "15.1.0", "16.1.0"});
    const auto descending = run({"16.1.0", "15.1.0", "14.1.0"});
    expect(eq(ascending, descending));
    expect(eq(ascending.at("gcc"), "15.1.0")) << "expected the highest survivor";
}};

Suite XvmRemovalFallbackTest__UngroupedLegacyTargetStillFallsBack{"XvmRemovalFallbackTest.UngroupedLegacyTargetStillFallsBack", [] {
    xlings::xvm::VersionDB db;
    db["tool"].type = "program";
    db["tool"].versions["1.0.0"].path = "/pkg/tool";
    db["tool"].versions["2.0.0"].path = "/pkg/tool";
    xlings::xvm::Workspace workspace{{"tool", "2.0.0"}};
    xlings::xvm::WorkspaceInstalled installed{{"tool", {"1.0.0", "2.0.0"}}};
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {.op = "remove", .name = "tool", .version = "2.0.0"},
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    // A target with no group is a group of one, so it can always fall back.
    expect(eq(workspace.at("tool"), "1.0.0"));
}};

Suite XvmRemovalBatchTest__RawEmptyOperationNeverMeansAllVersions{"XvmRemovalBatchTest.RawEmptyOperationNeverMeansAllVersions", [] {
    xlings::xvm::VersionDB db;
    db["sibling"].versions["repo-a:1.0.0"].path = "/pkg/a";
    db["sibling"].versions["repo-b:1.0.0"].path = "/pkg/b";
    xlings::xvm::Workspace workspace{
        {"sibling", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"sibling", {"repo-a:1.0.0", "repo-b:1.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "sibling",
            .version = "",
        },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AmbiguousVersion));
    expect(eq(result.error().target, "sibling"));
    expect(static_cast<bool>(result.error().version.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));

    // With exactly ONE record there is no "all versions" for the empty
    // operation to mean, and refusing it made the ordinary uninstall idiom
    // (`xvm.remove("fd")`) fail on the very state it exists for (#578). The
    // sole record is the answer; two records above are still ambiguous.
    db["sibling"].versions.erase("repo-b:1.0.0");
    workspace = {{"sibling", "repo-a:1.0.0"}};
    installed = {{"sibling", {"repo-a:1.0.0"}}};

    result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(!static_cast<bool>(db.contains("sibling")
                 && db["sibling"].versions.contains("repo-a:1.0.0")))
        << "the sole record is what a versionless removal removes";
}};

Suite XvmRemovalBatchTest__LegacySnapshotRemovesTransformedNamespacedMembersExactly{"XvmRemovalBatchTest.LegacySnapshotRemovesTransformedNamespacedMembersExactly", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain-15",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain-15",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::add_version(
        db, "toolchain", "14.2.0", "/pkg/toolchain-14",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-14.2.0", "/pkg/toolchain-14",
        "program", "cc-14", "cc", "repo-a",
        "toolchain@14.2.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {
            "toolchain",
            {"repo-a:14.2.0", "repo-a:15.1.0"},
        },
        {
            "cc",
            {"repo-a:gcc-14.2.0", "repo-a:gcc-15.1.0"},
        },
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "toolchain",
            .version = "",
        },
    };

    auto context = xlings::xvm::snapshot_removal_context(
        db, "toolchain", "repo-a:15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(fatal(static_cast<bool>(context->hasSelection)));
    expect(static_cast<bool>(context->provider.empty()));

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "toolchain"));
    expect(eq(result->removed[0].version, "repo-a:15.1.0"));
    expect(eq(result->removed[1].target, "cc"));
    expect(eq(result->removed[1].version, "repo-a:gcc-15.1.0"));

    expect(fatal(static_cast<bool>(db.contains("toolchain"))));
    expect(eq(db.at("toolchain").versions.size(), 1u));
    expect(static_cast<bool>(db.at("toolchain").versions.contains("repo-a:14.2.0")));
    expect(fatal(static_cast<bool>(db.at("toolchain").bindings.contains("cc"))));
    expect(eq(db.at("toolchain").bindings.at("cc").size(), 1u));
    expect(eq(db.at("toolchain").bindings.at("cc").at("repo-a:14.2.0"), "repo-a:gcc-14.2.0"));

    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(eq(db.at("cc").versions.size(), 1u));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-a:gcc-14.2.0")));
    expect(fatal(static_cast<bool>(db.at("cc").bindings.contains("toolchain"))));
    expect(eq(db.at("cc").bindings.at("toolchain").size(), 1u));
    expect(eq(db.at("cc").bindings.at("toolchain").at(
            "repo-a:gcc-14.2.0"), "repo-a:14.2.0"));

    expect(eq(workspace.at("toolchain"), "repo-a:14.2.0"));
    expect(eq(workspace.at("cc"), "repo-a:gcc-14.2.0"));
    expect(eq(installed.at("toolchain"), (std::vector<std::string>{"repo-a:14.2.0"})));
    expect(eq(installed.at("cc"), (std::vector<std::string>{"repo-a:gcc-14.2.0"})));
}};

Suite XvmRemovalBatchTest__ProviderRootOperationRemovesWholeOwnedReleaseOnly{"XvmRemovalBatchTest.ProviderRootOperationRemovesWholeOwnedReleaseOnly", [] {
    xlings::xvm::VersionDB db;
    auto addRelease = [&](const std::string& release,
                          const std::string& rootVersion,
                          const std::string& memberVersion) {
        const auto group = make_binding_group_ref(
            "repo-a:toolchain", release, "compiler",
            "toolchain", rootVersion);
        auto& root = add_provider_group_member(
            db, "toolchain", rootVersion, group, "group");
        root.bindingMembers = {
            {"cc", memberVersion},
            {"toolchain", rootVersion},
        };
        add_provider_group_member(
            db, "cc", memberVersion, group,
            "program", "cc-a", "cc");
    };
    addRelease("1.0.0", "repo-a:1.0.0", "repo-a:gcc-1.0.0");
    addRelease("2.0.0", "repo-a:2.0.0", "repo-a:gcc-2.0.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:1.0.0"},
        {"cc", "repo-a:gcc-1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:1.0.0", "repo-a:2.0.0"}},
        {"cc", {"repo-a:gcc-1.0.0", "repo-a:gcc-2.0.0"}},
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "toolchain",
        },
    };
    auto context = xlings::xvm::snapshot_removal_context(
        db, "toolchain", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(eq(result->removed.size(), 2u));
    expect(!static_cast<bool>(db.at("toolchain").versions.contains("repo-a:1.0.0")));
    expect(static_cast<bool>(db.at("toolchain").versions.contains("repo-a:2.0.0")));
    expect(!static_cast<bool>(db.at("cc").versions.contains("repo-a:gcc-1.0.0")));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-a:gcc-2.0.0")));
    expect(eq(workspace.at("toolchain"), "repo-a:2.0.0"));
    expect(eq(workspace.at("cc"), "repo-a:gcc-2.0.0"));
}};

Suite XvmRemovalBatchTest__RemoveAllDeletesOnlyExecutingProviderAcrossReleases{"XvmRemovalBatchTest.RemoveAllDeletesOnlyExecutingProviderAcrossReleases", [] {
    xlings::xvm::VersionDB db;
    auto& providerA1 = db["cc"].versions["repo-a:1.0.0"];
    providerA1.path = "/pkg/a/1";
    providerA1.kind = "program";
    providerA1.bindingGroup = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "cc-a-1",
        "root-a-1", "repo-a:1.0.0");
    auto& providerA2 = db["cc"].versions["repo-a:2.0.0"];
    providerA2.path = "/pkg/a/2";
    providerA2.kind = "program";
    providerA2.bindingGroup = make_binding_group_ref(
        "repo-a:provider", "2.0.0", "cc-a-2",
        "root-a-2", "repo-a:2.0.0");
    auto& providerB = db["cc"].versions["repo-b:9.0.0"];
    providerB.path = "/pkg/b/9";
    providerB.kind = "program";
    // Self-rooted, with a manifest. This entry is the one the workspace is
    // expected to fall back to, and reactivation now requires the candidate's
    // group to actually resolve -- a group whose root is not registered is
    // exactly the dangling state that used to get written into the active
    // workspace. The other entries stay minimal: they are only ever removal
    // subjects here, never fallback candidates.
    providerB.bindingGroup = make_binding_group_ref(
        "repo-b:provider", "9.0.0", "cc-b-9",
        "cc", "repo-b:9.0.0");
    providerB.bindingMembers = {{"cc", "repo-b:9.0.0"}};
    providerB.bindingMembersDeclared = true;
    db["cc"].versions["legacy:0.9.0"].path = "/pkg/legacy";

    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:2.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {
            "cc",
            {
                "legacy:0.9.0",
                "repo-b:9.0.0",
                "repo-a:1.0.0",
                "repo-a:2.0.0",
            },
        },
    };
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove_all",
            .name = "cc",
            .version = "",
        },
    };
    const xlings::xvm::RemovalContext context{
        .provider = "repo-a:provider",
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:1.0.0"));
    expect(eq(result->removed[1].target, "cc"));
    expect(eq(result->removed[1].version, "repo-a:2.0.0"));

    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(eq(db.at("cc").versions.size(), 2u));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-b:9.0.0")));
    expect(static_cast<bool>(db.at("cc").versions.contains("legacy:0.9.0")));
    expect(eq(workspace.at("cc"), "repo-b:9.0.0"));
    expect(eq(installed.at("cc"), (std::vector<std::string>{
            "legacy:0.9.0",
            "repo-b:9.0.0",
        })));
}};

Suite XvmRemovalBatchTest__RemoveAllRejectsMissingProviderContext{"XvmRemovalBatchTest.RemoveAllRejectsMissingProviderContext", [] {
    xlings::xvm::VersionDB db;
    auto& data = db["cc"].versions["repo-a:1.0.0"];
    data.path = "/pkg/a/1";
    data.kind = "program";
    data.bindingGroup = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "cc-a",
        "root-a", "repo-a:1.0.0");
    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-a:1.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove_all",
            .name = "cc",
            .version = "",
        },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::ProviderRequired));
    expect(eq(result.error().target, "cc"));
    expect(static_cast<bool>(result.error().version.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XvmRemovalBatchTest__RemoveAllRejectsNoOwnedMatchingVersion{"XvmRemovalBatchTest.RemoveAllRejectsNoOwnedMatchingVersion", [] {
    xlings::xvm::VersionDB db;
    auto& providerB = db["cc"].versions["repo-b:9.0.0"];
    providerB.path = "/pkg/b/9";
    providerB.kind = "program";
    providerB.bindingGroup = make_binding_group_ref(
        "repo-b:provider", "9.0.0", "cc-b",
        "root-b", "repo-b:9.0.0");
    db["cc"].versions["legacy:0.9.0"].path = "/pkg/legacy";
    xlings::xvm::Workspace workspace{
        {"cc", "repo-b:9.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"legacy:0.9.0", "repo-b:9.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove_all",
            .name = "cc",
            .version = "",
        },
    };
    const xlings::xvm::RemovalContext context{
        .provider = "repo-a:provider",
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, context);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::ProviderVersionNotFound));
    expect(eq(result.error().target, "cc"));
    expect(static_cast<bool>(result.error().version.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XvmRemovalBatchTest__ProviderSnapshotRejectsRecipeVersionOutsideOwnedSelection{"XvmRemovalBatchTest.ProviderSnapshotRejectsRecipeVersionOutsideOwnedSelection", [] {
    xlings::xvm::VersionDB db;
    const auto groupA = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "group-a",
        "root-a", "repo-a:1.0.0");
    auto& rootA = add_provider_group_member(
        db, "root-a", "repo-a:1.0.0", groupA, "group");
    rootA.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
        {"root-a", "repo-a:1.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:1.0.0", groupA,
        "program", "cc-a", "cc");

    const auto groupB = make_binding_group_ref(
        "repo-b:provider", "2.0.0", "group-b",
        "root-b", "repo-b:2.0.0");
    auto& rootB = add_provider_group_member(
        db, "root-b", "repo-b:2.0.0", groupB, "group");
    rootB.bindingMembers = {
        {"cc", "repo-b:2.0.0"},
        {"root-b", "repo-b:2.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-b:2.0.0", groupB,
        "program", "cc-b", "cc");

    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-a:1.0.0", "repo-b:2.0.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = "cc",
            .version = "repo-b:2.0.0",
        },
    };
    auto context = xlings::xvm::snapshot_removal_context(
        db, "root-a", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->provider, "repo-a:provider"));

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, *context);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::VersionMismatch));
    expect(eq(result.error().target, "cc"));
    expect(eq(result.error().version, "repo-b:2.0.0"));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XvmRemovalBatchTest__ProviderSnapshotIncludesEveryGroupOwnedByTheRelease{"XvmRemovalBatchTest.ProviderSnapshotIncludesEveryGroupOwnedByTheRelease", [] {
    xlings::xvm::VersionDB db;
    const auto compilerGroup = make_binding_group_ref(
        "repo-a:toolchain", "1.0.0", "compiler",
        "compiler-root", "repo-a:1.0.0");
    auto& compilerRoot = add_provider_group_member(
        db, "compiler-root", "repo-a:1.0.0",
        compilerGroup, "group");
    compilerRoot.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
        {"compiler-root", "repo-a:1.0.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:1.0.0",
        compilerGroup, "program", "cc-a", "cc");

    const auto toolsGroup = make_binding_group_ref(
        "repo-a:toolchain", "1.0.0", "tools",
        "tools-root", "repo-a:tools-1.0.0");
    auto& toolsRoot = add_provider_group_member(
        db, "tools-root", "repo-a:tools-1.0.0",
        toolsGroup, "group");
    toolsRoot.bindingMembers = {
        {"ar", "repo-a:tools-1.0.0"},
        {"tools-root", "repo-a:tools-1.0.0"},
    };
    add_provider_group_member(
        db, "ar", "repo-a:tools-1.0.0",
        toolsGroup, "program", "ar-a", "ar");

    auto context = xlings::xvm::snapshot_removal_context(
        db, "cc", "repo-a:1.0.0");

    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->provider, "repo-a:toolchain"));
    expect(eq(context->members, (std::map<std::string, std::string>{
            {"ar", "repo-a:tools-1.0.0"},
            {"cc", "repo-a:1.0.0"},
            {"compiler-root", "repo-a:1.0.0"},
            {"tools-root", "repo-a:tools-1.0.0"},
        })));
}};

Suite XimXvmRegistrationAdapterTest__RootAfterChildProducesOneExactProviderGroup{"XimXvmRegistrationAdapterTest.RootAfterChildProducesOneExactProviderGroup", [] {
    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "15.1.0";
    provider.namespaceName = "repo-a";
    provider.canonicalName = "repo-a:toolchain";
    provider.storeRoot = "/store";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "cc",
            .version = "gcc-15.1.0",
            .bindir = "/payload/bin",
            .type = "program",
            .filename = "cc-real",
            .binding = "toolchain@15.1.0",
        },
        {
            .op = "add",
            .name = "toolchain",
            .version = "15.1.0",
            .type = "group",
        },
    };

    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo-a", "/data", false);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(eq(plan->batch.provider, "repo-a:toolchain"));
    expect(eq(plan->batch.providerVersion, "15.1.0"));
    expect(fatal(eq(plan->batch.nodes.size(), 2u)));
    expect(eq(plan->batch.nodes[0].target, "cc"));
    expect(eq(plan->batch.nodes[0].version, "repo-a:gcc-15.1.0"));
    expect(fatal(static_cast<bool>(plan->batch.nodes[0].binding.has_value())));
    expect(eq(plan->batch.nodes[0].binding->rootTarget, "toolchain"));
    expect(eq(plan->batch.nodes[0].binding->rootVersion, "repo-a:15.1.0"));
    expect(eq(plan->batch.nodes[1].target, "toolchain"));
    expect(eq(plan->batch.nodes[1].version, "repo-a:15.1.0"));

    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& root =
        db.at("toolchain").versions.at("repo-a:15.1.0");
    const auto& child =
        db.at("cc").versions.at("repo-a:gcc-15.1.0");
    expect(fatal(static_cast<bool>(root.bindingGroup.has_value())));
    expect(fatal(static_cast<bool>(child.bindingGroup.has_value())));
    expect(eq(root.bindingGroup->provider, "repo-a:toolchain"));
    expect(eq(root.bindingGroup->providerVersion, "15.1.0"));
    expect(eq(root.bindingGroup->group, "toolchain"));
    expect(eq(child.bindingGroup->provider, root.bindingGroup->provider));
    expect(eq(child.bindingGroup->providerVersion, root.bindingGroup->providerVersion));
    expect(eq(child.bindingGroup->group, root.bindingGroup->group));
    expect(eq(child.bindingGroup->rootTarget, root.bindingGroup->rootTarget));
    expect(eq(child.bindingGroup->rootVersion, root.bindingGroup->rootVersion));
    expect(eq(root.bindingMembers, (std::map<std::string, std::string>{
            {"cc", "repo-a:gcc-15.1.0"},
            {"toolchain", "repo-a:15.1.0"},
        })));
    expect(eq(installed.at("cc"), (std::vector<std::string>{"repo-a:gcc-15.1.0"})));
    expect(eq(installed.at("toolchain"), (std::vector<std::string>{"repo-a:15.1.0"})));
}};

Suite XimXvmRegistrationAdapterTest__NormalizesVersionNamespaceExactlyOnceAndRejectsConflicts{"XimXvmRegistrationAdapterTest.NormalizesVersionNamespaceExactlyOnceAndRejectsConflicts", [] {
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo-a";
    const auto makeAdd = [](std::string version) {
        return std::vector<mcpplibs::xpkg::XvmOp>{
            {
                .op = "add",
                .name = "tool",
                .version = std::move(version),
            },
        };
    };

    auto matching = xlings::xim::normalize_xpkg_registration_plan(
        provider, makeAdd("repo-a:tool-1.0.0"),
        "repo-a", "/data", false);
    expect(fatal(static_cast<bool>(matching.has_value()))) << matching.error().message;
    expect(fatal(eq(matching->batch.nodes.size(), 1u)));
    expect(eq(matching->batch.nodes[0].version, "repo-a:tool-1.0.0"));

    struct InvalidCase {
        std::string expectedNamespace;
        std::string version;
    };
    const std::array<InvalidCase, 3> invalidCases{
        InvalidCase{"repo-a", "repo-b:tool-1.0.0"},
        InvalidCase{"", "repo-a:tool-1.0.0"},
        InvalidCase{"repo-a", "repo-a:repo-a:tool-1.0.0"},
    };
    for (const auto& testCase : invalidCases) {
        mcpplibs::mtest::test(std::format("{}", testCase.version)) = [&] {
        auto result = xlings::xim::normalize_xpkg_registration_plan(
            provider, makeAdd(testCase.version),
            testCase.expectedNamespace, "/data", false);

        expect(fatal(!static_cast<bool>(result.has_value())));
        expect(eq(result.error().kind, xlings::xim::XpkgRegistrationErrorKind::InvalidVersion));
        expect(eq(result.error().operationIndex, 0u));
        expect(eq(result.error().target, "tool"));
        expect(eq(result.error().version, testCase.version));
        expect(!static_cast<bool>(result.error().message.empty()));
    };
    }
}};

Suite XimXvmRegistrationAdapterTest__RejectsMalformedLegacyBindingBeforeRegistration{"XimXvmRegistrationAdapterTest.RejectsMalformedLegacyBindingBeforeRegistration", [] {
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo-a";
    const std::array<std::string, 4> invalidBindings{
        "root",
        "@1.0.0",
        "root@",
        "root@1.0.0@extra",
    };

    for (const auto& binding : invalidBindings) {
        mcpplibs::mtest::test(std::format("{}", binding)) = [&] {
        const std::vector<mcpplibs::xpkg::XvmOp> operations{
            {
                .op = "add",
                .name = "child",
                .binding = binding,
            },
        };
        auto result = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo-a", "/data", false);

        expect(fatal(!static_cast<bool>(result.has_value())));
        expect(eq(result.error().kind, xlings::xim::XpkgRegistrationErrorKind::InvalidBinding));
        expect(eq(result.error().operationIndex, 0u));
        expect(eq(result.error().target, "child"));
        expect(eq(result.error().version, binding));
        expect(!static_cast<bool>(result.error().message.empty()));
    };
    }
}};

Suite XimXvmRegistrationAdapterTest__DeduplicatesEqualEnvironmentAndRejectsConflictingDuplicate{"XimXvmRegistrationAdapterTest.DeduplicatesEqualEnvironmentAndRejectsConflictingDuplicate", [] {
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> equalOperations{
        {
            .op = "add",
            .name = "tool",
            .envs = {
                {"MODE", "release"},
                {"MODE", "release"},
            },
        },
    };
    auto equal = xlings::xim::normalize_xpkg_registration_plan(
        provider, equalOperations, "", "/data", false);

    expect(fatal(static_cast<bool>(equal.has_value()))) << equal.error().message;
    expect(fatal(eq(equal->batch.nodes.size(), 1u)));
    expect(eq(equal->batch.nodes[0].envs, (std::map<std::string, std::string>{
            {"MODE", "release"},
        })));

    const std::vector<mcpplibs::xpkg::XvmOp> conflictOperations{
        {
            .op = "add",
            .name = "tool",
            .envs = {
                {"MODE", "release"},
                {"MODE", "debug"},
            },
        },
    };
    auto conflict = xlings::xim::normalize_xpkg_registration_plan(
        provider, conflictOperations, "", "/data", false);

    expect(fatal(!static_cast<bool>(conflict.has_value())));
    expect(eq(conflict.error().kind, xlings::xim::XpkgRegistrationErrorKind::ConflictingEnvironment));
    expect(eq(conflict.error().operationIndex, 0u));
    expect(eq(conflict.error().target, "tool"));
    expect(eq(conflict.error().version, "MODE"));
    expect(!static_cast<bool>(conflict.error().message.empty()));
}};

Suite XimXvmRegistrationAdapterTest__CanonicalProviderAndVersionPayloadDriveDeferredEffects{"XimXvmRegistrationAdapterTest.CanonicalProviderAndVersionPayloadDriveDeferredEffects", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-name";
    provider.version = "2.0.0";
    provider.namespaceName = "repo-a";
    provider.canonicalName = "canonical:provider";
    provider.storeRoot = "/store";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "cc",
            .alias = "--driver",
            .envs = {
                {"CC_MODE", "strict"},
            },
        },
        {
            .op = "add",
            .name = "compiler-runtime",
            .version = "runtime-2.0.0",
            .bindir = "/payload/lib",
            .type = "lib",
            .filename = "libcompiler.so.2",
        },
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
    };

    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo-a", "/data", true);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(eq(plan->batch.provider, "canonical:provider"));
    expect(eq(plan->batch.providerVersion, "2.0.0"));
    expect(static_cast<bool>(plan->batch.useAfterInstall));
    expect(fatal(eq(plan->batch.nodes.size(), 3u)));

    const auto& program = plan->batch.nodes[0];
    expect(eq(program.target, "cc"));
    expect(eq(program.version, "repo-a:2.0.0"));
    // Built as a filesystem path, so compare as one: on Windows the
    // separators are backslashes and a POSIX literal never matches.
    expect(eq(program.path, (std::filesystem::path("/store") / "repo-a-x-recipe-name" / "2.0.0")
            .string()));
    expect(eq(program.kind, "program"));
    expect(eq(program.sourceName, "cc"));
    expect(eq(program.destinationName, "cc"));
    expect(eq(program.alias, (std::vector<std::string>{"--driver"})));
    expect(eq(program.envs, (std::map<std::string, std::string>{
            {"CC_MODE", "strict"},
        })));

    const auto& library = plan->batch.nodes[1];
    expect(eq(library.target, "compiler-runtime"));
    expect(eq(library.version, "repo-a:runtime-2.0.0"));
    expect(eq(library.path, "/payload/lib"));
    expect(eq(library.kind, "lib"));
    expect(eq(library.sourceName, "libcompiler.so.2"));
    expect(eq(library.destinationName, "libcompiler.so.2"));

    const auto& group = plan->batch.nodes[2];
    expect(eq(group.target, "toolchain"));
    expect(eq(group.version, "repo-a:2.0.0"));
    expect(eq(group.kind, "group"));
    expect(static_cast<bool>(group.sourceName.empty()));
    expect(static_cast<bool>(group.destinationName.empty()));

    expect(fatal(eq(plan->effects.size(), 2u)));
    expect(eq(plan->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::ProgramShim));
    expect(eq(plan->effects[0].target, "cc"));
    expect(eq(plan->effects[0].version, "repo-a:2.0.0"));
    expect(eq(plan->effects[1].kind, xlings::xim::XpkgFilesystemEffectKind::Library));
    expect(eq(plan->effects[1].target, "compiler-runtime"));
    expect(eq(plan->effects[1].version, "repo-a:runtime-2.0.0"));
}};

Suite XimXvmRegistrationAdapterTest__UngroupedHeaderRoutesToOnlyRootWithoutPhantomProviderTarget{"XimXvmRegistrationAdapterTest.UngroupedHeaderRoutesToOnlyRootWithoutPhantomProviderTarget", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo-a";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
        {
            .op = "headers",
            .includedir = "/payload/include",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo-a", "/data", false);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(fatal(eq(plan->batch.headers.size(), 1u)));
    expect(eq(plan->batch.headers[0].sourceDir, "/payload/include"));
    expect(static_cast<bool>(plan->batch.headers[0].destinationPrefix.empty()));
    expect(static_cast<bool>(plan->batch.headers[0].group.empty()));
    expect(fatal(eq(plan->effects.size(), 1u)));
    expect(eq(plan->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::InstallHeaders));
    expect(eq(plan->effects[0].sourceDir, "/payload/include"));

    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(static_cast<bool>(db.contains("toolchain"))));
    expect(!static_cast<bool>(db.contains("recipe-provider")));
    const auto& root =
        db.at("toolchain").versions.at("repo-a:1.0.0");
    expect(fatal(eq(root.bindingHeaders.size(), 1u)));
    expect(eq(root.bindingHeaders[0].sourceDir, "/payload/include"));
    expect(static_cast<bool>(root.bindingHeaders[0].destinationPrefix.empty()));
}};

// The shape this actually unblocks: a package that registers a program and a
// library under no binding, then declares headers. Both nodes become
// singleton groups, so before the primaryTarget tie-break this recipe failed
// to install outright. Goes through the normalizer, so it also covers the
// wiring -- that the batch carries the package's own name as the hint.
Suite XimXvmRegistrationAdapterTest__UngroupedHeaderRoutesToThePackagesOwnTarget{"XimXvmRegistrationAdapterTest.UngroupedHeaderRoutesToThePackagesOwnTarget", [] {
    xlings::xim::PlanNode provider;
    provider.name = "openssl";
    provider.version = "3.1.5";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {.op = "add", .name = "openssl"},
        {.op = "add", .name = "libssl", .type = "lib", .filename = "libssl.so"},
        {.op = "headers", .includedir = "/payload/include"},
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(eq(plan->batch.primaryTarget, "openssl"));

    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    const auto& owner = db.at("openssl").versions.at("3.1.5");
    expect(fatal(eq(owner.bindingHeaders.size(), 1u)));
    expect(eq(owner.bindingHeaders[0].sourceDir, "/payload/include"));
    expect(static_cast<bool>(db.at("libssl").versions.at("3.1.5").bindingHeaders.empty()));
}};

Suite XimXvmRegistrationAdapterTest__UngroupedHeaderRejectsMultipleGroupsWithoutMutation{"XimXvmRegistrationAdapterTest.UngroupedHeaderRejectsMultipleGroupsWithoutMutation", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-provider";
    provider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "compiler",
            .type = "group",
        },
        {
            .op = "add",
            .name = "tools",
            .version = "tools-1.0.0",
            .type = "group",
        },
        {
            .op = "headers",
            .includedir = "/payload/include",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;

    xlings::xvm::VersionDB db;
    db["sentinel"].versions["0"].path = "/sentinel";
    xlings::xvm::Workspace workspace{{"sentinel", "0"}};
    xlings::xvm::WorkspaceInstalled installed{
        {"sentinel", {"0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    auto result = xlings::xvm::apply_registration_batch(
        db, workspace, installed, plan->batch);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RegistrationErrorKind::HeaderAmbiguous));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XimXvmRegistrationAdapterTest__RemoveHeadersProducesOnlyADeferredCompatibilityEffect{"XimXvmRegistrationAdapterTest.RemoveHeadersProducesOnlyADeferredCompatibilityEffect", [] {
    xlings::xim::PlanNode provider;
    provider.name = "recipe-provider";
    provider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove_headers",
            .includedir = "/payload/include",
        },
    };

    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "", "/data", false);

    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    expect(static_cast<bool>(plan->batch.nodes.empty()));
    expect(static_cast<bool>(plan->batch.headers.empty()));
    expect(fatal(eq(plan->effects.size(), 1u)));
    expect(eq(plan->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::RemoveHeaders));
    expect(eq(plan->effects[0].sourceDir, "/payload/include"));
}};

Suite XimXvmMetadataBatchTest__LateRegistrationConflictPreservesCallerStateAndArtifact{"XimXvmMetadataBatchTest.LateRegistrationConflictPreservesCallerStateAndArtifact", [] {
    xlings::xvm::VersionDB db;
    auto& oldVersion = db["old-tool"].versions["repo:old-1.0.0"];
    oldVersion.path = "/old/tool";
    oldVersion.kind = "program";
    oldVersion.sourceName = "old-tool";
    oldVersion.destinationName = "old-tool";

    auto& conflict = db["new-tool"].versions["repo:new-1.0.0"];
    conflict.path = "/other/tool";
    conflict.kind = "program";
    conflict.sourceName = "other-tool";
    conflict.destinationName = "new-tool";
    conflict.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "other:provider",
        .providerVersion = "1.0.0",
        .group = "new-tool",
        .rootTarget = "new-tool",
        .rootVersion = "repo:new-1.0.0",
    };
    conflict.bindingMembers = {
        {"new-tool", "repo:new-1.0.0"},
    };
    conflict.bindingMembersDeclared = true;

    xlings::xvm::Workspace workspace{
        {"old-tool", "repo:old-1.0.0"},
        {"new-tool", "repo:new-1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"old-tool", {"repo:old-1.0.0"}},
        {"new-tool", {"repo:new-1.0.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = "old-tool",
            .version = "repo:old-1.0.0",
        },
        {
            .op = "add",
            .name = "new-tool",
            .version = "repo:new-1.0.0",
            .bindir = "/new/tool",
        },
    };
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:provider";
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        provider.canonicalName, provider.version);
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const auto artifactDir =
        std::filesystem::temp_directory_path()
        / std::format(
            "xlings-xvm-metadata-batch-sentinel-{}",
            std::chrono::steady_clock::now()
                .time_since_epoch()
                .count());
    std::filesystem::create_directories(artifactDir);
    const auto artifact = artifactDir / "keep";
    {
        std::ofstream output(artifact);
        output << "unchanged";
    }

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations, *context, *plan);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(fatal(static_cast<bool>(std::holds_alternative<xlings::xvm::RegistrationError>(
        result.error()))));
    expect(eq(std::get<xlings::xvm::RegistrationError>(result.error()).kind, xlings::xvm::RegistrationErrorKind::OwnershipConflict));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
    expect(fatal(static_cast<bool>(std::filesystem::exists(artifact))));
    std::ifstream input(artifact);
    std::string artifactContents;
    input >> artifactContents;
    expect(eq(artifactContents, "unchanged"));
    // Non-throwing: Windows refuses to delete a file that is still open,
    // and a cleanup failure here says nothing about what was tested.
    std::error_code cleanupEc;
    std::filesystem::remove_all(artifactDir, cleanupEc);
}};

Suite XimXvmMetadataBatchTest__RemoveOldAddNewCommitsAndPreservesAnotherProviderRelease{"XimXvmMetadataBatchTest.RemoveOldAddNewCommitsAndPreservesAnotherProviderRelease", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const auto seedRelease = [&](
            const std::string& release,
            bool useAfterInstall) {
        xlings::xim::PlanNode provider;
        provider.name = "toolchain";
        provider.version = release;
        provider.namespaceName = "repo";
        provider.canonicalName = "repo:toolchain";
        const std::vector<mcpplibs::xpkg::XvmOp> operations{
            {
                .op = "add",
                .name = "cc",
                .version = "cc-" + release,
                .bindir = "/payload/" + release + "/bin",
                .binding = "toolchain@" + release,
            },
            {
                .op = "add",
                .name = "compiler-runtime",
                .version = "runtime-" + release,
                .bindir = "/payload/" + release + "/lib",
                .type = "lib",
                .filename = "libcompiler.so",
                .binding = "toolchain@" + release,
            },
            {
                .op = "add",
                .name = "toolchain",
                .type = "group",
            },
        };
        auto plan = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo", "/data", useAfterInstall);
        expect(static_cast<bool>(plan.has_value()));
        if (!plan) return;
        auto result = xlings::xvm::apply_registration_batch(
            db, workspace, installed, plan->batch);
        expect(static_cast<bool>(result.has_value()));
    };
    seedRelease("0.9.0", false);
    seedRelease("1.0.0", true);
    expect(fatal(eq(db.at("toolchain").versions.size(), 2u)));

    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "2.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:toolchain";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = "toolchain",
            .version = "repo:1.0.0",
        },
        {
            .op = "add",
            .name = "cc",
            .version = "cc-2.0.0",
            .bindir = "/payload/2.0.0/bin",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "compiler-runtime",
            .version = "runtime-2.0.0",
            .bindir = "/payload/2.0.0/lib",
            .type = "lib",
            .filename = "libcompiler.so",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", true);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        provider.canonicalName, provider.version);
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations, *context, *plan);

    expect(fatal(static_cast<bool>(result.has_value())));
    expect(eq(result->removal.removed.size(), 3u));
    expect(eq(result->registered.size(), 3u));
    expect(fatal(eq(result->effects.size(), 2u)));
    expect(eq(result->effects[0].kind, xlings::xim::XpkgFilesystemEffectKind::ProgramShim));
    expect(eq(result->effects[1].kind, xlings::xim::XpkgFilesystemEffectKind::Library));
    for (const auto& [target, oldVersion, otherVersion, newVersion] :
         std::array<std::array<std::string, 4>, 3>{
             std::array<std::string, 4>{
                 "toolchain", "repo:1.0.0",
                 "repo:0.9.0", "repo:2.0.0",
             },
             std::array<std::string, 4>{
                 "cc", "repo:cc-1.0.0",
                 "repo:cc-0.9.0", "repo:cc-2.0.0",
             },
             std::array<std::string, 4>{
                 "compiler-runtime", "repo:runtime-1.0.0",
                 "repo:runtime-0.9.0", "repo:runtime-2.0.0",
             },
         }) {
        mcpplibs::mtest::test(std::format("{}", target)) = [&] {
        expect(fatal(static_cast<bool>(db.contains(target))));
        expect(!static_cast<bool>(db.at(target).versions.contains(oldVersion)));
        expect(static_cast<bool>(db.at(target).versions.contains(otherVersion)));
        expect(static_cast<bool>(db.at(target).versions.contains(newVersion)));
        expect(eq(workspace.at(target), newVersion));
        expect(eq(installed.at(target), (std::vector<std::string>{otherVersion, newVersion})));
    };
    }
    const auto& newRoot =
        db.at("toolchain").versions.at("repo:2.0.0");
    expect(fatal(static_cast<bool>(newRoot.bindingGroup.has_value())));
    expect(eq(newRoot.bindingGroup->provider, "repo:toolchain"));
    expect(eq(newRoot.bindingGroup->providerVersion, "2.0.0"));
    expect(eq(newRoot.bindingMembers.size(), 3u));
}};

Suite XimXvmMetadataBatchTest__EmptyMetadataOperationsDoNotPurgeDiscoveredProviderSelection{"XimXvmMetadataBatchTest.EmptyMetadataOperationsDoNotPurgeDiscoveredProviderSelection", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:provider";
    const std::vector<mcpplibs::xpkg::XvmOp> seedOperations{
        {
            .op = "add",
            .name = "provider-root",
            .type = "group",
        },
    };
    auto seedPlan = xlings::xim::normalize_xpkg_registration_plan(
        provider, seedOperations, "repo", "/data", true);
    expect(fatal(static_cast<bool>(seedPlan.has_value()))) << seedPlan.error().message;
    auto seeded = xlings::xvm::apply_registration_batch(
        db, workspace, installed, seedPlan->batch);
    expect(fatal(static_cast<bool>(seeded.has_value()))) << seeded.error().message;

    const std::vector<mcpplibs::xpkg::XvmOp> operations;
    auto emptyPlan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(emptyPlan.has_value()))) << emptyPlan.error().message;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        provider.canonicalName, provider.version);
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(fatal(static_cast<bool>(context->hasSelection)));
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed,
        operations, *context, *emptyPlan);

    expect(fatal(static_cast<bool>(result.has_value())));
    expect(static_cast<bool>(result->removal.removed.empty()));
    expect(static_cast<bool>(result->registered.empty()));
    expect(static_cast<bool>(result->effects.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XimXvmMetadataBatchTest__RootOrderPermutationsSerializeIdenticallyThroughAdapter{"XimXvmMetadataBatchTest.RootOrderPermutationsSerializeIdenticallyThroughAdapter", [] {
    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:toolchain";
    const mcpplibs::xpkg::XvmOp root{
        .op = "add",
        .name = "toolchain",
        .type = "group",
    };
    const mcpplibs::xpkg::XvmOp child{
        .op = "add",
        .name = "cc",
        .version = "cc-1.0.0",
        .bindir = "/payload/bin",
        .filename = "cc-real",
        .binding = "toolchain@1.0.0",
    };
    const auto apply = [&](
            const std::vector<mcpplibs::xpkg::XvmOp>& operations) {
        xlings::xvm::VersionDB db;
        xlings::xvm::Workspace workspace;
        xlings::xvm::WorkspaceInstalled installed;
        auto plan = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo", "/data", false);
        expect(static_cast<bool>(plan.has_value()));
        if (!plan) {
            return std::tuple{
                nlohmann::json{},
                xlings::xvm::Workspace{},
                xlings::xvm::WorkspaceInstalled{},
            };
        }
        auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
            db, workspace, installed, operations,
            xlings::xvm::RemovalContext{}, *plan);
        expect(static_cast<bool>(result.has_value()));
        return std::tuple{
            xlings::xvm::versions_to_json(db),
            std::move(workspace),
            std::move(installed),
        };
    };

    const auto rootFirst = apply({root, child});
    const auto rootLast = apply({child, root});

    expect(eq(rootFirst, rootLast));
}};

Suite XimXvmMetadataBatchTest__PhantomAndSelfBindingsPropagateWithoutStateMutation{"XimXvmMetadataBatchTest.PhantomAndSelfBindingsPropagateWithoutStateMutation", [] {
    struct InvalidCase {
        std::string binding;
        xlings::xvm::RegistrationErrorKind expected;
    };
    const std::array<InvalidCase, 2> invalidCases{
        InvalidCase{
            "missing-root@1.0.0",
            xlings::xvm::RegistrationErrorKind::RootNotInBatch,
        },
        InvalidCase{
            "child@1.0.0",
            xlings::xvm::RegistrationErrorKind::SelfBinding,
        },
    };
    for (const auto& testCase : invalidCases) {
        mcpplibs::mtest::test(std::format("{}", testCase.binding)) = [&] {
        xlings::xim::PlanNode provider;
        provider.name = "provider";
        provider.version = "1.0.0";
        provider.namespaceName = "repo";
        provider.canonicalName = "repo:provider";
        const std::vector<mcpplibs::xpkg::XvmOp> operations{
            {
                .op = "add",
                .name = "child",
                .binding = testCase.binding,
            },
        };
        auto plan = xlings::xim::normalize_xpkg_registration_plan(
            provider, operations, "repo", "/data", false);
        expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;

        xlings::xvm::VersionDB db;
        db["sentinel"].versions["0"].path = "/sentinel";
        xlings::xvm::Workspace workspace{{"sentinel", "0"}};
        xlings::xvm::WorkspaceInstalled installed{
            {"sentinel", {"0"}},
        };
        const auto dbBefore = xlings::xvm::versions_to_json(db);
        const auto workspaceBefore = workspace;
        const auto installedBefore = installed;

        auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
            db, workspace, installed, operations,
            xlings::xvm::RemovalContext{}, *plan);

        expect(fatal(!static_cast<bool>(result.has_value())));
        expect(fatal(static_cast<bool>(std::holds_alternative<
            xlings::xvm::RegistrationError>(result.error()))));
        expect(eq(std::get<xlings::xvm::RegistrationError>(
                result.error()).kind, testCase.expected));
        expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
        expect(eq(workspace, workspaceBefore));
        expect(eq(installed, installedBefore));
    };
    }
}};

Suite XimXvmMetadataBatchTest__AdoptsCompatibleLegacyStateAndRerunsIdempotentlyThroughAdapter{"XimXvmMetadataBatchTest.AdoptsCompatibleLegacyStateAndRerunsIdempotentlyThroughAdapter", [] {
    xlings::xvm::VersionDB db;
    seed_complete_legacy_registration_group(db);
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    xlings::xim::PlanNode provider;
    provider.name = "provider";
    provider.version = "1.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:provider";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "tool",
            .version = "tool-1.0.0",
            .bindir = "/pkg/provider/1.0.0",
            .alias = "tool-alias",
            .filename = "tool-real",
            .binding = "legacy-root@1.0.0",
            .envs = {
                {"TOOL_ENV", "tool"},
            },
        },
        {
            .op = "add",
            .name = "legacy-root",
            .bindir = "/pkg/provider/1.0.0",
            .alias = "root-alias",
            .filename = "legacy-root-real",
            .envs = {
                {"ROOT_ENV", "root"},
            },
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;

    auto first = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations,
        xlings::xvm::RemovalContext{}, *plan);

    expect(fatal(static_cast<bool>(first.has_value())));
    expect(fatal(static_cast<bool>(db.at("legacy-root")
            .versions.at("repo:1.0.0")
            .bindingGroup.has_value())));
    expect(eq(db.at("legacy-root")
            .versions.at("repo:1.0.0")
            .bindingGroup->provider, "repo:provider"));
    expect(eq(installed.at("legacy-root"), (std::vector<std::string>{"repo:1.0.0"})));
    expect(eq(installed.at("tool"), (std::vector<std::string>{"repo:tool-1.0.0"})));
    const auto dbAfterFirst = xlings::xvm::versions_to_json(db);
    const auto workspaceAfterFirst = workspace;
    const auto installedAfterFirst = installed;

    auto second = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations,
        xlings::xvm::RemovalContext{}, *plan);

    expect(fatal(static_cast<bool>(second.has_value())));
    expect(eq(xlings::xvm::versions_to_json(db), dbAfterFirst));
    expect(eq(workspace, workspaceAfterFirst));
    expect(eq(installed, installedAfterFirst));
}};

Suite XimXvmMetadataBatchTest__SameProviderDifferentReleaseCollisionPreservesState{"XimXvmMetadataBatchTest.SameProviderDifferentReleaseCollisionPreservesState", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    xlings::xim::PlanNode oldProvider;
    oldProvider.name = "provider";
    oldProvider.version = "0.9.0";
    oldProvider.namespaceName = "repo";
    oldProvider.canonicalName = "repo:provider";
    const std::vector<mcpplibs::xpkg::XvmOp> oldOperations{
        {
            .op = "add",
            .name = "tool",
            .version = "shared-1.0.0",
            .bindir = "/old/tool",
        },
    };
    auto oldPlan = xlings::xim::normalize_xpkg_registration_plan(
        oldProvider, oldOperations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(oldPlan.has_value()))) << oldPlan.error().message;
    auto seeded = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, oldOperations,
        xlings::xvm::RemovalContext{}, *oldPlan);
    expect(fatal(static_cast<bool>(seeded.has_value())));

    xlings::xim::PlanNode newProvider = oldProvider;
    newProvider.version = "1.0.0";
    const std::vector<mcpplibs::xpkg::XvmOp> newOperations{
        {
            .op = "add",
            .name = "tool",
            .version = "shared-1.0.0",
            .bindir = "/new/tool",
        },
    };
    auto newPlan = xlings::xim::normalize_xpkg_registration_plan(
        newProvider, newOperations, "repo", "/data", false);
    expect(fatal(static_cast<bool>(newPlan.has_value()))) << newPlan.error().message;
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, newOperations,
        xlings::xvm::RemovalContext{}, *newPlan);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(fatal(static_cast<bool>(std::holds_alternative<
        xlings::xvm::RegistrationError>(result.error()))));
    expect(eq(std::get<xlings::xvm::RegistrationError>(
            result.error()).kind, xlings::xvm::RegistrationErrorKind::OwnershipConflict));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XimXvmMetadataBatchTest__ResolvesDeferredEffectsFromFinalExactMetadata{"XimXvmMetadataBatchTest.ResolvesDeferredEffectsFromFinalExactMetadata", [] {
    xlings::xvm::VersionDB db;
    auto& oldProgram = db["cc"].versions["repo:cc-1.0.0"];
    oldProgram.path = "/old/bin";
    oldProgram.kind = "program";
    oldProgram.sourceName = "old-cc";
    oldProgram.destinationName = "cc";
    auto& oldLibrary =
        db["compiler-runtime"].versions["repo:runtime-1.0.0"];
    oldLibrary.path = "/old/lib";
    oldLibrary.kind = "lib";
    oldLibrary.sourceName = "libold.so";
    oldLibrary.destinationName = "libold.so";
    xlings::xvm::Workspace workspace{
        {"cc", "repo:cc-1.0.0"},
        {"compiler-runtime", "repo:runtime-1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo:cc-1.0.0"}},
        {"compiler-runtime", {"repo:runtime-1.0.0"}},
    };
    xlings::xim::PlanNode provider;
    provider.name = "toolchain";
    provider.version = "2.0.0";
    provider.namespaceName = "repo";
    provider.canonicalName = "repo:toolchain";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "add",
            .name = "cc",
            .version = "cc-2.0.0",
            .bindir = "/final/bin",
            .filename = "cc-real",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "compiler-runtime",
            .version = "runtime-2.0.0",
            .bindir = "/final/lib",
            .type = "lib",
            .filename = "libcompiler.so.2",
            .binding = "toolchain@2.0.0",
        },
        {
            .op = "add",
            .name = "toolchain",
            .type = "group",
        },
    };
    auto plan = xlings::xim::normalize_xpkg_registration_plan(
        provider, operations, "repo", "/data", true);
    expect(fatal(static_cast<bool>(plan.has_value()))) << plan.error().message;
    auto applied = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, workspace, installed, operations,
        xlings::xvm::RemovalContext{}, *plan);
    expect(fatal(static_cast<bool>(applied.has_value())));
    expect(fatal(eq(applied->effects.size(), 2u)));

    auto program = xlings::xim::resolve_xpkg_filesystem_effect(
        db, workspace, applied->effects[0]);
    auto library = xlings::xim::resolve_xpkg_filesystem_effect(
        db, workspace, applied->effects[1]);

    expect(fatal(static_cast<bool>(program.has_value())));
    expect(eq(program->kind, xlings::xim::XpkgFilesystemEffectKind::ProgramShim));
    expect(eq(program->target, "cc"));
    expect(eq(program->version, "repo:cc-2.0.0"));
    expect(eq(program->path, "/final/bin"));
    expect(eq(program->sourceName, "cc-real"));
    expect(eq(program->destinationName, "cc"));
    expect(static_cast<bool>(program->active));
    expect(fatal(static_cast<bool>(library.has_value())));
    expect(eq(library->kind, xlings::xim::XpkgFilesystemEffectKind::Library));
    expect(eq(library->target, "compiler-runtime"));
    expect(eq(library->version, "repo:runtime-2.0.0"));
    expect(eq(library->path, "/final/lib"));
    expect(eq(library->sourceName, "libcompiler.so.2"));
    expect(eq(library->destinationName, "libcompiler.so.2"));
    expect(static_cast<bool>(library->active));
    expect(!static_cast<bool>(std::ranges::any_of(
        applied->effects,
        [](const auto& effect) {
            return effect.target == "toolchain";
        })));
}};

namespace {

int run_xvm_registration_production_child_(
        const std::filesystem::path& root) {
    namespace fs = std::filesystem;

    const auto fail = [](int code, std::string_view message) {
        std::cerr << "xvm registration production child: "
                  << message << '\n';
        return code;
    };
    const auto write_text = [&](const fs::path& path,
                                std::string_view contents) {
        fs::create_directories(path.parent_path());
        std::ofstream output(path);
        output << contents;
        return output.good();
    };

    // Compare where the paths point, not how they are spelled. The test
    // builds its expectations from fs::temp_directory_path(), while Config
    // discovers the project root by walking up from the working directory.
    // On macOS the temp dir lives under /var, which is a symlink to
    // /private/var, so the two spellings differ while naming one directory.
    const auto same_dir = [](const fs::path& lhs, const fs::path& rhs) {
        std::error_code ec;
        return fs::weakly_canonical(lhs, ec) == fs::weakly_canonical(rhs, ec);
    };

    const auto home = root / "home" / ".xlings";
    const auto project = root / "project";
    const auto payload = root / "payload";
    const auto temp = root / "tmp";
    const auto projectSubos = project / ".xlings" / "subos" / "_";
    const auto globalSubos = home / "subos" / "env-scope";
    fs::create_directories(temp);
    fs::create_directories(project);
    fs::create_directories(payload / "bin");
    fs::create_directories(globalSubos);
    if (!write_text(
            home / ".xlings.json",
            R"({"activeSubos":"persisted-scope"})")
        || !write_text(
            globalSubos / ".xlings.json",
            R"({"workspace":{}})")
        || !write_text(
            project / ".xlings.json",
            R"({"workspace":{}})")) {
        return fail(2, "failed to create isolated Config fixtures");
    }

    xlings::platform::set_env_variable("HOME", (root / "home").string());
    xlings::platform::set_env_variable("XLINGS_HOME", home.string());
    xlings::platform::set_env_variable(
        "XLINGS_ACTIVE_SUBOS", "env-scope");
    xlings::platform::set_env_variable("XLINGS_PROJECT_DIR", "");
    // The child is a fresh home's global scope, whatever SubOS the test runs
    // in: an inherited XLINGS_SUBOS_MODE reads as "entered", and the entry is
    // then (correctly) left alone -- a result about the caller, not the code.
    xlings::platform::set_env_variable("XLINGS_SUBOS_MODE", "");
    xlings::platform::set_env_variable(
        "XDG_CONFIG_HOME", (root / "config").string());
    xlings::platform::set_env_variable(
        "XDG_CACHE_HOME", (root / "cache").string());
    xlings::platform::set_env_variable(
        "XDG_DATA_HOME", (root / "data").string());
    xlings::platform::set_env_variable("TMPDIR", temp.string());
    fs::current_path(project);

    constexpr std::string_view executableExtension = os::is_windows ? ".exe" : "";
    const auto bootstrap =
        home / "bin"
        / ("xlings" + std::string(executableExtension));
    if (!write_text(bootstrap, "old-bootstrap")) {
        return fail(3, "failed to seed isolated bootstrap");
    }
    fs::permissions(
        bootstrap,
        fs::perms::owner_all
            | fs::perms::group_read
            | fs::perms::group_exec
            | fs::perms::others_read
            | fs::perms::others_exec,
        fs::perm_options::replace);

    const auto write_recipe = [&](
            const fs::path& recipe,
            std::string_view target,
            std::string_view filename = {}) {
        std::ofstream output(recipe);
        output
            << "import(\"xim.libxpkg.pkginfo\")\n"
            << "import(\"xim.libxpkg.xvm\")\n"
            << "function config()\n"
            << "  xvm.add(\"" << target
            << "\", { bindir = path.join("
               "pkginfo.install_dir(), \"bin\")";
        if (!filename.empty()) {
            output << ", filename = \"" << filename << "\"";
        }
        output << " })\n  return true\nend\n";
        return output.good();
    };
    const auto run_config = [&](
            const fs::path& recipe,
            std::string name,
            std::string version,
            const fs::path& installDir,
            bool useAfterInstall,
            std::string namespaceName = {}) {
        auto executor = mcpplibs::xpkg::create_executor(recipe);
        if (!executor) {
            std::cerr << executor.error() << '\n';
            return false;
        }
        xlings::xim::PlanNode node;
        node.name = std::move(name);
        node.namespaceName = std::move(namespaceName);
        node.canonicalName = node.namespaceName.empty()
            ? node.name : node.namespaceName + ":" + node.name;
        if (!node.namespaceName.empty())
            node.storeRoot = home / "data" / "xpkgs";
        node.version = std::move(version);
        mcpplibs::xpkg::ExecutionContext context;
        context.pkg_name = node.name;
        context.version = node.version;
        context.platform = std::string(xlings::platform::os_name());
        context.arch = "x86_64";
        context.install_file = recipe;
        context.install_dir = installDir;
        context.run_dir = installDir;
        context.xpkg_dir = root / "data";
        xlings::xim::detail_::
            configure_xpkg_execution_artifact_paths_(context);
        const auto expectedSubos =
            xlings::Config::xvm_artifact_subos_dir();
        if (!same_dir(context.bin_dir, expectedSubos / "bin")
            || !same_dir(context.subos_sysrootdir, expectedSubos)) {
            std::cerr
                << "execution context does not match write scope\n";
            return false;
        }
        return xlings::xim::detail_::run_config_hook_(
            node,
            root / "data",
            *executor,
            context,
            {},
            useAfterInstall);
    };

    if (!xlings::Config::has_project_config()) {
        return fail(4, "temporary project was not selected");
    }
    if (!same_dir(xlings::Config::global_subos_dir(), globalSubos)) {
        return fail(
            5,
            "global subos root ignored XLINGS_ACTIVE_SUBOS");
    }
    if (!same_dir(xlings::Config::xvm_artifact_subos_dir(), projectSubos)) {
        return fail(
            6,
            "project metadata and artifact roots disagree");
    }

    const auto projectRecipe = root / "project-provider.lua";
    if (!write_recipe(projectRecipe, "task3b-project-tool")) {
        return fail(7, "failed to write project recipe");
    }
    if (!run_config(
            projectRecipe,
            "task3b-project-provider",
            "1.0.0",
            payload / "project",
            true)) {
        return fail(8, "project-scope config hook failed");
    }
    if (!xlings::Config::project_versions().contains(
            "task3b-project-tool")
        || !xlings::Config::workspace_mut().contains(
            "task3b-project-tool")
        || !xlings::Config::workspace_installed_mut().contains(
            "task3b-project-tool")) {
        return fail(
            9,
            "project registration did not use project metadata");
    }
    // Program shims are named after the target plus the platform's
    // executable suffix, so a bare name only exists on POSIX.
    const auto shim_name = [](std::string_view target) {
        return std::string(target) + (os::is_windows ? ".exe" : "");
    };
    if (!fs::exists(
            projectSubos / "bin" / shim_name("task3b-project-tool"))) {
        return fail(
            10,
            "project registration did not use project artifact root");
    }

    xlings::Config::set_force_global_scope(true);
    if (!same_dir(xlings::Config::xvm_artifact_subos_dir(), globalSubos)) {
        return fail(
            11,
            "force-global metadata and artifact roots disagree");
    }
    const auto selfRecipe = root / "self-provider.lua";
    if (!write_recipe(
            selfRecipe, "xlings", "xlings-real")) {
        return fail(12, "failed to write self-replace recipe");
    }
    const auto selfPayload = home / "data" / "xpkgs" / "xim-x-xlings" / "2.0.0";
    const auto selfSource =
        selfPayload / "bin"
        / ("xlings-real"
           + std::string(executableExtension));
    if (!write_text(selfSource, "new-bootstrap")) {
        return fail(13, "failed to create custom self source");
    }
    fs::permissions(
        selfSource,
        fs::perms::owner_all
            | fs::perms::group_read
            | fs::perms::group_exec
            | fs::perms::others_read
            | fs::perms::others_exec,
        fs::perm_options::replace);
    // The project's subos holds the home's entry once a hook has run there
    // (a hook runs `xlings` from its bin directory); what this step must not
    // do is change it -- the force-global registration's shim belongs to the
    // global root.
    const auto projectEntry =
        projectSubos / "bin" / ("xlings" + std::string(executableExtension));
    const auto entryState = [&] {
        std::error_code sec;
        const auto st = fs::symlink_status(projectEntry, sec);
        if (!fs::exists(st)) return std::string("absent");
        if (fs::is_symlink(st)) return "link:" + fs::read_symlink(projectEntry, sec).string();
        return "file:" + std::to_string(fs::file_size(projectEntry, sec));
    };
    const auto projectEntryBefore = entryState();
    if (!run_config(
            selfRecipe,
            "xlings",
            "2.0.0",
            selfPayload,
            true,
            "xim")) {
        return fail(14, "force-global self config hook failed");
    }
    if (!xlings::Config::global_versions().contains("xlings")
        || xlings::Config::project_versions().contains("xlings")) {
        return fail(
            15,
            "force-global registration did not use global metadata");
    }
    if (!fs::exists(
            globalSubos / "bin"
            / ("xlings" + std::string(executableExtension)))
        || entryState() != projectEntryBefore) {
        return fail(
            16,
            "force-global shim was written to the wrong artifact root");
    }
    {
        std::ifstream input(bootstrap);
        std::string contents;
        input >> contents;
        if (contents != "new-bootstrap") {
            return fail(
                17,
                "self-replace ignored final exact sourceName");
        }
    }

    xlings::Config::set_force_global_scope(false);
    auto& db = xlings::Config::versions_mut();
    auto& workspace = xlings::Config::workspace_mut();
    auto& installed =
        xlings::Config::workspace_installed_mut();
    constexpr std::string_view conflictTarget =
        "task3b-conflict-tool";
    constexpr std::string_view conflictVersion = "3.0.0";
    constexpr std::string_view removedTarget =
        "task3b-removal-sentinel";
    constexpr std::string_view removedVersion = "0.1.0";
    auto& removed =
        db[std::string(removedTarget)]
            .versions[std::string(removedVersion)];
    removed.path = "/old/payload";
    removed.kind = "program";
    removed.sourceName = std::string(removedTarget);
    removed.destinationName = std::string(removedTarget);
    workspace[std::string(removedTarget)] =
        std::string(removedVersion);
    installed[std::string(removedTarget)] = {
        std::string(removedVersion),
    };
    auto& conflict =
        db[std::string(conflictTarget)]
            .versions[std::string(conflictVersion)];
    conflict.path = "/other/payload";
    conflict.kind = "program";
    conflict.sourceName = "other-tool";
    conflict.destinationName = std::string(conflictTarget);
    conflict.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = "other-provider",
        .providerVersion = "9.0.0",
        .group = std::string(conflictTarget),
        .rootTarget = std::string(conflictTarget),
        .rootVersion = std::string(conflictVersion),
    };
    conflict.bindingMembers = {
        {std::string(conflictTarget),
         std::string(conflictVersion)},
    };
    conflict.bindingMembersDeclared = true;
    workspace[std::string(conflictTarget)] =
        std::string(conflictVersion);
    installed[std::string(conflictTarget)] = {
        std::string(conflictVersion),
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const auto conflictShim =
        projectSubos / "bin"
        / (std::string(conflictTarget)
           + std::string(executableExtension));
    const auto removalShim =
        projectSubos / "bin"
        / (std::string(removedTarget)
           + std::string(executableExtension));
    if (fs::exists(conflictShim)) {
        return fail(18, "conflict shim unexpectedly pre-exists");
    }
    if (!write_text(removalShim, "keep-removal-shim")) {
        return fail(19, "failed to seed exact removal artifact");
    }
    const auto conflictRecipe = root / "conflict-provider.lua";
    {
        std::ofstream output(conflictRecipe);
        output
            << "import(\"xim.libxpkg.pkginfo\")\n"
            << "import(\"xim.libxpkg.xvm\")\n"
            << "function config()\n"
            << "  xvm.remove(\"" << removedTarget
            << "\", \"" << removedVersion << "\")\n"
            << "  xvm.add(\"" << conflictTarget
            << "\", { bindir = path.join("
               "pkginfo.install_dir(), \"bin\") })\n"
            << "  return true\nend\n";
        if (!output.good()) {
            return fail(20, "failed to write conflict recipe");
        }
    }
    if (run_config(
            conflictRecipe,
            "task3b-conflict-provider",
            std::string(conflictVersion),
            payload / "conflict",
            true)) {
        return fail(
            21,
            "production config hook swallowed registration failure");
    }
    if (xlings::xvm::versions_to_json(db) != dbBefore
        || workspace != workspaceBefore
        || installed != installedBefore) {
        return fail(
            22,
            "late registration conflict mutated scoped metadata");
    }
    if (fs::exists(conflictShim)) {
        return fail(
            23,
            "late registration conflict ran its exact shim effect");
    }
    {
        std::ifstream input(removalShim);
        std::string contents;
        input >> contents;
        if (contents != "keep-removal-shim") {
            return fail(
                24,
                "late conflict ran candidate removal cleanup");
        }
    }

    return 0;
}

}  // namespace

Suite XimXvmProductionPathTest__UsesMatchingScopedArtifactsAndSuppressesFailedEffects{"XimXvmProductionPathTest.UsesMatchingScopedArtifactsAndSuppressesFailedEffects", [] {
    namespace fs = std::filesystem;
    const auto root =
        fs::temp_directory_path()
        / std::format(
            "xlings-task3b-production-{}",
            std::chrono::steady_clock::now()
                .time_since_epoch()
                .count());
    fs::remove_all(root);
    fs::create_directories(root);
    std::string command;
    for (const auto& word : child_command("xvm-registration-production-child", std::vector<std::string>{root.string()}))
        command += (command.empty() ? "" : " ") + xlings::platform::shell_quote(word);
    if constexpr (os::is_windows) command = "\"" + command + "\"";
    auto child = xlings::platform::spawn_command(command);
    expect(fatal(gt(child.pid, 0)));
    auto [status, output] = xlings::platform::wait_or_kill(
        child, nullptr, std::chrono::seconds{30});
    expect(eq(status, 0)) << output;
    std::error_code ec;
    fs::remove_all(root, ec);
}};

Suite XimXvmRemovalAdapterTest__PreSnapshotsUninstallSelectionForLaterVersionlessHookOps{"XimXvmRemovalAdapterTest.PreSnapshotsUninstallSelectionForLaterVersionlessHookOps", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:15.1.0"}},
        {"cc", {"repo-a:gcc-15.1.0"}},
    };

    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, {}, "repo-a:toolchain", "15.1.0",
        "toolchain", "repo-a:15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    const std::vector<mcpplibs::xpkg::XvmOp> hookOperations{
        {
            .op = "remove",
            .name = "cc",
        },
    };

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, hookOperations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:gcc-15.1.0"));
    expect(eq(result->removed[1].target, "toolchain"));
    expect(eq(result->removed[1].version, "repo-a:15.1.0"));
    expect(!static_cast<bool>(db.contains("toolchain")));
    expect(!static_cast<bool>(db.contains("cc")));
}};

Suite XimXvmRemovalAdapterTest__AuthoritativePurgeRemovesSnapshotWhenHookHasNoRemoveOps{"XimXvmRemovalAdapterTest.AuthoritativePurgeRemovesSnapshotWhenHookHasNoRemoveOps", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:15.1.0"}},
        {"cc", {"repo-a:gcc-15.1.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> hookOperations;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, hookOperations,
        "repo-a:toolchain", "15.1.0",
        "toolchain", "repo-a:15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, hookOperations, *context,
        xlings::xvm::RemovalBatchOptions{
            .purgeSelection = true,
        });

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(eq(result->removed.size(), 2u));
    expect(!static_cast<bool>(db.contains("toolchain")));
    expect(!static_cast<bool>(db.contains("cc")));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));
}};

Suite XimXvmRemovalAdapterTest__OperationsOnlyKeepsProviderSnapshotWhenConfigHookHasNoRemoveOps{"XimXvmRemovalAdapterTest.OperationsOnlyKeepsProviderSnapshotWhenConfigHookHasNoRemoveOps", [] {
    xlings::xvm::VersionDB db;
    const auto group = make_binding_group_ref(
        "repo-a:toolchain", "15.1.0", "compiler",
        "toolchain", "repo-a:15.1.0");
    auto& root = add_provider_group_member(
        db, "toolchain", "repo-a:15.1.0", group, "group");
    root.bindingMembers = {
        {"cc", "repo-a:gcc-15.1.0"},
        {"toolchain", "repo-a:15.1.0"},
    };
    add_provider_group_member(
        db, "cc", "repo-a:gcc-15.1.0", group,
        "program", "cc-15", "cc");
    xlings::xvm::Workspace workspace{
        {"toolchain", "repo-a:15.1.0"},
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"toolchain", {"repo-a:15.1.0"}},
        {"cc", {"repo-a:gcc-15.1.0"}},
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;
    const std::vector<mcpplibs::xpkg::XvmOp> configOperations;
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, configOperations,
        "repo-a:toolchain", "15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(fatal(static_cast<bool>(context->hasSelection)));

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, configOperations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(static_cast<bool>(result->removed.empty()));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XimXvmRemovalAdapterTest__PreSnapshotsConfigSelectionFromActiveRemovalTarget{"XimXvmRemovalAdapterTest.PreSnapshotsConfigSelectionFromActiveRemovalTarget", [] {
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, "toolchain", "15.1.0", "/pkg/toolchain",
        "program", "", "", "repo-a");
    xlings::xvm::add_version(
        db, "cc", "gcc-15.1.0", "/pkg/toolchain",
        "program", "cc-15", "cc", "repo-a",
        "toolchain@15.1.0");
    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:gcc-15.1.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-a:gcc-15.1.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = "cc",
        },
    };

    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations, "repo-a:toolchain", "15.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 2u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:gcc-15.1.0"));
    expect(eq(result->removed[1].target, "toolchain"));
    expect(eq(result->removed[1].version, "repo-a:15.1.0"));
    expect(!static_cast<bool>(db.contains("toolchain")));
    expect(!static_cast<bool>(db.contains("cc")));
    expect(static_cast<bool>(workspace.empty()));
    expect(static_cast<bool>(installed.empty()));

    xlings::xvm::VersionDB singletonDb;
    singletonDb["base"].versions["repo-a:1.0.0"].kind = "subos-base";
    xlings::xvm::Workspace singletonWorkspace{
        {"base", "repo-a:1.0.0"},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> singletonOperations{
        {
            .op = "remove",
            .name = "base",
        },
    };
    auto singletonContext = xlings::xim::snapshot_xpkg_removal_context(
        singletonDb, singletonWorkspace, singletonOperations,
        "repo-a:base", "1.0.0");

    expect(fatal(static_cast<bool>(singletonContext.has_value())))
        << singletonContext.error().message;
    expect(eq(singletonContext->members.at("base"), "repo-a:1.0.0"));
}};

Suite XimXvmRemovalAdapterTest__LegacyPreferredSelectionCannotAuthorizeCanonicalRemoveAll{"XimXvmRemovalAdapterTest.LegacyPreferredSelectionCannotAuthorizeCanonicalRemoveAll", [] {
    xlings::xvm::VersionDB db;
    auto& legacy = db["cc"].versions["legacy:0.9.0"];
    legacy.path = "/pkg/legacy";
    legacy.kind = "program";
    legacy.sourceName = "cc-legacy";
    legacy.destinationName = "cc";

    const auto canonicalGroup = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "compiler",
        "cc", "repo-a:1.0.0");
    auto& canonical = add_provider_group_member(
        db, "cc", "repo-a:1.0.0", canonicalGroup, "group");
    canonical.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
    };

    xlings::xvm::Workspace workspace{
        {"cc", "legacy:0.9.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"legacy:0.9.0", "repo-a:1.0.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove_all",
            .name = "cc",
        },
    };
    const auto dbBefore = xlings::xvm::versions_to_json(db);
    const auto workspaceBefore = workspace;
    const auto installedBefore = installed;

    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        "repo-a:provider", "1.0.0",
        "cc", "legacy:0.9.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(static_cast<bool>(context->provider.empty()));
    expect(eq(context->members.at("cc"), "legacy:0.9.0"));

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, *context);

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::ProviderRequired));
    expect(eq(xlings::xvm::versions_to_json(db), dbBefore));
    expect(eq(workspace, workspaceBefore));
    expect(eq(installed, installedBefore));
}};

Suite XimXvmRemovalAdapterTest__TransportsRemoveAllAsDistinctOperation{"XimXvmRemovalAdapterTest.TransportsRemoveAllAsDistinctOperation", [] {
    xlings::xvm::VersionDB db;
    const auto groupA = make_binding_group_ref(
        "repo-a:provider", "1.0.0", "group-a",
        "cc", "repo-a:1.0.0");
    auto& providerA = add_provider_group_member(
        db, "cc", "repo-a:1.0.0", groupA, "group");
    providerA.bindingMembers = {
        {"cc", "repo-a:1.0.0"},
    };
    const auto groupB = make_binding_group_ref(
        "repo-b:provider", "2.0.0", "group-b",
        "cc", "repo-b:2.0.0");
    auto& providerB = add_provider_group_member(
        db, "cc", "repo-b:2.0.0", groupB, "group");
    providerB.bindingMembers = {
        {"cc", "repo-b:2.0.0"},
    };
    xlings::xvm::Workspace workspace{
        {"cc", "repo-a:1.0.0"},
    };
    xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"repo-b:2.0.0", "repo-a:1.0.0"}},
    };
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove_all",
            .name = "cc",
        },
    };
    auto context = xlings::xim::snapshot_xpkg_removal_context(
        db, workspace, operations,
        "repo-a:provider", "1.0.0",
        "cc", "repo-a:1.0.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->provider, "repo-a:provider"));

    auto result = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, *context);

    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;
    expect(fatal(eq(result->removed.size(), 1u)));
    expect(eq(result->removed[0].target, "cc"));
    expect(eq(result->removed[0].version, "repo-a:1.0.0"));
    expect(fatal(static_cast<bool>(db.contains("cc"))));
    expect(eq(db.at("cc").versions.size(), 1u));
    expect(static_cast<bool>(db.at("cc").versions.contains("repo-b:2.0.0")));
    expect(eq(workspace.at("cc"), "repo-b:2.0.0"));
}};

Suite XimXvmRemovalArtifactTest__RemovesExactLibraryDestinationBeforeReplacement{"XimXvmRemovalArtifactTest.RemovesExactLibraryDestinationBeforeReplacement", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-artifact-{}", nonce);
    const auto binDir = testRoot / "bin";
    const auto libDir = testRoot / "lib";
    const auto oldPayload = testRoot / "old";
    const auto newPayload = testRoot / "new";
    const auto unrelatedPayload = testRoot / "unrelated";
    fs::create_directories(binDir);
    fs::create_directories(libDir);
    fs::create_directories(oldPayload);
    fs::create_directories(newPayload);
    fs::create_directories(unrelatedPayload);

    const auto target = std::string{"compiler-runtime"};
    const auto destinationName = std::string{"libcompiler.so"};
    const auto oldSource = oldPayload / destinationName;
    const auto newSource = newPayload / destinationName;
    const auto unrelatedSource = unrelatedPayload / target;
    xlings::platform::write_string_to_file(
        oldSource.string(), "OLD");
    xlings::platform::write_string_to_file(
        newSource.string(), "NEW");
    xlings::platform::write_string_to_file(
        unrelatedSource.string(), "SENTINEL");
    xlings::xvm::place_library(
        (oldPayload / destinationName).string(), destinationName, libDir);
    xlings::xvm::place_library(
        (unrelatedPayload / target).string(), target, libDir);

    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(
        db, target, "repo-a:1.0.0", oldPayload.string(),
        "lib", destinationName);
    const auto dbBefore = db;
    expect(fatal(eq(dbBefore.at(target)
            .versions.at("repo-a:1.0.0").destinationName, destinationName)));
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {
            .op = "remove",
            .name = target,
            .version = "repo-a:1.0.0",
        },
    };
    auto removalResult = xlings::xim::apply_xpkg_removal_operations(
        db, workspace, installed, operations, {});
    expect(fatal(static_cast<bool>(removalResult.has_value())))
        << removalResult.error().message;

    const std::vector<xlings::xvm::materialize::AssetClaim> claims{
        {oldSource, libDir / destinationName}};
    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_library_artifacts(
        libDir, dbBefore, db, *removalResult, claims))));

    expect(!static_cast<bool>(fs::exists(libDir / destinationName)));
    expect(fatal(static_cast<bool>(fs::exists(libDir / target))));
    expect(eq(xlings::platform::read_file_to_string(
            (libDir / target).string()), "SENTINEL"));

    xlings::xvm::add_version(
        db, target, "repo-a:2.0.0", newPayload.string(),
        "lib", destinationName);
    xlings::xvm::place_library(
        (newPayload / destinationName).string(), destinationName, libDir);
    expect(fatal(static_cast<bool>(fs::exists(libDir / destinationName))));
    expect(eq(xlings::platform::read_file_to_string(
            (libDir / destinationName).string()), "NEW"));
    expect(eq(xlings::platform::read_file_to_string(
            (libDir / target).string()), "SENTINEL"));

    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

Suite XimXvmRemovalArtifactTest__UsesLegacyLibraryFilenameWhenVersionDestinationIsMissing{"XimXvmRemovalArtifactTest.UsesLegacyLibraryFilenameWhenVersionDestinationIsMissing", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-legacy-lib-{}", nonce);
    const auto sourceDir = testRoot / "source";
    const auto libDir = testRoot / "lib";
    const auto filename = std::string{"liblegacy.so"};
    fs::create_directories(sourceDir);
    xlings::platform::write_string_to_file(
        (sourceDir / filename).string(), "LEGACY");
    xlings::xvm::place_library(
        (sourceDir / filename).string(), filename, libDir);

    xlings::xvm::VersionDB dbBefore;
    auto& info = dbBefore["legacy-runtime"];
    info.type = "lib";
    info.filename = filename;
    auto& version = info.versions["1.0.0"];
    version.path = sourceDir.string();
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = "legacy-runtime",
                .version = "1.0.0",
            },
        },
    };

    const std::vector<xlings::xvm::materialize::AssetClaim> claims{
        {sourceDir / filename, libDir / filename}};
    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_library_artifacts(
        libDir, dbBefore, {}, removalResult, claims))));

    expect(!static_cast<bool>(fs::exists(libDir / filename)));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

Suite XimXvmRemovalArtifactTest__KeepsDestinationOwnedBySurvivingLibraryVersion{"XimXvmRemovalArtifactTest.KeepsDestinationOwnedBySurvivingLibraryVersion", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-surviving-lib-{}", nonce);
    const auto sourceDir = testRoot / "source";
    const auto libDir = testRoot / "lib";
    const auto target = std::string{"compiler-runtime"};
    const auto filename = std::string{"libcompiler.so"};
    fs::create_directories(sourceDir);
    xlings::platform::write_string_to_file(
        (sourceDir / filename).string(), "SURVIVOR");
    xlings::xvm::place_library(
        (sourceDir / filename).string(), filename, libDir);

    xlings::xvm::VersionDB dbBefore;
    xlings::xvm::add_version(
        dbBefore, target, "1.0.0", "/old",
        "lib", filename);
    xlings::xvm::add_version(
        dbBefore, target, "2.0.0", sourceDir.string(),
        "lib", filename);
    auto currentDb = dbBefore;
    currentDb.at(target).versions.erase("1.0.0");
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = target,
                .version = "1.0.0",
            },
        },
    };

    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_library_artifacts(
        libDir, dbBefore, currentDb, removalResult))));

    expect(fatal(static_cast<bool>(fs::exists(libDir / filename))));
    expect(eq(xlings::platform::read_file_to_string(
            (libDir / filename).string()), "SURVIVOR"));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

Suite XimXvmRemovalArtifactTest__KeepsProgramShimWhenUsableVersionSurvives{"XimXvmRemovalArtifactTest.KeepsProgramShimWhenUsableVersionSurvives", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-surviving-shim-{}", nonce);
    const auto binDir = testRoot / "bin";
    fs::create_directories(binDir);
    const auto shim = binDir / (os::is_windows ? "cc.exe" : "cc");
    xlings::platform::write_string_to_file(shim.string(), "SHIM");

    xlings::xvm::VersionDB dbBefore;
    xlings::xvm::add_version(
        dbBefore, "cc", "1.0.0", "/old", "program", "cc");
    xlings::xvm::add_version(
        dbBefore, "cc", "2.0.0", "/new", "program", "cc");
    auto currentDb = dbBefore;
    currentDb.at("cc").versions.erase("1.0.0");
    const xlings::xvm::WorkspaceInstalled installed{
        {"cc", {"2.0.0"}},
    };
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = "cc",
                .version = "1.0.0",
            },
        },
    };

    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_program_artifacts(
        binDir, dbBefore, currentDb, installed, removalResult))));

    expect(static_cast<bool>(fs::exists(shim)));
    expect(eq(xlings::platform::read_file_to_string(shim.string()), "SHIM"));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

Suite XimXvmRemovalArtifactTest__VirtualGroupNeverOwnsSameNamedProgramShim{"XimXvmRemovalArtifactTest.VirtualGroupNeverOwnsSameNamedProgramShim", [] {
    namespace fs = std::filesystem;
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto testRoot = fs::temp_directory_path()
        / std::format("xlings-xvm-removal-group-shim-{}", nonce);
    const auto binDir = testRoot / "bin";
    fs::create_directories(binDir);
    const auto shim = binDir / (os::is_windows ? "toolchain.exe" : "toolchain");
    xlings::platform::write_string_to_file(shim.string(), "UNRELATED");

    xlings::xvm::VersionDB dbBefore;
    auto& info = dbBefore["toolchain"];
    info.type = "program";
    auto& version = info.versions["1.0.0"];
    version.kind = "group";
    const xlings::xvm::RemovalBatchResult removalResult{
        .removed = {
            {
                .target = "toolchain",
                .version = "1.0.0",
            },
        },
    };

    expect(fatal(static_cast<bool>(xlings::xim::cleanup_removed_xvm_program_artifacts(
        binDir, dbBefore, {}, {}, removalResult))));

    expect(static_cast<bool>(fs::exists(shim)));
    expect(eq(xlings::platform::read_file_to_string(shim.string()), "UNRELATED"));
    std::error_code ec;
    fs::remove_all(testRoot, ec);
}};

Suite XvmDbTest__AddVersionWithBindingNamespaced{"XvmDbTest.AddVersionWithBindingNamespaced", [] {
    xlings::xvm::VersionDB db;

    // Simulate a non-primary repo with namespace
    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15", "program", "", "", "xim");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "xim", "xim-gnu-gcc@15.1.0");

    // Verify namespaced version keys in bindings
    auto* parent = xlings::xvm::get_vinfo(db, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(fatal(static_cast<bool>(parent->bindings.contains("gcc"))));
    expect(eq(parent->bindings.at("gcc").at("xim:15.1.0"), "xim:15.1.0"));

    auto* gcc_info = xlings::xvm::get_vinfo(db, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("xim:15.1.0"), "xim:15.1.0"));
}};

Suite XvmDbTest__BindingTreeTraversal{"XvmDbTest.BindingTreeTraversal", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "gcc-ar", "gcc-15.1.0", "/pkg/gcc-15", "program", "gcc-ar", "gcc-ar", "", "xim-gnu-gcc@15.1.0");

    auto selection =
        xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0");

    expect(fatal(static_cast<bool>(selection.has_value()))) << selection.error().message;
    expect(eq(selection->source, xlings::xvm::BindingSource::LegacyGraph));
    expect(eq(selection->members, (std::map<std::string, std::string>{
                  {"g++", "15.1.0"},
                  {"gcc", "15.1.0"},
                  {"gcc-ar", "gcc-15.1.0"},
                  {"xim-gnu-gcc", "15.1.0"},
              })));
}};

Suite XvmDbTest__BindingJsonRoundTrip{"XvmDbTest.BindingJsonRoundTrip", [] {
    xlings::xvm::VersionDB db;

    xlings::xvm::add_version(db, "xim-gnu-gcc", "15.1.0", "/pkg/gcc-15");
    xlings::xvm::add_version(db, "gcc", "15.1.0", "/pkg/gcc-15", "program", "gcc", "gcc", "", "xim-gnu-gcc@15.1.0");
    xlings::xvm::add_version(db, "g++", "15.1.0", "/pkg/gcc-15", "program", "g++", "g++", "", "xim-gnu-gcc@15.1.0");

    // Serialize and deserialize
    auto j = xlings::xvm::versions_to_json(db);
    auto restored = xlings::xvm::versions_from_json(j);

    // Verify bindings survived round-trip
    auto* parent = xlings::xvm::get_vinfo(restored, "xim-gnu-gcc");
    expect(fatal(ne(parent, nullptr)));
    expect(eq(parent->bindings.at("gcc").at("15.1.0"), "15.1.0"));
    expect(eq(parent->bindings.at("g++").at("15.1.0"), "15.1.0"));

    auto* gcc_info = xlings::xvm::get_vinfo(restored, "gcc");
    expect(fatal(ne(gcc_info, nullptr)));
    expect(eq(gcc_info->bindings.at("xim-gnu-gcc").at("15.1.0"), "15.1.0"));
}};

// ============================================================
// A declared file asset must resolve as an effect
//
// resolve_xpkg_filesystem_effect compared the entry's kind against exactly
// two spellings -- "program" for a shim, "lib" for everything else -- so a
// FileAsset effect was matched against "lib" and never resolved. Every
// package declaring one logged "validated xvm effect target disappeared or
// changed kind" on a perfectly correct install, and the FileAsset branch of
// the caller, including its active gate, was unreachable.
//
// Only a real recipe declaring an asset surfaced it: the assets still land,
// because the activation pass places them by a different route.
// ============================================================
Suite XimXvmFileAssetEffect__ResolvesInsteadOfWarningAboutAChangedKind{"XimXvmFileAssetEffect.ResolvesInsteadOfWarningAboutAChangedKind", [] {
    xlings::xvm::VersionDB db;
    auto& info = db["demo.files.1"];
    info.type = "files";
    auto& data = info.versions["1.0.0"];
    data.kind = "files";
    data.path = "/pkg/demo/1.0.0";
    data.fileSrc = "include/demo.h";
    data.fileDst = "usr/include/demo.h";
    const xlings::xvm::Workspace workspace{{"demo.files.1", "1.0.0"}};

    const xlings::xim::XpkgFilesystemEffect effect{
        .kind = xlings::xim::XpkgFilesystemEffectKind::FileAsset,
        .target = "demo.files.1",
        .version = "1.0.0",
    };

    auto resolved =
        xlings::xim::resolve_xpkg_filesystem_effect(db, workspace, effect);
    expect(fatal(static_cast<bool>(resolved.has_value())))
        << "a declared file asset did not resolve -- this is the warning on "
           "an install that is actually fine";
    expect(eq(resolved->kind, xlings::xim::XpkgFilesystemEffectKind::FileAsset));
    expect(eq(resolved->target, "demo.files.1"));
    // The active gate is what the caller reads to decide whether to place
    // the asset; it was unreachable while this resolved to nullopt.
    expect(static_cast<bool>(resolved->active));
}};

Suite XimXvmFileAssetEffect__StillRefusesWhenTheEntryIsNotAFileAsset{"XimXvmFileAssetEffect.StillRefusesWhenTheEntryIsNotAFileAsset", [] {
    // The kind check has to keep rejecting a mismatch; widening it to three
    // spellings must not turn it into "anything goes".
    xlings::xvm::VersionDB db;
    db["demo.files.1"].type = "program";
    db["demo.files.1"].versions["1.0.0"].kind = "program";
    db["demo.files.1"].versions["1.0.0"].path = "/pkg/demo/1.0.0/bin";

    const xlings::xim::XpkgFilesystemEffect effect{
        .kind = xlings::xim::XpkgFilesystemEffectKind::FileAsset,
        .target = "demo.files.1",
        .version = "1.0.0",
    };
    expect(!static_cast<bool>(xlings::xim::resolve_xpkg_filesystem_effect(db, {}, effect)
            .has_value()));
}};

// ============================================================
// A dangling edge must not make a package unremovable
//
// Reported from the field: on a real installation `use gcc 15` refused with
// xvm-binding-version-missing, and `remove gcc 15` refused with the same
// error from the removal path -- so the user could neither switch nor take
// the package out. A dead end with no command that leads out of it.
//
// Removal does not need the release to resolve. Taking something out needs
// no understanding of what put it in, which is the same reason removal sits
// outside the xpackage spec gate.
// ============================================================
Suite XvmRemovalDangling__RemovalFallsBackToTheNamedEntry{"XvmRemovalDangling.RemovalFallsBackToTheNamedEntry", [] {
    // gcc@15.1.0 bound to an anchor registered only at 16.1.0 -- the shape
    // found on a real machine.
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["15.1.0"].path = "/pkg/gcc/15.1.0/bin";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["xim-gnu-gcc"].type = "program";
    db["xim-gnu-gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0";
    db["gcc"].bindings["xim-gnu-gcc"]["15.1.0"] = "15.1.0";   // dangling

    // Precondition: the release genuinely does not resolve, so the fallback
    // is what is under test rather than a happy path.
    expect(fatal(!static_cast<bool>(xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0")
            .has_value())));

    auto context =
        xlings::xvm::snapshot_removal_context(db, "gcc", "15.1.0");
    expect(fatal(static_cast<bool>(context.has_value())))
        << "removal refused, leaving the package unremovable: "
        << context.error().message;
    expect(fatal(eq(context->members.size(), 1u)));
    expect(eq(context->members.at("gcc"), "15.1.0"));
}};

Suite XvmRemovalDangling__AResolvableReleaseStillRemovesEveryMember{"XvmRemovalDangling.AResolvableReleaseStillRemovesEveryMember", [] {
    // The fallback must not swallow the normal case: when the release does
    // resolve, removal still takes the whole thing.
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0/bin";
    db["xim-gnu-gcc"].type = "program";
    db["xim-gnu-gcc"].versions["16.1.0"].path = "/pkg/gcc/16.1.0";
    db["gcc"].bindings["xim-gnu-gcc"]["16.1.0"] = "16.1.0";
    db["xim-gnu-gcc"].bindings["gcc"]["16.1.0"] = "16.1.0";

    auto context =
        xlings::xvm::snapshot_removal_context(db, "gcc", "16.1.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    expect(eq(context->members.size(), 2u));
    expect(eq(context->members.at("xim-gnu-gcc"), "16.1.0"));
}};

// ============================================================

// The production-path test re-executes this binary; the child mode has to

// ── group normalization (P2.1) ─────────────────────────────────────────
//
// Three on-disk forms describe the same thing, and all three are live: a
// real installation on 2026-07-27 carried 62 `bindingGroup` entries, 7
// `bindingMembers` and 221 targets with legacy edges in one file. These
// assert they normalize to one in-memory table.

namespace {

xlings::xvm::VData make_group_root_(const std::string& provider,
                                    const std::string& providerVersion,
                                    const std::string& group,
                                    const std::string& rootTarget,
                                    const std::string& rootVersion,
                                    std::map<std::string, std::string> members) {
    xlings::xvm::VData d;
    d.bindingGroup = xlings::xvm::BindingGroupRef{
        .provider = provider, .providerVersion = providerVersion,
        .group = group, .rootTarget = rootTarget, .rootVersion = rootVersion};
    d.bindingMembers = std::move(members);
    d.bindingMembersDeclared = true;
    return d;
}

} // namespace

Suite XvmGroupNormalize__RootManifestBecomesOneGroup{"XvmGroupNormalize.RootManifestBecomesOneGroup", [] {
    xlings::xvm::VersionDB db;
    db["gcc"].type = "program";
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}, {"libstdc++.so.6", "15.1.0"}});
    db["g++"].type = "program";
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    const auto& g = table.begin()->second;
    expect(eq(g.id, "gcc@15.1.0/toolchain"));
    expect(eq(g.provider, "gcc"));
    expect(eq(g.origin, "root-manifest"));
    expect(eq(g.members.size(), 3u));
    expect(eq(g.members.at("g++"), "15.1.0"));
}};

Suite XvmGroupNormalize__RootIsAMemberEvenIfManifestOmitsIt{"XvmGroupNormalize.RootIsAMemberEvenIfManifestOmitsIt", [] {
    // Under the old model this omission was RootMissingFromManifest. Holding
    // the manifest is itself proof of membership, so it is no longer an error.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"g++", "15.1.0"}});

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    expect(eq(table.begin()->second.members.at("gcc"), "15.1.0"));
}};

Suite XvmGroupNormalize__LegacyEdgesBecomeOneGroup{"XvmGroupNormalize.LegacyEdgesBecomeOneGroup", [] {
    // <= 0.4.69 star edges. bindings[version][peer] = peerVersion.
    // bindings[peerTarget][ownVersion] = peerVersion -- peer first. db.cppm
    // writes both directions of every edge, which is why a transposed reading
    // still walks something and still looks plausible.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = xlings::xvm::VData{};
    db["gcc"].bindings["g++"]["15.1.0"] = "15.1.0";
    db["gcc"].bindings["cpp"]["15.1.0"] = "15.1.0";
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};
    db["g++"].bindings["gcc"]["15.1.0"] = "15.1.0";
    db["cpp"].versions["15.1.0"] = xlings::xvm::VData{};
    db["cpp"].bindings["gcc"]["15.1.0"] = "15.1.0";

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    const auto& g = table.begin()->second;
    expect(eq(g.origin, "legacy-edges"));
    expect(eq(g.members.size(), 3u));
    expect(static_cast<bool>(g.members.contains("cpp")));
}};

Suite XvmGroupNormalize__LegacyComponentIdIsStableAcrossInsertionOrder{"XvmGroupNormalize.LegacyComponentIdIsStableAcrossInsertionOrder", [] {
    // The id must not depend on which member the walk happened to start from,
    // or the same component would get a different name on the next load.
    auto build = [](bool reversed) {
        xlings::xvm::VersionDB db;
        db["aaa"].versions["1"] = xlings::xvm::VData{};
        db["zzz"].versions["1"] = xlings::xvm::VData{};
        if (reversed) {
            db["zzz"].bindings["aaa"]["1"] = "1";
        } else {
            db["aaa"].bindings["zzz"]["1"] = "1";
        }
        return xlings::xvm::normalize_binding_groups(db);
    };
    auto a = build(false);
    auto b = build(true);
    expect(fatal(eq(a.size(), 1u)));
    expect(fatal(eq(b.size(), 1u)));
    expect(eq(a.begin()->first, b.begin()->first));
}};

Suite XvmGroupNormalize__NewerFormWinsOverLegacyRemnant{"XvmGroupNormalize.NewerFormWinsOverLegacyRemnant", [] {
    // An upgraded client rewrote the group in the newer form but the old
    // pairwise edges are still in the file. That is one group, not two.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db["gcc"].bindings["g++"]["15.1.0"] = "15.1.0";
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};
    db["g++"].bindings["gcc"]["15.1.0"] = "15.1.0";

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    expect(eq(table.begin()->second.origin, "root-manifest"));
}};

Suite XvmGroupNormalize__LoneEdgeIsNotAGroup{"XvmGroupNormalize.LoneEdgeIsNotAGroup", [] {
    xlings::xvm::VersionDB db;
    db["solo"].versions["1"] = xlings::xvm::VData{};
    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(static_cast<bool>(table.empty()));
}};

Suite XvmGroupNormalize__FindLocatesMemberByExactVersion{"XvmGroupNormalize.FindLocatesMemberByExactVersion", [] {
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0",
        {{"gcc", "15.1.0"}, {"g++", "15.1.0"}});
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(ne(xlings::xvm::find_binding_group(table, "g++", "15.1.0"), nullptr));
    // A different version of a member name is not in the group.
    expect(eq(xlings::xvm::find_binding_group(table, "g++", "14.0.0"), nullptr));
}};

Suite XvmGroupNormalize__TwoEntriesClaimingOneIdentityUnionRatherThanRace{"XvmGroupNormalize.TwoEntriesClaimingOneIdentityUnionRatherThanRace", [] {
    // Drift the top-level table exists to expose: keeping only whichever the
    // map iterated to first would hide half the evidence.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0", {{"g++", "15.1.0"}});
    db["clang"].versions["20.0.0"] = make_group_root_(
        "gcc", "15.1.0", "toolchain", "gcc", "15.1.0", {{"lld", "20.0.0"}});

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(fatal(eq(table.size(), 1u)));
    const auto& m = table.begin()->second.members;
    expect(static_cast<bool>(m.contains("g++")));
    expect(static_cast<bool>(m.contains("lld")));
}};



Suite XvmGroupNormalize__TransposedEdgeNestingDoesNotFormAGroup{"XvmGroupNormalize.TransposedEdgeNestingDoesNotFormAGroup", [] {
    // Guard against the misreading that made all of the above pass while the
    // walk was wrong: with the levels swapped, "g++" is read as a version and
    // "15.1.0" as a peer target, so nothing real is reachable.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = xlings::xvm::VData{};
    db["g++"].versions["15.1.0"] = xlings::xvm::VData{};
    db["gcc"].bindings["15.1.0"]["g++"] = "15.1.0";   // transposed on purpose

    auto table = xlings::xvm::normalize_binding_groups(db);
    for (const auto& [id, g] : table) {
        expect(!static_cast<bool>(g.members.contains("g++")))
            << "transposed nesting must not resolve g++ as a member (" << id << ")";
    }
}};



Suite XvmGroupNormalize__TableAndResolverDivergeOnAOneDirectionalEdge{"XvmGroupNormalize.TableAndResolverDivergeOnAOneDirectionalEdge", [] {
    // Documented divergence, not a fix. Shape from a real database on
    // 2026-07-27:
    //     xim-musl-gnu-gcc.bindings["gcc"]["15.1.0-musl"] = "15.1.0-musl"
    //     gcc.bindings                                     -- no reverse edge
    // Both versions exist. `xlings use gcc 15.1.0-musl` is refused with
    // "legacy binding source version is missing".
    //
    // The component walk does not depend on which direction survived, so the
    // table sees a group where the resolver sees nothing. It is deliberately
    // NOT wired into resolution: a half-edge is equally readable as a stale
    // remnant of a binding a later registration removed (registration does
    // rewrite edges -- see ReplacesCurrentExactEdgesAndPreservesAnotherVersion),
    // and accepting it would resurrect the removed relationship. Four tests
    // in this file pin the refusal; they are the contract, and the state
    // alone cannot distinguish the two readings.
    //
    // Pinned so that when P2.2 makes the table load-bearing, this divergence
    // has to be decided rather than inherited.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0-musl"] = xlings::xvm::VData{};
    db["xim-musl-gnu-gcc"].versions["15.1.0-musl"] = xlings::xvm::VData{};
    db["xim-musl-gnu-gcc"].bindings["gcc"]["15.1.0-musl"] = "15.1.0-musl";

    auto sel = xlings::xvm::resolve_binding_selection(db, "gcc", "15.1.0-musl");
    expect(!static_cast<bool>(sel.has_value())) << "the resolver's refusal is the contract";

    auto table = xlings::xvm::normalize_binding_groups(db);
    const auto* g = xlings::xvm::find_binding_group(table, "gcc", "15.1.0-musl");
    expect(fatal(ne(g, nullptr)));
    expect(eq(g->members.size(), 2u));
}};

Suite XvmGroupNormalize__APeerAtAnUnregisteredVersionIsNotAMember{"XvmGroupNormalize.APeerAtAnUnregisteredVersionIsNotAMember", [] {
    // The other shape that looks like a broken edge, and must NOT become a
    // group: gcc@15.1.0 points at xim-gnu-gcc@15.1.0, which is registered
    // only at 16.1.0. The edge names something nobody can switch to, so a
    // group built around it would have a hole -- and a `use` that "succeeds"
    // onto a version that does not exist is worse than the refusal. See
    // XvmDanglingEdge in test_xvm_doctor.cpp, which pins the repair path.
    xlings::xvm::VersionDB db;
    db["gcc"].versions["15.1.0"] = xlings::xvm::VData{};
    db["gcc"].versions["16.1.0"] = xlings::xvm::VData{};
    db["xim-gnu-gcc"].versions["16.1.0"] = xlings::xvm::VData{};
    db["gcc"].bindings["xim-gnu-gcc"]["15.1.0"] = "15.1.0";  // dangling
    db["gcc"].bindings["xim-gnu-gcc"]["16.1.0"] = "16.1.0";  // fine
    db["xim-gnu-gcc"].bindings["gcc"]["16.1.0"] = "16.1.0";

    auto table = xlings::xvm::normalize_binding_groups(db);
    expect(eq(xlings::xvm::find_binding_group(table, "gcc", "15.1.0"), nullptr))
        << "a dangling edge must not produce a group";
    const auto* good = xlings::xvm::find_binding_group(table, "gcc", "16.1.0");
    expect(fatal(ne(good, nullptr))) << "the sound edge must still produce one";
    expect(eq(good->members.size(), 2u));
}};


// live in the same translation unit as the function it calls.
child xvm_registration_production_child{"xvm-registration-production-child", [](std::vector<std::string> args) {
    if (args.size() != 1) return 64;
    return run_xvm_registration_production_child_(args[0].c_str());
}};

// ── Version-key identity ─────────────────────────────────────────────
//
// The spelling of a version key is decided once, by identity, and every
// reader/writer honours the spelling on disk. Lives in this TU for the reason
// at the top of the file: the fixtures below build a VersionDB from
// namespace-scope helpers, which is exactly the shape that ICEs GCC 16 in a
// TU of its own (measured 2026-09-02: "failed to load pendings for
// 'std::map'", blaming xvm.commands).
//
// Measured on a real home on 2026-09-02: the default index's entry had been
// moved out of `index_repos[0]`, the spelling verdict followed it, and the
// same package keyed its versions two ways on one machine. 767 targets could
// no longer be removed, 10 could no longer be installed, 240 versions were
// registered twice and `use` landed on the wrong record.
// .agents/docs/2026-09-02-version-key-namespace-flip-plan.md

namespace {

namespace fx = xlings::xvm;

constexpr std::string_view kFlipPerlPayload =
    "/home/u/.xlings/data/xpkgs/xim-x-perl/5.44.0";
constexpr std::string_view kFlipClaudePayload =
    "/home/u/.xlings/data/xpkgs/xim-x-claude/2.1.222";

// The measured shape: an owner-less record from before providers were
// recorded, and the owned one a later install wrote beside it, both naming
// the same payload directory.
fx::VersionDB flip_twin_home() {
    fx::VersionDB db;
    auto& perl = db["perl"];
    perl.type = "program";
    perl.filename = "perl";
    fx::VData legacy;
    legacy.path = std::string(kFlipPerlPayload) + "/bin";
    perl.versions["5.44.0"] = legacy;
    fx::VData owned = legacy;
    owned.kind = "program";
    owned.sourceName = "perl";
    owned.destinationName = "perl";
    owned.bindingGroup = fx::BindingGroupRef{
        .provider = "xim:perl",
        .providerVersion = "5.44.0",
        .group = "perl",
        .rootTarget = "perl",
        .rootVersion = "xim:5.44.0",
    };
    owned.bindingMembers = {{"perl", "xim:5.44.0"}};
    owned.bindingMembersDeclared = true;
    perl.versions["xim:5.44.0"] = owned;
    // A legacy edge that names the owner-less key on both ends.
    perl.bindings["perldoc"]["5.44.0"] = "5.44.0";
    db["perldoc"].bindings["perl"]["5.44.0"] = "5.44.0";
    db["perldoc"].versions["5.44.0"].path = legacy.path;
    return db;
}

// A package installed while the default index sat in position 0: bare keys,
// no provider stamp, several versions.
fx::VersionDB flip_legacy_claude() {
    fx::VersionDB db;
    auto& claude = db["claude"];
    claude.type = "program";
    claude.filename = "claude";
    for (const auto* v : {"2.1.218", "2.1.222"}) {
        fx::VData data;
        data.path = "/home/u/.xlings/data/xpkgs/xim-x-claude/" + std::string(v);
        claude.versions[v] = data;
    }
    return db;
}

fx::RegistrationNode flip_node(std::string target, std::string version,
                      std::string path, std::string kind = "program") {
    fx::RegistrationNode n;
    n.target = target;
    n.version = version;
    n.path = std::move(path);
    n.kind = std::move(kind);
    if (n.kind != "group") {
        n.sourceName = target;
        n.destinationName = target;
    }
    return n;
}

}  // namespace

// ── D1: the verdict is a function of the name, never of array position ──
Suite VersionKeyIdentity__TheDefaultIndexIsNamedNotPositioned{"VersionKeyIdentity.TheDefaultIndexIsNamedNotPositioned", [] {
    using xlings::xim::detail_::version_namespace_;
    expect(eq(std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME), "xim"));
    expect(eq(version_namespace_("xim"), ""));
    expect(eq(version_namespace_(""), ""));
    expect(eq(version_namespace_("scode"), "scode"));
    expect(eq(version_namespace_("local"), "local"));
}};

// ── D2: both spellings reach the record, and only the right ones ──
Suite VersionKeyIdentity__AQueryMayStandForTheBareSpellingOfItsVersion{"VersionKeyIdentity.AQueryMayStandForTheBareSpellingOfItsVersion", [] {
    expect(static_cast<bool>(fx::version_key_matches("2.1.222", "2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("xim:2.1.222", "2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("2.1.222", "xim:2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("2.1.222", "scode:2.1.222")));
    expect(static_cast<bool>(fx::version_key_matches("xim:2.1.222", "xim:2.1.222")));
    // Another namespace is another index's payload.
    expect(!static_cast<bool>(fx::version_key_matches("xim:2.1.222", "scode:2.1.222")));
    expect(!static_cast<bool>(fx::version_key_matches("xim:2.1.222", "2.1.223")));
}};

Suite VersionKeyIdentity__ANamespacedQueryResolvesTheBareRecord{"VersionKeyIdentity.ANamespacedQueryResolvesTheBareRecord", [] {
    const auto db = flip_legacy_claude();
    auto resolved = fx::resolve_exact_version_key(db, "claude", "xim:2.1.222");
    expect(fatal(static_cast<bool>(resolved.has_value()))) << resolved.error().message;
    expect(eq(*resolved, "2.1.222"));
    // And the bare query keeps working exactly as it did.
    resolved = fx::resolve_exact_version_key(db, "claude", "2.1.222");
    expect(fatal(static_cast<bool>(resolved.has_value())));
    expect(eq(*resolved, "2.1.222"));
}};

Suite VersionKeyIdentity__ANamespacedQueryDoesNotReachAnotherNamespace{"VersionKeyIdentity.ANamespacedQueryDoesNotReachAnotherNamespace", [] {
    fx::VersionDB db;
    db["foo"].versions["scode:1.0"].path = "/p/scode";
    const auto resolved = fx::resolve_exact_version_key(db, "foo", "xim:1.0");
    expect(fatal(!static_cast<bool>(resolved.has_value())));
    expect(eq(resolved.error().kind, fx::RemovalErrorKind::VersionNotFound));
}};

Suite VersionKeyIdentity__ABareQueryStaysAmbiguousAcrossDifferentPayloads{"VersionKeyIdentity.ABareQueryStaysAmbiguousAcrossDifferentPayloads", [] {
    fx::VersionDB db;
    db["foo"].versions["xim:1.0"].path = "/p/xim";
    db["foo"].versions["scode:1.0"].path = "/p/scode";
    const auto resolved = fx::resolve_exact_version_key(db, "foo", "1.0");
    expect(fatal(!static_cast<bool>(resolved.has_value())));
    expect(eq(resolved.error().kind, fx::RemovalErrorKind::AmbiguousVersion));
}};

// ── twins: one registration written twice is one record ──
Suite VersionKeyIdentity__TwinsCollapseToTheOwnedRecord{"VersionKeyIdentity.TwinsCollapseToTheOwnedRecord", [] {
    const auto db = flip_twin_home();
    const auto twins = fx::twin_version_keys(db, "perl", "5.44.0");
    expect(fatal(eq(twins.size(), 2u)));
    expect(eq(twins[0], "5.44.0"));
    expect(eq(twins[1], "xim:5.44.0"));
    expect(eq(fx::representative_version_key(db, "perl", "5.44.0"), "xim:5.44.0"));
    expect(eq(fx::representative_version_key(db, "perl", "xim:5.44.0"), "xim:5.44.0"));

    for (const auto* query : {"5.44.0", "xim:5.44.0"}) {
        const auto resolved = fx::resolve_exact_version_key(db, "perl", query);
        expect(fatal(static_cast<bool>(resolved.has_value()))) << query;
        expect(eq(*resolved, "xim:5.44.0")) << query;
    }
    // `use perl@5.44.0` and `use perl@5.44` both land on the owned record.
    expect(eq(fx::match_version(db, "perl", "5.44.0"), "xim:5.44.0"));
    expect(eq(fx::match_version(db, "perl", "5.44"), "xim:5.44.0"));
    expect(eq(fx::match_version(db, "perl", "xim:5.44.0"), "xim:5.44.0"));
}};

Suite VersionKeyIdentity__OwnerlessTwinsStillCollapseToOneAnswer{"VersionKeyIdentity.OwnerlessTwinsStillCollapseToOneAnswer", [] {
    fx::VersionDB db;
    db["foo"].versions["1.0"].path = "/p/same";
    db["foo"].versions["xim:1.0"].path = "/p/same";
    // Neither carries a binding group: whichever twin is asked about, the
    // answer is the same one (the bare spelling, first in map order).
    expect(eq(fx::representative_version_key(db, "foo", "1.0"), "1.0"));
    expect(eq(fx::representative_version_key(db, "foo", "xim:1.0"), "1.0"));
    for (const auto* query : {"1.0", "xim:1.0"}) {
        const auto resolved = fx::resolve_exact_version_key(db, "foo", query);
        expect(fatal(static_cast<bool>(resolved.has_value()))) << query;
        expect(eq(*resolved, "1.0")) << query;
    }
    const auto merges = fx::plan_twin_merges(db);
    expect(fatal(eq(merges.size(), 1u)));
    expect(eq(merges[0].winner, "1.0"));
    expect(eq(merges[0].loser, "xim:1.0"));
}};

Suite VersionKeyIdentity__TheSamePayloadIsTheEvidenceForATwin{"VersionKeyIdentity.TheSamePayloadIsTheEvidenceForATwin", [] {
    fx::VersionDB db;
    db["foo"].versions["1.0"].path = "/p/a";
    db["foo"].versions["xim:1.0"].path = "/p/b";
    db["foo"].versions["xim:1.0"].bindingGroup = fx::BindingGroupRef{
        .provider = "xim:foo", .providerVersion = "1.0",
        .group = "foo", .rootTarget = "foo", .rootVersion = "xim:1.0"};
    // Different payloads: not twins, so neither spelling collapses into the
    // other -- an exact key stays exactly what it names.
    expect(eq(fx::twin_version_keys(db, "foo", "1.0").size(), 1u));
    expect(eq(fx::representative_version_key(db, "foo", "1.0"), "1.0"));
    auto resolved = fx::resolve_exact_version_key(db, "foo", "1.0");
    expect(fatal(static_cast<bool>(resolved.has_value())));
    expect(eq(*resolved, "1.0"));
    resolved = fx::resolve_exact_version_key(db, "foo", "xim:1.0");
    expect(fatal(static_cast<bool>(resolved.has_value())));
    expect(eq(*resolved, "xim:1.0"));
    // And `use foo@1.0` keeps the bare record too: nothing to collapse into.
    expect(eq(fx::match_version(db, "foo", "1.0"), "1.0"));
}};

Suite VersionKeyIdentity__RemovingOneTwinRemovesBoth{"VersionKeyIdentity.RemovingOneTwinRemovesBoth", [] {
    auto db = flip_twin_home();
    fx::Workspace workspace{{"perl", "5.44.0"}};
    fx::WorkspaceInstalled installed{{"perl", {"5.44.0", "xim:5.44.0"}}};

    auto context = fx::snapshot_removal_context(db, "perl", "xim:5.44.0");
    expect(fatal(static_cast<bool>(context.has_value()))) << context.error().message;
    const std::vector<fx::RemovalOperation> ops{{"remove", "perl", ""}};
    auto result = fx::apply_removal_batch(
        db, workspace, installed, ops, *context, {.purgeSelection = true});
    expect(fatal(static_cast<bool>(result.has_value()))) << result.error().message;

    std::set<std::string> removed;
    for (const auto& r : result->removed) removed.insert(r.version);
    expect(static_cast<bool>(removed.contains("5.44.0")));
    expect(static_cast<bool>(removed.contains("xim:5.44.0")));
    expect(!static_cast<bool>(db["perl"].versions.contains("5.44.0")));
    expect(!static_cast<bool>(db["perl"].versions.contains("xim:5.44.0")));
    expect(!static_cast<bool>(workspace.contains("perl")));
    expect(!static_cast<bool>(installed.contains("perl")));
}};

// ── D3: a writer reuses the spelling already on disk ──
Suite VersionKeyIdentity__RegisteredNamespaceFollowsTheRecordsOnDisk{"VersionKeyIdentity.RegisteredNamespaceFollowsTheRecordsOnDisk", [] {
    const auto twins = flip_twin_home();
    // Owned record wins, whatever spelling the owner-less twin has.
    auto ns = fx::registered_namespace_for(
        twins, "xim:perl", "5.44.0", "perl", std::string(kFlipPerlPayload));
    expect(fatal(static_cast<bool>(ns.has_value())));
    expect(eq(*ns, "xim"));

    // An owner-less record whose payload is ours is ours.
    const auto claude = flip_legacy_claude();
    ns = fx::registered_namespace_for(
        claude, "xim:claude", "2.1.222", "claude", std::string(kFlipClaudePayload));
    expect(fatal(static_cast<bool>(ns.has_value())));
    expect(eq(*ns, ""));

    // An owner-less record whose payload is NOT ours says nothing.
    ns = fx::registered_namespace_for(
        claude, "xim:claude", "2.1.222", "claude", "/somewhere/else");
    expect(!static_cast<bool>(ns.has_value()));

    // Nothing registered: the caller minds today's verdict.
    ns = fx::registered_namespace_for(
        claude, "xim:claude", "2.1.230", "claude", std::string(kFlipClaudePayload));
    expect(!static_cast<bool>(ns.has_value()));
}};

Suite VersionKeyIdentity__TheEffectiveNamespaceReusesTheBareSpelling{"VersionKeyIdentity.TheEffectiveNamespaceReusesTheBareSpelling", [] {
    const auto claude = flip_legacy_claude();
    // Today's verdict for `xim` is bare too, so this is the quiet case...
    expect(eq(xlings::xim::detail_::effective_version_namespace_(
                  claude, "xim", "claude", "xim:claude", "2.1.222",
                  std::filesystem::path(kFlipClaudePayload)), ""));
    // ...and this is the one that matters: a record written bare is reused
    // bare even by a namespace whose verdict would say otherwise.
    fx::VersionDB other;
    other["tool"].versions["1.0"].path = "/p/myrepo-x-tool/1.0";
    expect(eq(xlings::xim::detail_::effective_version_namespace_(
                  other, "myrepo", "tool", "myrepo:tool", "1.0",
                  std::filesystem::path("/p/myrepo-x-tool/1.0")), ""));
    // Nothing on disk: the verdict.
    expect(eq(xlings::xim::detail_::effective_version_namespace_(
                  other, "myrepo", "tool", "myrepo:tool", "2.0",
                  std::filesystem::path("/p/myrepo-x-tool/2.0")), "myrepo"));
}};

// ── D5: the same release under two spellings is not a recipe with two roots ──
Suite VersionKeyIdentity__ARespelledReleaseIsNamedAsSuchNotAsARecipeFault{"VersionKeyIdentity.ARespelledReleaseIsNamedAsSuchNotAsARecipeFault", [] {
    fx::VersionDB db;
    fx::Workspace workspace;
    fx::WorkspaceInstalled installed;

    fx::RegistrationBatch first;
    first.provider = "xim:libxcb";
    first.providerVersion = "1.17.0";
    first.primaryTarget = "libxcb";
    auto root = flip_node("libxcb", "1.17.0", "/p/libxcb/1.17.0", "group");
    auto lib = flip_node("libxcb-composite.so", "1.17.0", "/p/libxcb/1.17.0/lib",
                    "lib");
    lib.binding = fx::RegistrationBinding{
        .rootTarget = "libxcb", .rootVersion = "1.17.0", .group = "libxcb"};
    first.nodes = {root, lib};
    auto ok = fx::apply_registration_batch(db, workspace, installed, first, nullptr);
    expect(fatal(static_cast<bool>(ok.has_value()))) << ok.error().message;

    fx::RegistrationBatch respelled = first;
    respelled.nodes[0].version = "xim:1.17.0";
    respelled.nodes[1].version = "xim:1.17.0";
    respelled.nodes[1].binding->rootVersion = "xim:1.17.0";
    auto refused =
        fx::apply_registration_batch(db, workspace, installed, respelled, nullptr);
    expect(fatal(!static_cast<bool>(refused.has_value())));
    expect(eq(refused.error().kind, fx::RegistrationErrorKind::VersionKeySpellingConflict));
    expect(ne(refused.error().message.find("1.17.0"), std::string::npos));
    const auto described = fx::describe_kind(refused.error().kind);
    expect(eq(described.code, "xvm-version-key-spelling"));
    expect(ne(described.hint.find("self doctor --fix"), std::string::npos));
}};

// ── D6: report and repair share one predicate ──
Suite VersionKeyIdentity__TwinMergePlanNamesTheLoserAndTheRepairConverges{"VersionKeyIdentity.TwinMergePlanNamesTheLoserAndTheRepairConverges", [] {
    auto db = flip_twin_home();
    const auto merges = fx::plan_twin_merges(db);
    expect(fatal(eq(merges.size(), 1u)));
    expect(eq(merges[0].target, "perl"));
    expect(eq(merges[0].winner, "xim:5.44.0"));
    expect(eq(merges[0].loser, "5.44.0"));

    fx::Workspace active{{"perl", "5.44.0"}};
    fx::WorkspaceInstalled installed{{"perl", {"5.44.0", "xim:5.44.0"}}};
    expect(eq(fx::apply_twin_merge_to_workspace(active, installed, merges[0]), 2u));
    expect(eq(active.at("perl"), "xim:5.44.0"));
    expect(eq(installed.at("perl"), (std::vector<std::string>{"xim:5.44.0"})));
    // A workspace that never named the loser is left alone.
    fx::Workspace untouched{{"perl", "xim:5.44.0"}};
    fx::WorkspaceInstalled untouchedInstalled{{"perl", {"xim:5.44.0"}}};
    expect(eq(fx::apply_twin_merge_to_workspace(
                  untouched, untouchedInstalled, merges[0]), 0u));

    fx::apply_twin_merge_to_db(db, merges[0]);
    expect(!static_cast<bool>(db["perl"].versions.contains("5.44.0")));
    expect(static_cast<bool>(db["perl"].versions.contains("xim:5.44.0")));
    expect(static_cast<bool>(db["perl"].bindings.empty()));
    expect(static_cast<bool>(db["perldoc"].bindings.empty()));
    // Converges: a second plan finds nothing.
    expect(static_cast<bool>(fx::plan_twin_merges(db).empty()));
}};

// #578: a versionless removal with exactly one stored version and no workspace
// selection resolved to nothing -- the branch that should have picked the sole
// record did not exist, so `xvm.remove("fd")` from an uninstall hook failed
// with "removal operation has no exact version" on the very state it is
// written for. One record is not ambiguous; it is the answer.
Suite XvmExactRemovalTest__VersionlessRemovalWithASingleRecordResolvesToIt{"XvmExactRemovalTest.VersionlessRemovalWithASingleRecordResolvesToIt", [] {
    xlings::xvm::VersionDB db;
    db["fd"].versions["10.4.2"].path = "/pkg/fd/10.4.2";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        { .op = "remove", .name = "fd", .version = "" },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(static_cast<bool>(result.has_value())))
        << result.error().message << " (" << result.error().target << ")";
    expect(!static_cast<bool>(db.contains("fd") && db["fd"].versions.contains("10.4.2")))
        << "the sole record must be the one removed";
}};

// ...and two records are still refused as ambiguous, not silently picked.
Suite XvmExactRemovalTest__VersionlessRemovalWithTwoRecordsIsStillAmbiguous{"XvmExactRemovalTest.VersionlessRemovalWithTwoRecordsIsStillAmbiguous", [] {
    xlings::xvm::VersionDB db;
    db["fd"].versions["10.4.2"].path = "/pkg/fd/10.4.2";
    db["fd"].versions["10.5.0"].path = "/pkg/fd/10.5.0";
    xlings::xvm::Workspace workspace;
    xlings::xvm::WorkspaceInstalled installed;
    const std::vector<xlings::xvm::RemovalOperation> operations{
        { .op = "remove", .name = "fd", .version = "" },
    };

    auto result = xlings::xvm::apply_removal_batch(
        db, workspace, installed, operations, {});

    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(eq(result.error().kind, xlings::xvm::RemovalErrorKind::AmbiguousVersion));
    expect(eq(db["fd"].versions.size(), 2u));
}};

Suite XimXvmMetadataBatchTest__AnActiveOnlyLegacyBindingSurvivesAnUnrelatedPublication{"XimXvmMetadataBatchTest.AnActiveOnlyLegacyBindingSurvivesAnUnrelatedPublication", [] {
    xlings::xvm::VersionDB db;
    db["gcc-specs-config"].versions["0.0.1"].path = "/shared/specs/bin";
    xlings::xvm::Workspace active{{"gcc-specs-config", "0.0.1"}};
    xlings::xvm::WorkspaceInstalled installed{{"retained", {"repo:2.0.0", "repo:1.0.0"}}};
    xlings::xim::PlanNode node;
    node.name = "unrelated";
    node.version = "1.0.0";
    node.namespaceName = "fixture";
    node.canonicalName = "fixture:unrelated";
    const std::vector<mcpplibs::xpkg::XvmOp> operations{
        {.op = "add", .name = "unrelated", .bindir = "/shared/unrelated/bin"}};
    const auto plan = xlings::xim::normalize_xpkg_registration_plan(
        node, operations, "fixture", "/data", false);
    expect(fatal(static_cast<bool>(plan))) << plan.error().message;
    const auto result = xlings::xim::apply_xpkg_xvm_metadata_batch(
        db, active, installed, operations, {}, *plan);
    expect(fatal(static_cast<bool>(result)));
    expect(eq(active.at("gcc-specs-config"), "0.0.1"));
    expect(fatal(static_cast<bool>(installed.contains("gcc-specs-config"))));
    expect(eq(installed.at("gcc-specs-config"), (std::vector<std::string>{"0.0.1"})));
    expect(eq(installed.at("retained"), (std::vector<std::string>{"repo:1.0.0", "repo:2.0.0"})));
    const auto persisted = xlings::xvm::subos_workspace_from_json(
        xlings::xvm::subos_workspace_to_json({.active = active, .installed = installed}));
    expect(eq(persisted.active, active));
    expect(eq(persisted.installed, installed));
}};
