import xlings.test.support;
import std;
import xlings.platform;
import xlings.libs.json;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.materialize;
import xlings.core.xvm.switch_plan;

import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace m = xlings::xvm::materialize;

namespace {
void derived(const fs::path& source, const fs::path& destination) {
    if constexpr (mcpplibs::os::is_windows) {
        if (fs::is_directory(source)) expect(fatal(static_cast<bool>(xlings::platform::create_directory_link(destination.string(), source.string()))));
        else fs::create_hard_link(source, destination);
    } else fs::create_symlink(source, destination);
}
}

UTest XvmMaterialize__SelectingAContestedFileRetiresOnlyThePreviousBindingAndKeepsDirectoryClaims{"XvmMaterialize.SelectingAContestedFileRetiresOnlyThePreviousBindingAndKeepsDirectoryClaims", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("contested-file-selection");
    const auto first = home.dir() / "data/xpkgs/first/1";
    const auto next = home.dir() / "data/xpkgs/next/1";
    tk::write_file(first / "header.h", "old");
    tk::write_file(next / "header.h", "new");
    xlings::xvm::VersionDB db;
    for (const auto& [target, payload] : std::map<std::string, fs::path>{{"old", first}, {"new", next}}) {
        xlings::xvm::add_version(db, target, "1", payload.string());
        auto& data = db[target].versions["1"];
        data.kind = "files";
        data.fileSrc = "header.h";
        data.fileDst = "usr/include/header.h";
    }
    xlings::xvm::Workspace active{{"old", "1"}, {"new", "1"}, {"untouched", "7"}};
    xlings::xvm::reclaim_conflicting_file_bindings(db, active, {{"new", "1"}}, home.dir().string());
    expect(!static_cast<bool>(active.contains("old")));
    expect(eq(active.at("new"), "1"));
    expect(eq(active.at("untouched"), "7"));
    fs::remove(next / "header.h");
    fs::create_directory(next / "header.h");
    active["old"] = "1";
    xlings::xvm::reclaim_conflicting_file_bindings(db, active, {{"new", "1"}}, home.dir().string());
    expect(eq(active.at("old"), "1"));
}};

UTest XvmMaterialize__RecordedHeaderClaimsSurviveMissingSourcesButIncomingAssetsRequireThem{"XvmMaterialize.RecordedHeaderClaimsSurviveMissingSourcesButIncomingAssetsRequireThem", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("asset-missing-source");
    const auto scope = home.dir() / "subos/default";
    const auto include = home.dir() / "data/xpkgs/demo/1/include";
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "tool", "1", include.parent_path().string());
    db["tool"].versions["1"].includedir = include.string();
    const xlings::xvm::WorkspaceInstalled installed{{"tool", {"1"}}};
    const auto recorded = m::collect_claims(db, installed, scope, scope / "lib", home.dir().string());
    expect(fatal(static_cast<bool>(recorded))) << recorded.error();
    expect(fatal(eq(recorded->size(), 1)));
    expect(eq(recorded->front().source, include));
    expect(static_cast<bool>(recorded->front().descendants));
    expect(!static_cast<bool>(m::collect_claims(db, installed, scope, scope / "lib", home.dir().string(),
        m::ClaimSource::Present)));
}};

UTest XvmMaterialize__MissingRegistrationsProveNoOldAssetsAndCannotAuthorizeAnIncomingOverwrite{"XvmMaterialize.MissingRegistrationsProveNoOldAssetsAndCannotAuthorizeAnIncomingOverwrite", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("missing-registration-claims");
    const auto scope = home.dir() / "subos/default";
    const xlings::xvm::WorkspaceInstalled installed{{"missing", {"9"}}};
    const auto old = m::collect_claims({}, installed, scope, scope / "lib", home.dir().string());
    expect(fatal(static_cast<bool>(old))) << old.error();
    expect(static_cast<bool>(old->empty()));
    expect(!static_cast<bool>(m::collect_claims({}, installed, scope, scope / "lib", home.dir().string(),
                                 m::ClaimSource::Present)));
    const auto source = home.dir() / "data/xpkgs/demo/1/asset";
    const auto destination = scope / "usr/include/user.h";
    tk::write_file(source, "package");
    tk::write_file(destination, "user data");
    expect(!static_cast<bool>(m::preflight_materialization(std::vector<m::AssetChange>{{source, destination}},
                                             *old, scope)));
    expect(eq(tk::read_file(destination), "user data"));
}};

