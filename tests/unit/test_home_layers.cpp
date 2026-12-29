import luban.testkit;
import std;
import luban.platform;
import nlohmann.json;
import xlings.core.home;
import xlings.core.config;
import xlings.core.home.layers;
import xlings.core.profile;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xim.payload;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace h = xlings::home;
namespace layers = xlings::home::layers;
namespace xvm = xlings::xvm;
using Json = nlohmann::json;

namespace {
struct Env {
    std::string key, previous;
    Env(std::string name, std::string value) : key(std::move(name)) {
        if (auto* value = std::getenv(key.c_str())) previous = value;
        luban::platform::set_env_variable(key, value);
    }
    ~Env() { luban::platform::set_env_variable(key, previous); }
};

struct Layer {
    fs::path home;
    fs::path tool;
    fs::path dependency;
    explicit Layer(const fs::path& path) : home(path), tool(path / "data/xpkgs/fixture-x-layer-tool/1.0.0"),
        dependency(path / "data/xpkgs/fixture-x-layer-dep/2.0.0") {
        tk::write_file(home / ".xlings-home", R"({"schema":1,"id":"layer","mode":"root","layout":"multi"})");
        tk::write_file(tool / "bin/layer-tool", "tool sentinel");
        tk::write_file(dependency / "include/layer.h", "header sentinel");
        tk::write_file(dependency / "lib/liblayer.a", "library sentinel");
        Json versions = {
            {"layer-tool", {{"type", "program"}, {"versions", {{"fixture:1.0.0", {
                {"path", "${XLINGS_HOME}/data/xpkgs/fixture-x-layer-tool/1.0.0/bin"},
                {"alias", {"${XLINGS_HOME}/data/xpkgs/fixture-x-layer-tool/1.0.0/bin/layer-tool"}}}}}}}},
            {"layer-dep", {{"type", "lib"}, {"versions", {{"fixture:2.0.0", {
                {"path", "${XLINGS_HOME}/data/xpkgs/fixture-x-layer-dep/2.0.0/lib"},
                {"sourceName", "liblayer.a"}, {"destinationName", "liblayer.a"},
                {"includedir", "${XLINGS_HOME}/data/xpkgs/fixture-x-layer-dep/2.0.0/include"}}}}}}}
        };
        tk::write_file(home / ".xlings.json", Json{{"versions", versions}, {"future", true}}.dump());
        Json workspace = {
            {"layer-tool", {{"active", "fixture:1.0.0"}, {"installed", {"fixture:1.0.0"}}}},
            {"layer-dep", {{"active", "fixture:2.0.0"}, {"installed", {"fixture:2.0.0"}}}}
        };
        tk::write_file(home / "subos/default/.xlings.json", Json{
            {"workspace", workspace}, {"configured", {{"fixture:layer-tool@1.0.0", 9}}}}.dump());
        tk::write_file(tool / ".xlings-resolution.json", Json{
            {"package", "fixture:layer-tool@1.0.0"}, {"deps", Json::array({{
                {"spec", "layer-dep@2.0.0"}, {"name", "fixture:layer-dep"}, {"version", "2.0.0"},
                {"install_dir", dependency.string()}, {"source", "fixture"}, {"libdirs", {"lib"}}}})}}.dump());
        tk::write_file(dependency / ".xlings-resolution.json", Json{
            {"package", "fixture:layer-dep@2.0.0"}, {"deps", Json::array()}}.dump());
    }
};
}

UTest HomeLayers__GarbageCollectionDoesNotFollowAStoreIntoAnotherHome{"HomeLayers.GarbageCollectionDoesNotFollowAStoreIntoAnotherHome", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "requires directory symlinks").str());
    auto isolated = tk::Home::isolated("layer-gc-ownership");
    const auto user = isolated.root() / "user";
    Layer system(isolated.root() / "system");
    tk::write_file(user / ".xlings.json", R"({"versions":{}})");
    fs::create_directories(user / "data");
    fs::create_directory_symlink(system.home / "data/xpkgs", user / "data/xpkgs");
    expect(eq(xlings::profile::gc(user, false), 1));
    expect(eq(tk::read_file(system.tool / "bin/layer-tool"), "tool sentinel"));
    expect(eq(tk::read_file(system.dependency / "include/layer.h"), "header sentinel"));
}};

