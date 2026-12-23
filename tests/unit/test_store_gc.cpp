import luban.testkit;
import std;
import nlohmann.json;
import luban.platform;
import luban.subos.door;
import xlings.store;
import xlings.core.profile;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace st = xlings::store;
using Json = nlohmann::json;

// The store's collection keeps what the home references (xlings#712): the
// registrations, the links of the views, the closure of the install records'
// dependencies and the roots other programs hold. Before, it read the
// registrations alone and listed for removal a payload a SubOS's
// `usr/include/linux` linked into, and every payload mcpp had wired into a
// build.

namespace {

struct Store {
    tk::Home home;
    fs::path xpkgs;
    explicit Store(std::string_view name) : home(tk::Home::isolated(name)), xpkgs(home.dir() / "data/xpkgs") {
        tk::write_file(home.dir() / ".xlings.json", R"({"versions":{}})");
        tk::write_file(home.dir() / "subos/default/.xlings.json", R"({"workspace":{}})");
    }
    fs::path payload(std::string_view store, std::string_view version) const {
        const auto dir = xpkgs / store / version;
        tk::write_file(dir / "share/sentinel", std::string(store));
        return dir;
    }
    void resolution(const fs::path& payload, const fs::path& dependency) const {
        tk::write_file(payload / ".xlings-resolution.json", Json{
            {"package", "fixture:x@1"}, {"deps", Json::array({{
                {"spec", "dep"}, {"name", "fixture:dep"}, {"version", "1"},
                {"install_dir", dependency.string()}, {"source", "plan"}, {"libdirs", Json::array()}}})}}.dump());
    }
    fs::path root(std::string_view owner, std::string_view store, std::string_view version) const {
        const auto dir = home.dir() / "data/roots" / owner;
        fs::create_directories(dir);
        const auto at = dir / std::format("{}@{}", store, version);
        // Relative, the spelling a moved home keeps (docs/specs/store-roots.md).
        fs::create_directory_symlink(fs::path("../../xpkgs") / store / version, at);
        return at;
    }
    // A project that installed through this home, its state as given.
    fs::path project(std::string_view name, std::string_view state) const {
        const auto root = home.root() / "projects" / name;
        tk::write_file(root / ".xlings/.xlings.json", state);
        auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
        config["knownProjects"][root.string()] = {{"lastSeen", "2026-12-23T00:00:00Z"}};
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        return root;
    }
    // What the state of a project that uses `<store>/<version>` as `target` holds.
    std::string uses(std::string_view target, std::string_view store, std::string_view version) const {
        return Json{
            {"workspace", {{target, {{"active", version}, {"installed", Json::array({version})}}}}},
            {"versions", {{target, {{"type", "program"}, {"filename", target}, {"versions", {{version, {
                {"kind", "program"}, {"path", (xpkgs / store / version / "bin").string()}}}}}}}}}}.dump();
    }
};

}  // namespace

UTest StoreGc__AViewLinkADependencyClosureAndARootEachKeepTheirPayload{"StoreGc.AViewLinkADependencyClosureAndARootEachKeepTheirPayload", tag{"area:store"}, clause{"STORE-GC-REFERENCES"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "the fixture's links are symbolic links").str());
    Store s("store-gc-references");
    const auto viewed = s.payload("scode-x-linux-headers", "5.11.1");
    const auto rooted = s.payload("xim-x-gcc", "16.1.0");
    const auto depended = s.payload("xim-x-binutils", "2.42.1");
    const auto deeper = s.payload("xim-x-glibc", "2.44.3");
    const auto garbage = s.payload("xim-x-unused", "1.0.0");

    // A view: the SubOS's header farm links into the payload no registration names.
    fs::create_directories(s.home.dir() / "subos/default/usr/include");
    fs::create_directory_symlink(viewed / "share", s.home.dir() / "subos/default/usr/include/linux");
    // A root another program holds, and what its install record depends on, to the closure.
    const auto root = s.root("mcpp", "xim-x-gcc", "16.1.0");
    s.resolution(rooted, depended);
    s.resolution(depended, deeper);
    // A root whose payload is gone.
    const auto dangling = s.root("mcpp", "xim-x-gone", "9.9.9");

    expect(eq(xlings::profile::gc(s.home.dir(), /*dryRun=*/true), 0));
    expect(static_cast<bool>(fs::is_symlink(dangling))) << "a dry run changes nothing";
    expect(static_cast<bool>(fs::exists(garbage)));

    expect(eq(xlings::profile::gc(s.home.dir(), /*dryRun=*/false), 0));
    for (const auto& kept : {viewed, rooted, depended, deeper})
        expect(static_cast<bool>(fs::exists(kept / "share/sentinel"))) << kept;
    expect(!static_cast<bool>(fs::exists(garbage))) << "nothing references it";
    expect(static_cast<bool>(fs::is_symlink(root)));
    std::error_code ec;
    expect(!static_cast<bool>(fs::is_symlink(fs::symlink_status(dangling, ec)))) << "a dangling root is removed";
}};