UTest XvmMaterialize__ReplacedPayloadRepairsProvenDanglingHeadersAndPreservesUnknownSiblings{"XvmMaterialize.ReplacedPayloadRepairsProvenDanglingHeadersAndPreservesUnknownSiblings", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    if constexpr (mcpplibs::os::is_windows) skip((std::ostringstream{} << "deleted sources cannot prove Windows hardlink ownership").str());
    auto home = tk::Home::isolated("asset-dangling-header");
    const auto scope = home.dir() / "subos/default";
    const auto old = home.dir() / "data/xpkgs/demo/1/gen1/include";
    const auto fresh = home.dir() / "data/xpkgs/demo/1/gen2/include";
    const auto destination = scope / "usr/include";
    tk::write_file(old / "owned.h", "old");
    tk::write_file(old / "obsolete.h", "obsolete");
    tk::write_file(fresh / "owned.h", "fresh");
    fs::create_directories(destination);
    derived(old / "owned.h", destination / "owned.h");
    derived(old / "obsolete.h", destination / "obsolete.h");
    tk::write_file(destination / "user.h", "user header");
    fs::remove_all(old);
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "tool", "1", old.parent_path().string());
    db["tool"].versions["1"].includedir = old.string();
    auto recorded = m::collect_claims(db, {{"tool", {"1"}}}, scope, scope / "lib", home.dir().string());
    expect(fatal(static_cast<bool>(recorded))) << recorded.error();
    const auto& claims = *recorded;
    const std::vector<m::AssetClaim> desired{{fresh / "owned.h", destination / "owned.h"}};
    auto obsolete = m::obsolete_assets(claims, desired);
    expect(fatal(static_cast<bool>(obsolete))) << obsolete.error();
    expect(fatal(eq(obsolete->size(), 1)));
    expect(eq(obsolete->front().destination, destination / "obsolete.h"));
    auto changes = std::move(*obsolete);
    changes.push_back({desired.front().source, desired.front().destination});
    auto prepared = m::preflight_materialization(changes, claims, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(eq(tk::read_file(destination / "owned.h"), "fresh"));
    expect(eq(tk::read_file(destination / "user.h"), "user header"));
    expect(!static_cast<bool>(fs::is_symlink(destination / "obsolete.h")));
}};

UTest XvmMaterialize__PreflightPreservesUnknownFilesDirectoriesAndLinks{"XvmMaterialize.PreflightPreservesUnknownFilesDirectoriesAndLinks", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("asset-user-data");
    const auto scope = home.dir() / "subos/default";
    const auto source = home.dir() / "data/xpkgs/demo/1/include/owned.h";
    tk::write_file(source, "incoming");
    const auto destination = scope / "usr/include/owned.h";
    tk::write_file(destination, "user file");
    const std::vector<m::AssetChange> changes{{source, destination}};
    expect(!static_cast<bool>(m::preflight_materialization(changes, {}, scope)));
    expect(eq(tk::read_file(destination), "user file"));
    fs::remove(destination);
    tk::write_file(destination / "keep", "user directory");
    expect(!static_cast<bool>(m::preflight_materialization(changes, {}, scope)));
    expect(eq(tk::read_file(destination / "keep"), "user directory"));
    fs::remove(destination / "keep");
    fs::remove(destination);
    derived(source, destination);
    const auto other = home.dir() / "data/xpkgs/demo/2/include/owned.h";
    tk::write_file(other, "replacement");
    expect(!static_cast<bool>(m::preflight_materialization(std::vector<m::AssetChange>{{other, destination}}, {}, scope)));
    expect(eq(tk::read_file(destination), "incoming"));
}};