UTest HomeLayers__RootMultiMarkerAndStrictUnreadableState{"HomeLayers.RootMultiMarkerAndStrictUnreadableState", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("strict-layer");
    Layer layer(isolated.root() / "system");
    Env selected("XLINGS_SYSTEM_LAYER", layer.home.string());
    auto declared = h::read_system_layer();
    expect(fatal(static_cast<bool>(declared)));
    expect(fatal(static_cast<bool>(*declared)));
    expect(eq(**declared, fs::canonical(layer.home)));
    const auto context = h::describe(layer.home, h::Source::Env);
    expect(eq(context.mode, h::Mode::Root));
    expect(eq(context.rootLayout, "multi"));
    expect(fatal(static_cast<bool>(h::declare(layer.home, std::nullopt, 2))));
    expect(eq(Json::parse(tk::read_file(layer.home / ".xlings-home"))["layout"], "multi"));
    tk::write_file(layer.home / ".xlings-home", "{corrupt");
    expect(!static_cast<bool>(h::read_system_layer()));
    tk::write_file(layer.home / ".xlings-home", R"({"mode":"root","layout":"single"})");
    declared = h::read_system_layer();
    expect(fatal(static_cast<bool>(declared)));
    expect(!static_cast<bool>(*declared));
    tk::write_file(layer.home / ".xlings.json", "{corrupt");
    expect(!static_cast<bool>(layers::read_snapshot(layer.home)));
    fs::remove(layer.home / ".xlings.json");
    tk::write_file(layer.home / ".xlings.json", R"({"versions":{"tool":{"versions":[]}}})");
    expect(!static_cast<bool>(layers::read_snapshot(layer.home)));
    if (!tk::is_windows) {
        fs::remove(layer.home / ".xlings.json");
        fs::create_symlink(layer.home / "does-not-exist", layer.home / ".xlings.json");
        expect(!static_cast<bool>(h::read_json_for_update(layer.home / ".xlings.json")));
        expect(!static_cast<bool>(layers::read_snapshot(layer.home)));
    }
    expect(static_cast<bool>(h::read_json_for_update(layer.home / "actually-absent.json")));
}};

UTest HomeLayers__SharedStoreCollectionRetainsPayloadsWithoutLocalReferences{"HomeLayers.SharedStoreCollectionRetainsPayloadsWithoutLocalReferences", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("shared-layer-gc");
    Layer layer(isolated.root() / "system");
    tk::write_file(layer.home / ".xlings.json", R"({"versions":{}})");
    fs::remove(layer.home / "subos/default/.xlings.json");
    expect(eq(xlings::profile::gc(layer.home, false), 0));
    expect(eq(tk::read_file(layer.tool / "bin/layer-tool"), "tool sentinel"));
    expect(eq(tk::read_file(layer.dependency / "include/layer.h"), "header sentinel"));
    tk::write_file(layer.home / ".xlings-home", R"({"mode":"root","layout":"future"})");
    expect(eq(xlings::profile::gc(layer.home, false), 1));
    expect(eq(tk::read_file(layer.tool / "bin/layer-tool"), "tool sentinel"));
}};

