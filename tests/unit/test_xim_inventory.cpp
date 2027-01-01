import std;
import xlings.core.xim.inventory;
import xlings.core.xvm.types;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using namespace xlings::xim;

UTest XimInventory__StoreNamesPreserveCanonicalIdentity{"XimInventory.StoreNamesPreserveCanonicalIdentity", [] {
    expect(eq(identity_from_store_name("mcpp"), (std::pair<std::string, std::string>{"", "mcpp"})));
    expect(eq(identity_from_store_name("d2x-x-mcpp"), (std::pair<std::string, std::string>{"d2x", "mcpp"})));
}};

UTest XimInventory__WorkspaceStateDrivesExactInventoryAndMissingPayloadIsVisible{"XimInventory.WorkspaceStateDrivesExactInventoryAndMissingPayloadIsVisible", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-{}", std::chrono::steady_clock::now()
            .time_since_epoch().count());
    fs::create_directories(root / "xpkgs" / "orphan" / "9.9.9");
    std::ofstream(root / "xpkgs" / "orphan" / "9.9.9" / "file") << "orphan";
    fs::create_directories(root / "xpkgs" / "ns-x-tool" / "1.2.3");
    std::ofstream(root / "xpkgs" / "ns-x-tool" / "1.2.3" / "tool") << "ok";

    xlings::xvm::VersionDB db;
    std::vector<InventoryWorkspace> workspaces{
        {.name = "default",
         .active = {{"tool", "ns:1.2.3"}},
         .installed = {{"tool", {"ns:1.2.3", "ns:1.2.2"}}},
         .current = true},
        {.name = "other",
         .installed = {{"tool", {"ns:1.2.3"}}}},
    };
    xlings::xim::detail::MetadataLookup metadata{std::map<std::string, xlings::xim::detail::CatalogMetadata>{}};
    auto records = xlings::xim::detail::assemble_inventory(
        db, workspaces, root / "xpkgs", metadata, true);

    expect(fatal(eq(records.size(), 2u)));
    expect(eq(records[0].canonicalName, "ns:tool"));
    expect(eq(records[0].version, "1.2.3"));
    expect(eq(records[0].suboses, (std::set<std::string>{"default", "other"})));
    expect(static_cast<bool>(records[0].inCurrentSubos));
    expect(static_cast<bool>(records[0].payloadPresent));
    expect(static_cast<bool>(records[0].active));
    expect(eq(records[0].degradedReason, "index entry unavailable"));
    expect(eq(records[1].version, "1.2.2"));
    expect(!static_cast<bool>(records[1].payloadPresent));
    expect(eq(records[1].degradedReason, "payload missing"));
    expect(static_cast<bool>(std::ranges::none_of(records, [](const auto& record) {
        return record.name == "orphan";
    })));

    fs::remove_all(root);
}};

// `sqlite` gives `sqlite3`: its declared version selects by no record of its own, and what is installed of it here is
// another platform's. The declaration is that release's row; where nothing of it is installed it is its own.
UTest XimInventory__ADeclarationIsTheRowOfWhatIsInstalledForIt{"XimInventory.ADeclarationIsTheRowOfWhatIsInstalledForIt", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-declared-{}",
                      std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(root / "xpkgs/ns-x-sqlite/3.53.4+openkal");
    std::ofstream(root / "xpkgs/ns-x-sqlite/3.53.4+openkal/sqlite3") << "ok";

    xlings::xvm::VersionDB db;
    std::vector<InventoryWorkspace> workspaces{
        {.name = "default",
         .active = {{"sqlite", "ns:3.53.4"}, {"lua", "ns:5.5.1"}},
         .installed = {{"sqlite", {"ns:3.53.4+openkal"}}},
         .current = true},
    };
    xlings::xim::detail::MetadataLookup metadata{std::map<std::string, xlings::xim::detail::CatalogMetadata>{}};
    const auto records = xlings::xim::detail::assemble_inventory(
        db, workspaces, root / "xpkgs", metadata, true);

    expect(fatal(eq(records.size(), 2u)));
    expect(eq(records[0].canonicalName, "ns:lua"));
    expect(!static_cast<bool>(records[0].payloadPresent));
    expect(eq(records[1].canonicalName, "ns:sqlite"));
    expect(eq(records[1].version, "3.53.4+openkal"));
    expect(static_cast<bool>(records[1].payloadPresent));

    fs::remove_all(root);
}};