UTest XvmMaterialize__ProvenReplacementCanRollbackAndCommitWithoutFixedStaging{"XvmMaterialize.ProvenReplacementCanRollbackAndCommitWithoutFixedStaging", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("asset-replace");
    const auto scope = home.dir() / "subos/default";
    const auto old = home.dir() / "data/xpkgs/demo/1/file";
    const auto fresh = home.dir() / "data/xpkgs/demo/2/file";
    const auto destination = scope / "usr/share/demo/file";
    tk::write_file(old, "old");
    tk::write_file(fresh, "fresh");
    fs::create_directories(destination.parent_path());
    derived(old, destination);
    tk::write_file(destination.string() + ".xlings-new/sentinel", "user staging");
    const std::vector<m::AssetClaim> claims{{old, destination}};
    const std::vector<m::AssetChange> changes{{fresh, destination}};
    auto prepared = m::preflight_materialization(changes, claims, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(eq(tk::read_file(destination), "fresh"));
    expect(fatal(eq(applied->proofs().size(), 1)));
    expect(fatal(static_cast<bool>(applied->rollback())));
    expect(eq(tk::read_file(destination), "old"));
    prepared = m::preflight_materialization(changes, claims, scope);
    expect(fatal(static_cast<bool>(prepared)));
    applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(eq(tk::read_file(destination), "fresh"));
    expect(eq(tk::read_file(destination.string() + ".xlings-new/sentinel"), "user staging"));
    expect(eq(tk::read_file(old), "old"));
}};

UTest XvmMaterialize__PublicationConflictRestoresEarlierChanges{"XvmMaterialize.PublicationConflictRestoresEarlierChanges", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("asset-race");
    const auto scope = home.dir() / "subos/default";
    const auto source = home.dir() / "data/xpkgs/demo/1/file";
    tk::write_file(source, "payload");
    const auto first = scope / "usr/share/a";
    const auto second = scope / "usr/share/b";
    auto prepared = m::preflight_materialization(std::vector<m::AssetChange>{{source, first}, {source, second}}, {}, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    tk::write_file(second, "user appeared after preflight");
    auto applied = prepared->execute();
    expect(fatal(!static_cast<bool>(applied)));
    expect(!static_cast<bool>(fs::exists(first)));
    expect(eq(tk::read_file(second), "user appeared after preflight"));
    expect(eq(tk::read_file(source), "payload"));
}};

UTest XvmMaterialize__DirectoryMergeAndLaterUpdateRequireTheLedger{"XvmMaterialize.DirectoryMergeAndLaterUpdateRequireTheLedger", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("asset-directory");
    const auto scope = home.dir() / "subos/default";
    const auto old = home.dir() / "data/xpkgs/demo/1/include/scsi";
    const auto fresh = home.dir() / "data/xpkgs/demo/2/include/scsi";
    const auto arrival = home.dir() / "data/xpkgs/other/1/arrival.h";
    const auto destination = scope / "usr/include/scsi";
    tk::write_file(old / "deep/owned.h", "old");
    tk::write_file(old / "obsolete.h", "obsolete");
    tk::write_file(fresh / "deep/owned.h", "fresh");
    tk::write_file(arrival, "arrival");
    fs::create_directories(destination.parent_path());
    derived(old, destination);
    const std::vector<m::AssetChange> merge{{old, destination}, {arrival, destination / "arrival.h"}};
    expect(!static_cast<bool>(m::preflight_materialization(merge, {}, scope)));
    std::vector<m::AssetClaim> claims{{old, destination, true}};
    auto prepared = m::preflight_materialization(merge, claims, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(!static_cast<bool>(fs::is_symlink(destination)));
    expect(eq(tk::read_file(destination / "deep/owned.h"), "old"));
    expect(eq(tk::read_file(destination / "arrival.h"), "arrival"));
    expect(!static_cast<bool>(fs::exists(old / "arrival.h")));
    claims.push_back({arrival, destination / "arrival.h"});
    const std::vector<m::AssetChange> update{{fresh, destination}, {arrival, destination / "arrival.h"}};
    prepared = m::preflight_materialization(update, claims, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(eq(tk::read_file(destination / "deep/owned.h"), "fresh"));
    expect(!static_cast<bool>(fs::exists(destination / "obsolete.h")));
    expect(eq(tk::read_file(destination / "arrival.h"), "arrival"));
    expect(eq(tk::read_file(old / "obsolete.h"), "obsolete"));
    tk::write_file(destination / "user.h", "user");
    claims.front().source = fresh;
    expect(!static_cast<bool>(m::preflight_materialization(update, claims, scope)));
    expect(eq(tk::read_file(destination / "user.h"), "user"));
}};

UTest XvmMaterialize__AbandonedTransactionRestoresThePreviousFileObject{"XvmMaterialize.AbandonedTransactionRestoresThePreviousFileObject", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    auto home = tk::Home::isolated("asset-raii");
    const auto scope = home.dir() / "subos/default";
    const auto old = home.dir() / "data/xpkgs/demo/1/file";
    const auto fresh = home.dir() / "data/xpkgs/demo/2/file";
    const auto destination = scope / "usr/share/demo";
    tk::write_file(old, "same bytes");
    tk::write_file(fresh, "same bytes");
    fs::create_directories(destination.parent_path());
    derived(old, destination);
    {
        auto prepared = m::preflight_materialization(std::vector<m::AssetChange>{{fresh, destination}},
            std::vector<m::AssetClaim>{{old, destination}}, scope);
        expect(fatal(static_cast<bool>(prepared)));
        auto applied = prepared->execute();
        expect(fatal(static_cast<bool>(applied))) << applied.error();
        expect(static_cast<bool>(fs::equivalent(destination, fresh)));
    }
    expect(static_cast<bool>(fs::equivalent(destination, old)));
    fs::remove(destination);
    tk::write_file(destination, "same bytes");
    expect(!static_cast<bool>(m::preflight_materialization(std::vector<m::AssetChange>{{fresh, destination}},
        std::vector<m::AssetClaim>{{old, destination}}, scope)));
    expect(eq(tk::read_file(destination), "same bytes"));
}};