UTest HomeLayers__BorrowIncludesRuntimeDependenciesAndPinsForeignHome{"HomeLayers.BorrowIncludesRuntimeDependenciesAndPinsForeignHome", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("closure-layer");
    Layer layer(isolated.root() / "system");
    auto snapshot = layers::read_snapshot(layer.home);
    expect(fatal(static_cast<bool>(snapshot))) << snapshot.error();
    auto& root = snapshot->versions.at("layer-tool").versions.at("fixture:1.0.0");
    root.kind = "program";
    root.bindingGroup = xvm::BindingGroupRef{
        .provider = "fixture:layer-tool", .providerVersion = "1.0.0", .group = "release",
        .rootTarget = "layer-tool", .rootVersion = "fixture:1.0.0"};
    root.bindingMembers = {{"layer-tool", "fixture:1.0.0"}, {"layer-helper", "fixture:1.0.0"}};
    root.bindingMembersDeclared = true;
    auto helper = root;
    helper.bindingMembers.clear();
    helper.bindingMembersDeclared = false;
    snapshot->versions["layer-helper"].type = "program";
    snapshot->versions["layer-helper"].versions["fixture:1.0.0"] = helper;
    snapshot->workspace.installed["layer-helper"] = {"fixture:1.0.0"};
    auto plan = layers::plan_borrow(*snapshot, {}, "layer-helper", "fixture:1.0.0");
    expect(fatal(static_cast<bool>(plan))) << plan.error();
    expect(eq(plan->members.size(), 3));
    expect(eq(plan->members.at("layer-tool"), "fixture:1.0.0"));
    expect(eq(plan->members.at("layer-dep"), "fixture:2.0.0"));
    expect(eq(plan->payloads.size(), 2));
    const auto& data = plan->registrations.at("layer-tool").versions.at("fixture:1.0.0");
    expect(eq(data.sourceHome, fs::canonical(layer.home).string()));
    expect(eq(data.sourceScope, "default"));
    expect(eq(fs::path(data.path).lexically_normal(), (fs::canonical(layer.tool) / "bin").lexically_normal()));
    expect(eq(fs::path(data.alias.front()).lexically_normal(), (fs::canonical(layer.tool) / "bin/layer-tool").lexically_normal()));
    const auto roundtrip = xvm::vdata_from_json(xvm::vdata_to_json(data));
    expect(eq(roundtrip.sourceHome, data.sourceHome));
    expect(eq(roundtrip.sourceScope, data.sourceScope));
    auto future = xvm::vdata_to_json(data);
    future["layer"]["future"] = {{"flag", true}};
    expect(eq(xvm::vdata_to_json(xvm::vdata_from_json(future))["layer"]["future"], future["layer"]["future"]));
    expect(static_cast<bool>(layers::owns_payload(layer.home, layer.tool)));
    expect(!static_cast<bool>(layers::owns_payload(isolated.dir(), layer.tool)));
    expect(!static_cast<bool>(fs::exists(isolated.dir() / "data/xpkgs")));
}};

UTest HomeLayers__WhatWasTakenOverIsOutOfDateOnceTheSystemRegisteredItAgain{"HomeLayers.WhatWasTakenOverIsOutOfDateOnceTheSystemRegisteredItAgain", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("outdated-layer");
    Layer layer(isolated.root() / "system");
    const auto taken = [&] {
        auto snapshot = layers::read_snapshot(layer.home);
        expect(fatal(static_cast<bool>(snapshot))) << snapshot.error();
        auto plan = layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0");
        expect(fatal(static_cast<bool>(plan))) << plan.error();
        return plan->registrations;
    };
    const auto before = taken();
    const auto& tool = before.at("layer-tool").versions.at("fixture:1.0.0");
    const auto& dependency = before.at("layer-dep").versions.at("fixture:2.0.0");
    expect(!tool.sourceRecord.empty());
    expect(!layers::outdated(tool).has_value());
    const auto roundtrip = xvm::vdata_from_json(xvm::vdata_to_json(tool));
    expect(eq(roundtrip.sourceRecord, tool.sourceRecord));
    expect(!roundtrip.sourceConfigured);
    // What the system says of other packages, and of itself, is no change of this release.
    auto system = Json::parse(tk::read_file(layer.home / ".xlings.json"));
    system["mirror"] = "auto";
    system["versions"]["layer-dep"]["versions"]["fixture:2.0.0"]["envs"] = {{"LAYER_DEP", "1"}};
    tk::write_file(layer.home / ".xlings.json", system.dump());
    expect(!layers::outdated(tool).has_value());
    expect(fatal(layers::outdated(dependency).has_value()));
    expect(layers::outdated(dependency)->contains(fs::canonical(layer.home).string())) << *layers::outdated(dependency);
    expect(!layers::outdated(taken().at("layer-dep").versions.at("fixture:2.0.0")).has_value());
    // One that an earlier client took over has no mark to compare, and one the system has no more is not a change.
    auto unmarked = dependency;
    unmarked.sourceRecord.clear();
    expect(!layers::outdated(unmarked).has_value());
    system["versions"].erase("layer-dep");
    tk::write_file(layer.home / ".xlings.json", system.dump());
    expect(!layers::outdated(dependency).has_value());
}};