UTest XimInventory__InstallerMetadataRetainsPackagesWithoutTargets{"XimInventory.InstallerMetadataRetainsPackagesWithoutTargets", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-marker-{}",
            std::chrono::steady_clock::now().time_since_epoch().count());
    const auto payload = root / "xpkgs" / "data-only" / "2.0.0";
    fs::create_directories(payload);
    std::ofstream(payload / ".xim-installed") << "";

    xlings::xvm::VersionDB db;
    std::vector<InventoryWorkspace> workspaces;
    xlings::xim::detail::MetadataLookup metadata{std::map<std::string, xlings::xim::detail::CatalogMetadata>{}};
    auto records = xlings::xim::detail::assemble_inventory(
        db, workspaces, root / "xpkgs", metadata, true);

    expect(fatal(eq(records.size(), 1u)));
    expect(eq(records[0].canonicalName, "data-only"));
    expect(eq(records[0].version, "2.0.0"));
    expect(static_cast<bool>(records[0].payloadPresent));
    fs::remove_all(root);
}};

UTest XimInventory__MissingPayloadRootIsAnEmptyInventory{"XimInventory.MissingPayloadRootIsAnEmptyInventory", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-empty-{}",
            std::chrono::steady_clock::now().time_since_epoch().count());
    fs::remove_all(root);

    xlings::xvm::VersionDB db;
    std::vector<InventoryWorkspace> workspaces;
    xlings::xim::detail::MetadataLookup metadata{std::map<std::string, xlings::xim::detail::CatalogMetadata>{}};
    const auto records = xlings::xim::detail::assemble_inventory(
        db, workspaces, root / "xpkgs", metadata, true);

    expect(static_cast<bool>(records.empty()));
}};

// A package from a project-scoped index repo installs under the PROJECT data
// dir. Deriving every payload path from one global store root reported all of
// them as "degraded: payload missing" while the payload sat where the match
// said it would.
UTest XimInventory__PayloadPathFollowsTheRepoScope{"XimInventory.PayloadPathFollowsTheRepoScope", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-scope-{}",
                      std::chrono::steady_clock::now().time_since_epoch().count());
    const auto globalStore = root / "global" / "xpkgs";
    const auto projectStore = root / "project" / "xpkgs";
    fs::create_directories(projectStore / "proj-x-tool" / "1.0.0");
    std::ofstream(projectStore / "proj-x-tool" / "1.0.0" / "tool") << "ok";
    fs::create_directories(globalStore);

    xlings::xvm::VersionDB db;
    std::vector<InventoryWorkspace> workspaces{
        {.name = "default",
         .installed = {{"tool", {"proj:1.0.0"}}},
         .current = true},
    };
    xlings::xim::detail::MetadataLookup metadata{std::map<std::string, xlings::xim::detail::CatalogMetadata>{
        {"proj-x-tool", {.namespaceName = "proj",
                         .name = "tool",
                         .canonicalName = "proj:tool",
                         .description = "project-scoped",
                         .storeRoot = projectStore}},
    }};
    const auto records = xlings::xim::detail::assemble_inventory(
        db, workspaces, globalStore, metadata, false);

    expect(fatal(eq(records.size(), 1u)));
    expect(eq(records[0].canonicalName, "proj:tool"));
    expect(static_cast<bool>(records[0].payloadPresent))
        << "payload path resolved against the global store: "
        << records[0].payloadPath.string();
    expect(static_cast<bool>(records[0].degradedReason.empty()));

    fs::remove_all(root);
}};

UTest XimInventory__ProjectStampOverridesWorkspaceCatalogStoreRoot{"XimInventory.ProjectStampOverridesWorkspaceCatalogStoreRoot", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-stamp-authority-{}",
                      std::chrono::steady_clock::now().time_since_epoch().count());
    const auto globalStore = root / "global" / "xpkgs";
    const auto projectStore = root / "project" / "xpkgs";
    const auto relative = fs::path("proj-x-tool") / "1.0.0";
    fs::create_directories(globalStore / relative);
    fs::create_directories(projectStore / relative);
    std::ofstream(globalStore / relative / ".xpkg-install.json") << "{}";
    std::ofstream(projectStore / relative / ".xpkg-install.json") << "{}";
    std::ofstream(globalStore / relative / "global") << "global";
    std::ofstream(projectStore / relative / "project") << "project";

    xlings::xvm::VersionDB db;
    std::vector<InventoryWorkspace> workspaces{
        {.name = "default",
         .installed = {{"tool", {"proj:1.0.0"}}},
         .current = true},
    };
    xlings::xim::detail::MetadataLookup metadata{std::map<std::string, xlings::xim::detail::CatalogMetadata>{
        {"proj-x-tool", {.namespaceName = "proj",
                         .name = "tool",
                         .canonicalName = "proj:tool",
                         .description = "global catalog match",
                         .storeRoot = globalStore}},
    }};
    const std::array stores{projectStore, globalStore};

    const auto records = xlings::xim::detail::assemble_inventory(
        db, workspaces, stores, metadata, {},
        xlings::xim::detail::CoordinateMatch::contains);

    expect(fatal(eq(records.size(), 1u)));
    expect(eq(records[0].payloadPath, projectStore / relative));
    expect(static_cast<bool>(records[0].payloadPresent));

    fs::remove_all(root);
}};