UTest XvmMaterialize__UseConflictDoesNotPublishMetadataOrDeleteUserHeaders{"XvmMaterialize.UseConflictDoesNotPublishMetadataOrDeleteUserHeaders", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("asset-use-conflict");
    auto init = home.xlings({"self", "init"});
    expect(fatal(eq(init.exit_code, 0))) << init.transcript();
    const auto payload = home.dir() / "data/xpkgs/demo-x-tool/1/bin";
    const auto include = payload.parent_path() / "include";
    tk::write_file(payload / "tool", "tool");
    tk::write_file(include / "shared.h", "payload header");
    xlings::xvm::VersionDB db;
    xlings::xvm::add_version(db, "tool", "1", payload.string());
    db["tool"].versions["1"].includedir = include.string();
    auto config = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["versions"] = xlings::xvm::versions_to_json(db);
    tk::write_file(home.dir() / ".xlings.json", config.dump(2));
    const auto scope = home.dir() / "subos/default";
    auto scopeConfig = nlohmann::json::parse(tk::read_file(scope / ".xlings.json"));
    xlings::xvm::SubosWorkspace workspace;
    workspace.installed["tool"] = {"1"};
    scopeConfig["workspace"] = xlings::xvm::subos_workspace_to_json(workspace);
    scopeConfig["future"] = "preserve";
    tk::write_file(scope / ".xlings.json", scopeConfig.dump(2));
    tk::write_file(scope / "usr/include/shared.h", "user header");
    tk::write_file(scope / "usr/include/shared.h.xlings-new/sentinel", "user staging");
    auto used = home.xlings({"use", "tool@1"});
    expect(ne(used.exit_code, 0)) << used.transcript();
    expect(eq(tk::read_file(scope / "usr/include/shared.h"), "user header"));
    expect(eq(tk::read_file(scope / "usr/include/shared.h.xlings-new/sentinel"), "user staging"));
    expect(eq(nlohmann::json::parse(tk::read_file(scope / ".xlings.json")), scopeConfig));
}};

UTest XvmMaterialize__AnAssetThePayloadDoesNotShipIsNotPlacedAndDoesNotRefuseTheRest{"XvmMaterialize.AnAssetThePayloadDoesNotShipIsNotPlacedAndDoesNotRefuseTheRest", tag{"area:xvm"}, clause{"HOME-LAYER-RESOLVE"}, [] {
    // gcc 15.1.0's recipe declares lib64/libasan.so, which that build does
    // not ship. The 2026.10.9.1 materializer refused the whole update over it
    // (fresh-install, gcc suite); an absent source is skipped, as it was
    // before -- the others are placed.
    auto home = tk::Home::isolated("asset-absent-source");
    const auto scope = home.dir() / "subos/default";
    const auto payload = home.dir() / "data/xpkgs/xim-x-gcc/15.1.0/lib64";
    tk::write_file(payload / "libstdc++.so.6", "present");
    const std::vector<m::AssetChange> changes{
        {payload / "libstdc++.so.6", scope / "lib/libstdc++.so.6", false},
        {payload / "libasan.so", scope / "lib/libasan.so", false},
    };
    auto prepared = m::preflight_materialization(changes, {}, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(static_cast<bool>(fs::exists(scope / "lib/libstdc++.so.6")));
    std::error_code ec;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(scope / "lib/libasan.so", ec)))) << "absent: not placed";
}};