UTest StoreGc__AProjectsPackageIsUsedWhereverTheCollectionIsRun{"StoreGc.AProjectsPackageIsUsedWhereverTheCollectionIsRun", tag{"area:store"}, clause{"STORE-GC-REFERENCES"}, [] {
    Store s("store-gc-project");
    const auto used = s.payload("xim-x-node", "22.0.0");
    const auto depended = s.payload("xim-x-openssl", "3.6.0");
    s.resolution(used, depended);
    const auto garbage = s.payload("xim-x-unused", "1.0.0");
    const auto project = s.project("site", s.uses("node", "xim-x-node", "22.0.0"));

    expect(eq(xlings::profile::gc(s.home.dir(), /*dryRun=*/false), 0));
    expect(static_cast<bool>(fs::exists(used / "share/sentinel"))) << "a project uses it, no SubOS does";
    expect(static_cast<bool>(fs::exists(depended / "share/sentinel"))) << "what it depends on is used with it";
    expect(!static_cast<bool>(fs::exists(garbage))) << "nothing uses it";

    fs::remove_all(project);
    expect(eq(xlings::profile::gc(s.home.dir(), /*dryRun=*/false), 0));
    expect(!static_cast<bool>(fs::exists(used))) << "a project that is gone uses nothing";
}};

UTest StoreGc__AProjectWhoseStateCannotBeReadRefusesTheCollection{"StoreGc.AProjectWhoseStateCannotBeReadRefusesTheCollection", tag{"area:store"}, clause{"STORE-GC-REFERENCES"}, [] {
    Store s("store-gc-unreadable-project");
    const auto unknown = s.payload("xim-x-node", "22.0.0");
    (void)s.project("site", "{not json");
    expect(eq(xlings::profile::gc(s.home.dir(), /*dryRun=*/false), 1)) << "could not read is not uses nothing";
    expect(static_cast<bool>(fs::exists(unknown / "share/sentinel")));
}};

UTest StoreGc__RootsThatCannotBeReadRefuseTheCollection{"StoreGc.RootsThatCannotBeReadRefuseTheCollection", tag{"area:store"}, clause{"STORE-GC-REFERENCES"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "permissions are POSIX's").str());
    if (luban::subos::door::is_admin()) skip((std::ostringstream{} << "root reads a directory whatever its mode").str());
    Store s("store-gc-unreadable-roots");
    const auto rooted = s.payload("xim-x-gcc", "16.1.0");
    (void)s.root("mcpp", "xim-x-gcc", "16.1.0");
    const auto owner = s.home.dir() / "data/roots/mcpp";
    fs::permissions(owner, fs::perms::none, fs::perm_options::replace);
    const int rc = xlings::profile::gc(s.home.dir(), /*dryRun=*/false);
    fs::permissions(owner, fs::perms::owner_all, fs::perm_options::replace);
    expect(eq(rc, 1)) << "could not read is not references nothing";
    expect(static_cast<bool>(fs::exists(rooted / "share/sentinel")));
}};

UTest StoreGc__AnUnreadableInstallRecordRefusesTheCollection{"StoreGc.AnUnreadableInstallRecordRefusesTheCollection", tag{"area:store"}, clause{"STORE-GC-REFERENCES"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "the fixture's links are symbolic links").str());
    Store s("store-gc-unreadable-record");
    const auto rooted = s.payload("xim-x-gcc", "16.1.0");
    const auto unused = s.payload("xim-x-unused", "1.0.0");
    (void)s.root("mcpp", "xim-x-gcc", "16.1.0");
    tk::write_file(rooted / ".xlings-resolution.json", "{not json");
    expect(eq(xlings::profile::gc(s.home.dir(), /*dryRun=*/false), 1));
    expect(static_cast<bool>(fs::exists(unused / "share/sentinel"))) << "a refusal removes nothing";
}};

UTest StoreGc__ARootNamesItsPayloadByItsTarget{"StoreGc.ARootNamesItsPayloadByItsTarget", tag{"area:store"}, clause{"STORE-GC-REFERENCES"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "the fixture's links are symbolic links").str());
    Store s("store-gc-root-scan");
    const auto payload = s.payload("xim-x-gcc", "16.1.0");
    (void)s.root("mcpp", "xim-x-gcc", "16.1.0");
    // Not a root: a file, and a link to something inside a payload.
    tk::write_file(s.home.dir() / "data/roots/mcpp/notes.txt", "x");
    fs::create_symlink(payload / "share/sentinel", s.home.dir() / "data/roots/mcpp/inside@1");
    auto scan = st::read_roots(s.home.dir() / "data");
    expect(fatal(static_cast<bool>(scan))) << scan.error();
    expect(fatal(eq(scan->live.size(), 1u)));
    expect(eq(scan->live.front().owner, "mcpp"));
    expect(eq(st::payload_key(scan->live.front().payload), "xim-x-gcc/16.1.0"));
    expect(eq(scan->ignored.size(), 2u));
    expect(static_cast<bool>(scan->dangling.empty()));
    auto none = st::read_roots(s.home.dir() / "absent");
    expect(fatal(static_cast<bool>(none)));
    expect(static_cast<bool>(none->live.empty()));
}};