UTest HomeLayers__KnownIncompleteAndForeignPayloadsCannotBeBorrowed{"HomeLayers.KnownIncompleteAndForeignPayloadsCannotBeBorrowed", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("failed-layer");
    Layer layer(isolated.root() / "system");
    auto snapshot = layers::read_snapshot(layer.home);
    expect(fatal(static_cast<bool>(snapshot)));
    xlings::xim::write_payload_failure_marker(layer.dependency, "2.0.0", "failed config");
    auto failed = layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0");
    expect(fatal(!static_cast<bool>(failed)));
    expect(ne(failed.error().find("incomplete"), std::string::npos));
    tk::write_file(layer.dependency / ".xpkg-install.json", R"({"os":"foreign-test-platform"})");
    auto foreign = layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0");
    expect(fatal(!static_cast<bool>(foreign)));
    expect(ne(foreign.error().find("another platform"), std::string::npos));
}};

UTest HomeLayers__PackageLookupUsesRecordedProviderInsteadOfTargetSpelling{"HomeLayers.PackageLookupUsesRecordedProviderInsteadOfTargetSpelling", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("provider-layer");
    Layer layer(isolated.root() / "system");
    auto snapshot = layers::read_snapshot(layer.home);
    expect(fatal(static_cast<bool>(snapshot)));
    snapshot->versions["different-tool-name"] = snapshot->versions.at("layer-tool");
    snapshot->versions.erase("layer-tool");
    snapshot->workspace.installed["different-tool-name"] = {"fixture:1.0.0"};
    snapshot->workspace.installed.erase("layer-tool");
    auto selected = layers::plan_borrow_package(*snapshot, {}, "fixture:layer-tool", "1.0.0");
    expect(fatal(static_cast<bool>(selected))) << selected.error();
    expect(fatal(static_cast<bool>(*selected)));
    expect(eq((**selected).requestedPayload, fs::canonical(layer.tool)));
    expect(static_cast<bool>((**selected).requestedMembers.contains("different-tool-name")));
    expect(!static_cast<bool>((**selected).requestedMembers.contains("layer-dep")));
    expect(eq((**selected).payloadCoordinates.at("fixture:layer-dep@2.0.0"), fs::canonical(layer.dependency)));
    auto absent = layers::plan_borrow_package(*snapshot, {}, "other:layer-tool", "1.0.0");
    expect(fatal(static_cast<bool>(absent)));
    expect(!static_cast<bool>(*absent));
    fs::remove(layer.tool / ".xlings-resolution.json");
    expect(!static_cast<bool>(layers::plan_borrow_package(*snapshot, {}, "fixture:layer-tool", "1.0.0")));
}};