// A change to one package's activation materialises that package and
// nothing else: another active package's tree is neither walked nor placed
// again (a link of its that went missing stays missing -- `self doctor --fix`
// repairs drift, not every switch). Before, every `use` and every
// registration re-placed every active package's files, so switching one
// cost the size of the whole SubOS.
UTest XvmMaterialize__AProjectionChangeMovesOnlyTheNamesThatMove{"XvmMaterialize.AProjectionChangeMovesOnlyTheNamesThatMove", tag{"area:xvm"}, clause{"XVM-PROJECTION-DELTA"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("projection-delta");
    const auto scope = home.dir() / "subos/default";
    const auto tool1 = home.dir() / "data/xpkgs/tool/1", tool2 = home.dir() / "data/xpkgs/tool/2";
    const auto lib = home.dir() / "data/xpkgs/big/1";
    tk::write_file(tool1 / "include/tool.h", "1");
    tk::write_file(tool2 / "include/tool.h", "2");
    tk::write_file(lib / "include/big/a.h", "a");
    tk::write_file(lib / "include/big/b.h", "b");
    xlings::xvm::VersionDB db;
    for (const auto& [target, version, payload, src, dst] :
         std::vector<std::tuple<std::string, std::string, fs::path, std::string, std::string>>{
             {"tool.files.1", "1", tool1, "include/tool.h", "usr/include/tool.h"},
             {"tool.files.1", "2", tool2, "include/tool.h", "usr/include/tool.h"},
             {"big.files.1", "1", lib, "include/big", "usr/include/big"}}) {
        xlings::xvm::add_version(db, target, version, payload.string());
        auto& data = db[target].versions[version];
        data.kind = "files";
        data.fileSrc = src;
        data.fileDst = dst;
    }
    fs::create_directories(scope / "usr/include");
    derived(tool1 / "include/tool.h", scope / "usr/include/tool.h");
    // big's directory link went missing: drift, not this switch's business.
    const xlings::xvm::Workspace before{{"tool.files.1", "1"}, {"big.files.1", "1"}};
    const xlings::xvm::WorkspaceInstalled installedBefore{{"tool.files.1", {"1"}}, {"big.files.1", {"1"}}};
    xlings::xvm::Workspace after = before;
    after["tool.files.1"] = "2";
    xlings::xvm::WorkspaceInstalled installedAfter{{"tool.files.1", {"1", "2"}}, {"big.files.1", {"1"}}};

    auto prepared = m::prepare_projection_change(db, installedBefore, before, db, installedAfter, after, {},
                                                 scope, scope / "lib", home.dir().string());
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(eq(fs::read_symlink(scope / "usr/include/tool.h"), tool2 / "include/tool.h")) << "the switched name moved";
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(scope / "usr/include/big")))) << "an unmoved name is not placed again";

    // Named as reconfigured, a release is placed again even at the same version.
    auto again = m::prepare_projection_change(db, installedAfter, after, db, installedAfter, after, {"big.files.1"},
                                              scope, scope / "lib", home.dir().string());
    expect(fatal(static_cast<bool>(again))) << again.error();
    auto placed = again->execute();
    expect(fatal(static_cast<bool>(placed))) << placed.error();
    expect(fatal(static_cast<bool>(placed->commit())));
    expect(static_cast<bool>(fs::exists(scope / "usr/include/big/a.h")));
}};