// ── the filtered query must not be narrower than filtering the full one ──
//
// `list <filter>` skips a workspace pair before resolving it, using a cheap
// over-approximation of the owner candidates. If that approximation is ever
// narrower than the real resolution, the filtered query silently omits a row
// the plain query shows -- and nothing in the output says so. This test states
// the relationship as an invariant rather than testing one hand-picked case.
//
// The fixture is the shape the approximation used to miss: `pair` has no
// outgoing edges at all, and its owner is only reachable by first walking
// BACKWARDS to the peer that binds it.
namespace {

std::set<std::string> canonical_names(
        const std::vector<InstalledPackageRecord>& records) {
    std::set<std::string> names;
    for (const auto& record : records) names.insert(record.canonicalName);
    return names;
}

xlings::xvm::VersionDB incoming_only_owner_db() {
    xlings::xvm::VersionDB db;
    // owner@1 binds member@1, and member@1 binds nothing. Reaching "owner"
    // from "member" requires the reverse edge.
    xlings::xvm::VInfo owner;
    owner.versions["1"] = {};
    owner.bindings["member"]["1"] = "1";
    db["owner"] = std::move(owner);

    xlings::xvm::VInfo member;
    member.versions["1"] = {};
    db["member"] = std::move(member);
    return db;
}

}  // namespace

UTest XimInventoryFilter__AFilteredQueryEqualsFilteringTheFullQuery{"XimInventoryFilter.AFilteredQueryEqualsFilteringTheFullQuery", [] {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()
        / std::format("xlings-inventory-filter-{}",
                      std::chrono::steady_clock::now()
                          .time_since_epoch().count());
    const auto store = root / "xpkgs";
    fs::create_directories(store);

    const auto db = incoming_only_owner_db();
    std::vector<InventoryWorkspace> workspaces{
        {.name = "default",
         .installed = {{"member", {"1"}}},
         .current = true},
    };
    xlings::xim::detail::MetadataLookup full{std::map<std::string, xlings::xim::detail::CatalogMetadata>{}};
    const std::array roots{store};
    const auto everything = xlings::xim::detail::assemble_inventory(
        db, workspaces, roots, full, {}, xlings::xim::detail::CoordinateMatch::contains);

    for (const auto& name : canonical_names(everything)) {
        xlings::xim::detail::MetadataLookup scoped{
            std::map<std::string, xlings::xim::detail::CatalogMetadata>{}};
        const auto filtered = xlings::xim::detail::assemble_inventory(
            db, workspaces, roots, scoped, name,
            xlings::xim::detail::CoordinateMatch::contains);
        expect(eq(canonical_names(filtered), std::set<std::string>{name}))
            << "`list " << name << "` does not agree with filtering `list`";
    }

    fs::remove_all(root);
}};

// The reverse walk is what makes the above hold; state it directly so a
// regression names the mechanism instead of only the symptom.
UTest XimInventoryFilter__TheSkipDecisionFollowsEdgesBackwards{"XimInventoryFilter.TheSkipDecisionFollowsEdgesBackwards", [] {
    const auto db = incoming_only_owner_db();
    const auto incoming = xlings::xim::detail::build_incoming_edges(db);
    const auto blind = xlings::xim::detail::shallow_owner_candidates_for(
        db, {"member", "1"}, nullptr);
    const auto full = xlings::xim::detail::shallow_owner_candidates_for(
        db, {"member", "1"}, &incoming);

    const auto names = [](const auto& candidates) {
        std::set<std::string> out;
        for (const auto& c : candidates) out.insert(c.package);
        return out;
    };
    expect(!static_cast<bool>(names(blind).contains("owner")))
        << "fixture no longer exercises the reverse edge";
    expect(static_cast<bool>(names(full).contains("owner")));
}};