UTest HomeLayers__MissingCorruptAndContradictoryEvidenceCannotInventEmptyClosure{"HomeLayers.MissingCorruptAndContradictoryEvidenceCannotInventEmptyClosure", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("missing-layer");
    Layer layer(isolated.root() / "system");
    auto snapshot = layers::read_snapshot(layer.home);
    expect(fatal(static_cast<bool>(snapshot)));
    fs::remove(layer.dependency / ".xlings-resolution.json");
    auto rejected = layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0");
    expect(fatal(!static_cast<bool>(rejected)));
    expect(ne(rejected.error().find("--reconfig"), std::string::npos));
    tk::write_file(layer.dependency / ".xlings-resolution.json", "{bad");
    expect(!static_cast<bool>(layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0")));
    tk::write_file(layer.dependency / ".xlings-resolution.json", R"({"package":"fixture:other@2.0.0","deps":[]})");
    expect(!static_cast<bool>(layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0")));
    tk::write_file(layer.dependency / ".xlings-resolution.json", R"({"package":"layer-dep@2.0.0","deps":[]})");
    expect(static_cast<bool>(layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0")));
    snapshot->workspace.installed.erase("layer-dep");
    expect(!static_cast<bool>(layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0")));
}};

UTest HomeLayers__UserOwnershipAndOutsideStoreAssetsRefuseUnsafeBorrowing{"HomeLayers.UserOwnershipAndOutsideStoreAssetsRefuseUnsafeBorrowing", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("priority-layer");
    Layer layer(isolated.root() / "system");
    auto snapshot = layers::read_snapshot(layer.home);
    expect(fatal(static_cast<bool>(snapshot)));
    auto own = snapshot->versions;
    expect(!static_cast<bool>(layers::plan_borrow(*snapshot, own, "layer-tool", "fixture:1.0.0")));
    tk::write_file(isolated.root() / "foreign/header", "private");
    snapshot->versions.at("layer-dep").versions.at("fixture:2.0.0").includedir = (isolated.root() / "foreign").string();
    expect(!static_cast<bool>(layers::plan_borrow(*snapshot, {}, "layer-tool", "fixture:1.0.0")));
    if (!tk::is_windows) {
        fs::create_directory_symlink(isolated.root() / "foreign", layer.home / "data/xpkgs/foreign");
        expect(!static_cast<bool>(layers::owns_payload(layer.home, layer.home / "data/xpkgs/foreign/header")));
    }
    auto invalid = xvm::vdata_from_json(Json{{"path", "x"}, {"layer", {{"home", 7}, {"scope", "default"}}}});
    expect(!static_cast<bool>(invalid.bindingIntegrityIssues.empty()));
    expect(eq(xvm::vdata_to_json(invalid)["layer"]["home"], 7));
}};

UTest HomeLayers__UseMaterializesTheFullBorrowedClosureWithoutCopyingConfiguredState{"HomeLayers.UseMaterializesTheFullBorrowedClosureWithoutCopyingConfiguredState", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, cap::xlings_bin, [] {
    auto isolated = tk::Home::isolated("use-layer");
    Layer layer(isolated.root() / "system");
    const auto sourceConfig = tk::read_file(layer.home / ".xlings.json");
    fs::create_directories(isolated.dir() / "bin");
    tk::place_entry(isolated.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    const auto primary = isolated.root() / "empty-index";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    auto config = Json::parse(tk::read_file(isolated.dir() / ".xlings.json"));
    config["xim"]["index-repo"] = primary.generic_string();
    config["index_repos"] = Json::array({{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
                                         {"url", primary.generic_string()}, {"source", "git"}}});
    tk::write_file(isolated.dir() / ".xlings.json", config.dump());
    const auto initialized = isolated.xlings({"self", "init"});
    expect(fatal(eq(initialized.exit_code, 0))) << initialized.transcript();
    auto result = isolated.xlings({"use", "layer-tool", "1.0.0"}, {{"XLINGS_SYSTEM_LAYER", layer.home.string()}});
    expect(fatal(eq(result.exit_code, 0))) << result.transcript();
    const auto state = Json::parse(tk::read_file(isolated.dir() / "subos/default/.xlings.json"));
    expect(eq(state["workspace"]["layer-dep"]["active"], "fixture:2.0.0"));
    expect(eq(state["workspace"]["layer-tool"]["active"], "fixture:1.0.0"));
    expect(!static_cast<bool>(state.contains("configured") && state["configured"].contains("fixture:layer-tool@1.0.0")));
    expect(eq(tk::read_file(isolated.dir() / "subos/default/usr/include/layer.h"), "header sentinel"));
    expect(eq(tk::read_file(isolated.dir() / "subos/default/lib/liblayer.a"), "library sentinel"));
    expect(!static_cast<bool>(fs::exists(isolated.dir() / "data/xpkgs/fixture-x-layer-tool")));
    expect(eq(tk::read_file(layer.home / ".xlings.json"), sourceConfig));
    const auto registration = Json::parse(tk::read_file(isolated.dir() / ".xlings.json"));
    expect(eq(registration["versions"]["layer-tool"]["versions"]["fixture:1.0.0"]["layer"]["home"], fs::canonical(layer.home).string()));
    fs::remove(layer.dependency / ".xlings-resolution.json");
    const auto before = tk::read_file(isolated.dir() / "subos/default/.xlings.json");
    result = isolated.xlings({"use", "layer-tool", "1.0.0"}, {{"XLINGS_SYSTEM_LAYER", layer.home.string()}});
    expect(ne(result.exit_code, 0)) << result.transcript();
    expect(eq(tk::read_file(isolated.dir() / "subos/default/.xlings.json"), before));
    // A higher layer owns its own candidate even when the borrowed layer has
    // a numerically newer version of the same target.
    auto local = registration;
    auto ownData = local["versions"]["layer-tool"]["versions"]["fixture:1.0.0"];
    ownData.erase("layer");
    const auto ownedPayload = isolated.dir() / "data/xpkgs/fixture-x-user-tool/0.1.0/bin";
    tk::write_file(ownedPayload / "layer-tool", "user tool");
    ownData["path"] = ownedPayload.string();
    ownData["alias"] = Json::array({(ownedPayload / "layer-tool").string()});
    local["versions"]["layer-tool"]["versions"]["fixture:0.1.0"] = ownData;
    tk::write_file(isolated.dir() / ".xlings.json", local.dump());
    auto ownedState = Json::parse(before);
    ownedState["workspace"]["layer-tool"]["installed"].push_back("fixture:0.1.0");
    tk::write_file(isolated.dir() / "subos/default/.xlings.json", ownedState.dump());
    result = isolated.xlings({"use", "layer-tool", "latest"}, {{"XLINGS_SYSTEM_LAYER", layer.home.string()}});
    expect(fatal(eq(result.exit_code, 0))) << result.transcript();
    expect(eq(Json::parse(tk::read_file(isolated.dir() / "subos/default/.xlings.json"))
                  ["workspace"]["layer-tool"]["active"], "fixture:0.1.0"));

}};

// Fix plan 2026-10-16 D8: mcpp's registry inside a Luban system declares
// `upstreams` (/xlings) and was also layered on /xlings; its payloads were
// then used in place, with no entry in the store mcpp looks in ("patchelf
// missing: <registry>/data/xpkgs/..."). A home that declares upstreams
// borrows through them alone.
UTest HomeLayers__AHomeThatDeclaresUpstreamsHasNoSystemLayer{"HomeLayers.AHomeThatDeclaresUpstreamsHasNoSystemLayer", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto isolated = tk::Home::isolated("upstream-not-layered");
    Layer layer(isolated.root() / "system");
    const auto registry = isolated.root() / "registry";
    tk::write_file(registry / ".xlings.json", R"({"versions":{}})");
    Env selected("XLINGS_SYSTEM_LAYER", layer.home.string());
    Env home("XLINGS_HOME", registry.string());
    auto declared = h::read_system_layer();
    expect(fatal(static_cast<bool>(declared)));
    expect(fatal(static_cast<bool>(*declared))) << "a home that declares nothing has the layer";
    tk::write_file(registry / ".xlings.json",
                   Json{{"versions", Json::object()},
                        {"upstreams", Json::array({{{"home", layer.home.string()}, {"namespaces", {"xim"}}}})}}.dump());
    declared = h::read_system_layer();
    expect(fatal(static_cast<bool>(declared)));
    expect(!static_cast<bool>(*declared)) << "its upstreams are how it borrows";
}};