// X2 (2026-10-26): a home initialized before the per-file ledger (2026.10.9.1)
// holds projection links that the scope never recorded. A link to exactly the
// file a registered release places there is xlings' own and is replaced on the
// next switch; a regular file at the same place is still the user's.
UTest XvmMaterialize__AnUnrecordedLinkToARegisteredPlacementIsOwnedAndAUserFileIsNot{"XvmMaterialize.AnUnrecordedLinkToARegisteredPlacementIsOwnedAndAUserFileIsNot", tag{"area:xvm"}, clause{"XVM-UNRECORDED-ADOPT"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("unrecorded-projection");
    const auto scope = home.dir() / "subos/default";
    const auto gcc15 = home.dir() / "data/xpkgs/gcc/15", gcc16 = home.dir() / "data/xpkgs/gcc/16";
    tk::write_file(gcc15 / "lib64/libatomic.so", "15");
    tk::write_file(gcc16 / "lib64/libatomic.so", "16");
    xlings::xvm::VersionDB db;
    for (const auto& [version, payload] : std::vector<std::pair<std::string, fs::path>>{{"15", gcc15}, {"16", gcc16}}) {
        xlings::xvm::add_version(db, "libatomic.so", version, (payload / "lib64").string());
        db["libatomic.so"].versions[version].kind = "lib";
    }
    fs::create_directories(scope / "lib");
    derived(gcc16 / "lib64/libatomic.so", scope / "lib/libatomic.so");
    // The ledger knows nothing of 16's placement: the upgraded-home shape.
    const xlings::xvm::Workspace before{};
    const xlings::xvm::WorkspaceInstalled installedBefore{};
    const xlings::xvm::Workspace after{{"libatomic.so", "15"}};
    const xlings::xvm::WorkspaceInstalled installedAfter{{"libatomic.so", {"15"}}};

    auto prepared = m::prepare_projection_change(db, installedBefore, before, db, installedAfter, after, {},
                                                 scope, scope / "lib", home.dir().string());
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(fatal(static_cast<bool>(applied->commit())));
    expect(eq(fs::read_symlink(scope / "lib/libatomic.so"), gcc15 / "lib64/libatomic.so"));

    // A regular file in the same place proves nothing and is preserved.
    fs::remove(scope / "lib/libatomic.so");
    tk::write_file(scope / "lib/libatomic.so", "mine");
    auto refused = m::prepare_projection_change(db, installedBefore, before, db, installedAfter, after, {},
                                                scope, scope / "lib", home.dir().string());
    expect(fatal(!static_cast<bool>(refused)));
    expect(ne(refused.error().find("move it aside"), std::string::npos)) << refused.error();
    expect(eq(tk::read_file(scope / "lib/libatomic.so"), "mine"));
}};

// ── Copies where no link reaches (#755) ──────────────────────────────────

namespace {
// The filesystem as one that takes no link: a hard link across volumes on
// Windows, a FAT or exFAT mount anywhere. Files are placed by copying.
xlings::platform::FsCaps without_links_() {
    xlings::platform::FsCaps caps;
    caps.hard_links = false;
    caps.symlinks = false;
    caps.measured = true;
    return caps;
}
// A file of its own: not a link, not a second name of the source.
bool copied_(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(path, ec)) && !ec && fs::hard_link_count(path, ec) == 1;
}
nlohmann::json copies_(const fs::path& scope) {
    std::error_code ec;
    if (!fs::exists(scope / ".placed-files.json", ec)) return nlohmann::json::object();
    return nlohmann::json::parse(tk::read_file(scope / ".placed-files.json"));
}
std::expected<void, std::string> apply_(std::span<const m::AssetChange> changes,
                                        std::span<const m::AssetClaim> claims, const fs::path& scope,
                                        std::size_t* operations = nullptr) {
    auto prepared = m::preflight_materialization(changes, claims, scope);
    if (!prepared) return std::unexpected(prepared.error());
    auto applied = prepared->execute();
    if (!applied) return std::unexpected(applied.error());
    if (operations) *operations = applied->proofs().size();
    return applied->commit();
}
}  // namespace

UTest XvmMaterialize__AFileNoLinkReachesIsCopiedAndProvenByItsRecord{"XvmMaterialize.AFileNoLinkReachesIsCopiedAndProvenByItsRecord", tag{"area:xvm"}, clause{"PLACE-COPY-WHERE-NO-LINK"}, [] {
    auto home = tk::Home::isolated("asset-copy");
    const auto scope = home.dir() / "subos/default";
    fs::create_directories(scope);
    const auto source = home.dir() / "data/xpkgs/demo/1/share/demo.bash";
    tk::write_file(source, "complete -W one demo\n");
    const auto destination = scope / "usr/share/bash-completion/completions/demo";
    const std::vector<m::AssetChange> place{{source, destination}};
    const std::vector<m::AssetClaim> claims{{source, destination}};
    {
        xlings::platform::AssumedFsCaps noLinks(scope, without_links_());
        auto placed = apply_(place, {}, scope);
        expect(fatal(static_cast<bool>(placed))) << placed.error();
        expect(static_cast<bool>(copied_(destination)));
        expect(eq(tk::read_file(destination), "complete -W one demo\n"));
        expect(eq(fs::last_write_time(destination).time_since_epoch().count(), fs::last_write_time(source).time_since_epoch().count()));
        const auto record = copies_(scope);
        expect(fatal(static_cast<bool>(record["copies"].contains("usr/share/bash-completion/completions/demo")))) << record.dump();
        expect(eq(fs::path(record["copies"]["usr/share/bash-completion/completions/demo"][0]["source"].get<std::string>()), source.lexically_normal()));
        // What `self doctor` asks of a declared file that is not a link.
        expect(static_cast<bool>(m::placed_from(scope, destination, source)));
        expect(!static_cast<bool>(m::placed_from(scope, destination, home.dir() / "data/xpkgs/demo/2/share/demo.bash")));

        // Placed again as it is: nothing to do.
        std::size_t operations = 99;
        placed = apply_(place, claims, scope, &operations);
        expect(fatal(static_cast<bool>(placed))) << placed.error();
        expect(eq(operations, 0u));
    }
    // Removed with its package, where links are taken again: the copy is
    // proven by its record, and the record goes with it.
    auto removed = apply_(std::vector<m::AssetChange>{{{}, destination, true}}, claims, scope);
    expect(fatal(static_cast<bool>(removed))) << removed.error();
    std::error_code ec;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(destination, ec))));
    expect(!static_cast<bool>(fs::exists(scope / ".placed-files.json", ec)));
    // Where a link is taken, it is a link. A symbolic link proves itself and
    // is not recorded; a Windows hard link is (see the next case).
    auto linked = apply_(place, {}, scope);
    expect(fatal(static_cast<bool>(linked))) << linked.error();
    expect(!static_cast<bool>(copied_(destination)));
    expect(eq(fs::exists(scope / ".placed-files.json", ec), tk::is_windows));
}};

// A reinstall replaces the payload's files with new ones. A symbolic link
// still names the path; a Windows hard link holds the old file, and only its
// record says xlings placed it (#754: a revision's reinstall left a withdrawn
// completion behind on Windows, and refused to place it again).
UTest XvmMaterialize__AFileWhosePayloadWasReplacedIsStillXlingsOwn{"XvmMaterialize.AFileWhosePayloadWasReplacedIsStillXlingsOwn", tag{"area:xvm"}, clause{"PLACE-COPY-WHERE-NO-LINK"}, [] {
    auto home = tk::Home::isolated("asset-payload-replaced");
    const auto scope = home.dir() / "subos/default";
    fs::create_directories(scope);
    const auto source = home.dir() / "data/xpkgs/demo/1/share/demo.bash";
    tk::write_file(source, "complete -W one demo\n");
    const auto destination = scope / "usr/share/bash-completion/completions/demo";
    const std::vector<m::AssetChange> place{{source, destination}};
    const std::vector<m::AssetClaim> claims{{source, destination}};
    expect(fatal(static_cast<bool>(apply_(place, {}, scope))));

    // The package reinstalled: its file is a new one, later.
    const auto time = fs::last_write_time(source);
    fs::remove(source);
    tk::write_file(source, "complete -W one two demo\n");
    fs::last_write_time(source, time + std::chrono::seconds(10));
    auto placed = apply_(place, claims, scope);
    expect(fatal(static_cast<bool>(placed))) << placed.error();
    expect(eq(tk::read_file(destination), "complete -W one two demo\n"));

    // And again, then removed: still proven, and nothing is left.
    fs::remove(source);
    tk::write_file(source, "complete -W three demo\n");
    fs::last_write_time(source, time + std::chrono::seconds(20));
    auto removed = apply_(std::vector<m::AssetChange>{{{}, destination, true}}, claims, scope);
    expect(fatal(static_cast<bool>(removed))) << removed.error();
    std::error_code ec;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(destination, ec))));
    expect(!static_cast<bool>(fs::exists(scope / ".placed-files.json", ec)));
}};

UTest XvmMaterialize__AnEditedCopyIsTheUsersAndAnUnreadableRecordIsNamed{"XvmMaterialize.AnEditedCopyIsTheUsersAndAnUnreadableRecordIsNamed", tag{"area:xvm"}, clause{"PLACE-COPY-WHERE-NO-LINK"}, [] {
    auto home = tk::Home::isolated("asset-copy-edited");
    const auto scope = home.dir() / "subos/default";
    fs::create_directories(scope);
    xlings::platform::AssumedFsCaps noLinks(scope, without_links_());
    const auto source = home.dir() / "data/xpkgs/demo/1/lib/libdemo.so";
    tk::write_file(source, "payload");
    const auto destination = scope / "lib/libdemo.so";
    const std::vector<m::AssetClaim> claims{{source, destination}};
    expect(fatal(static_cast<bool>(apply_(std::vector<m::AssetChange>{{source, destination}}, {}, scope))));

    tk::write_file(destination, "the user's edit of it");
    expect(!static_cast<bool>(m::placed_from(scope, destination, source)));
    const std::vector<m::AssetChange> remove{{{}, destination, true}};
    const auto refused = m::preflight_materialization(remove, claims, scope);
    expect(fatal(!static_cast<bool>(refused)));
    expect(ne(refused.error().find("move it aside"), std::string::npos)) << refused.error();
    expect(eq(tk::read_file(destination), "the user's edit of it"));

    // A record that cannot be read proves nothing, and a copy that needs it
    // says which file it is and what to do.
    fs::remove(destination);
    tk::write_file(scope / ".placed-files.json", "{ not json");
    const auto unreadable = apply_(std::vector<m::AssetChange>{{source, destination}}, {}, scope);
    expect(fatal(!static_cast<bool>(unreadable)));
    expect(ne(unreadable.error().find(".placed-files.json"), std::string::npos)) << unreadable.error();
    expect(ne(unreadable.error().find("remove it"), std::string::npos)) << unreadable.error();
    std::error_code ec;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(destination, ec))));
}};

UTest XvmMaterialize__ACopyOfASourceThatChangedIsReplaced{"XvmMaterialize.ACopyOfASourceThatChangedIsReplaced", tag{"area:xvm"}, clause{"PLACE-COPY-WHERE-NO-LINK"}, [] {
    auto home = tk::Home::isolated("asset-copy-refresh");
    const auto scope = home.dir() / "subos/default";
    fs::create_directories(scope);
    xlings::platform::AssumedFsCaps noLinks(scope, without_links_());
    const auto source = home.dir() / "data/xpkgs/demo/1/share/demo.bash";
    tk::write_file(source, "complete -W one demo\n");
    const auto destination = scope / "usr/share/bash-completion/completions/demo";
    const std::vector<m::AssetChange> place{{source, destination}};
    const std::vector<m::AssetClaim> claims{{source, destination}};
    expect(fatal(static_cast<bool>(apply_(place, {}, scope))));

    // The package reinstalled in place: the same path, other bytes, later.
    tk::write_file(source, "complete -W one two demo\n");
    fs::last_write_time(source, fs::last_write_time(source) + std::chrono::seconds(10));
    std::size_t operations = 0;
    auto replaced = apply_(place, claims, scope, &operations);
    expect(fatal(static_cast<bool>(replaced))) << replaced.error();
    expect(eq(operations, 1u));
    expect(eq(tk::read_file(destination), "complete -W one two demo\n"));
    const auto record = copies_(scope)["copies"]["usr/share/bash-completion/completions/demo"];
    expect(fatal(eq(record.size(), 1u))) << record.dump();
    expect(eq(record[0]["source_time"].get<std::int64_t>(), static_cast<std::int64_t>(fs::last_write_time(source).time_since_epoch().count())));
}};

UTest XvmMaterialize__ACopyIsRecordedBeforeItIsPublishedAndARollbackTakesBoth{"XvmMaterialize.ACopyIsRecordedBeforeItIsPublishedAndARollbackTakesBoth", tag{"area:xvm"}, clause{"PLACE-COPY-WHERE-NO-LINK"}, [] {
    auto home = tk::Home::isolated("asset-copy-rollback");
    const auto scope = home.dir() / "subos/default";
    fs::create_directories(scope);
    xlings::platform::AssumedFsCaps noLinks(scope, without_links_());
    const auto source = home.dir() / "data/xpkgs/demo/1/share/demo.bash";
    tk::write_file(source, "complete -W one demo\n");
    const auto destination = scope / "usr/share/bash-completion/completions/demo";
    auto prepared = m::preflight_materialization(std::vector<m::AssetChange>{{source, destination}}, {}, scope);
    expect(fatal(static_cast<bool>(prepared))) << prepared.error();
    auto applied = prepared->execute();
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    expect(static_cast<bool>(copies_(scope)["copies"].contains("usr/share/bash-completion/completions/demo")));
    expect(fatal(static_cast<bool>(applied->rollback())));
    std::error_code ec;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(destination, ec))));
    expect(!static_cast<bool>(fs::exists(scope / ".placed-files.json", ec)));
}};
