// The registration record's identity (design 2026-12-11 §5.5): what a home writes, and how a record
// of this home, of an older client, of another home or of no store is read.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.xvm.types;
import xlings.core.xvm.db;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace xvm = xlings::xvm;
using Json = nlohmann::json;

namespace {

const std::string kHome = "/h/.xlings";

Json versions_(Json entry) {
    return Json{{"tool", {{"type", "program"}, {"filename", "tool"}, {"versions", {{"1.0.0", std::move(entry)}}}}}};
}

const xvm::VData& data_(const xvm::VersionDB& db) { return db.at("tool").versions.at("1.0.0"); }

}  // namespace

UTest XvmRecordIdentity__AHomesPayloadIsWrittenByIdentity{"XvmRecordIdentity.AHomesPayloadIsWrittenByIdentity", tag{"area:xvm"}, clause{"RECORD-IDENTITY-MIGRATION"}, [] {
    auto db = xvm::versions_from_json(versions_(Json{{"path", kHome + "/data/xpkgs/xim-x-tool/1.0.0/bin"},
                                                     {"includedir", kHome + "/data/xpkgs/xim-x-tool/1.0.0/include"}}));
    const auto record = xvm::versions_to_record(db, kHome);
    const auto& entry = record["tool"]["versions"]["1.0.0"];
    expect(eq(entry["payload"], Json{{"package", "xim:tool"}, {"version", "1.0.0"}, {"store", "home"}})) << entry.dump();
    expect(eq(entry.value("dir", ""), "bin"));
    // Beside it, derived, for the clients before this one.
    expect(eq(entry.value("path", ""), kHome + "/data/xpkgs/xim-x-tool/1.0.0/bin"));
    // Read back in another home: the same identity in that home's store.
    const auto there = xvm::versions_from_record(record, "/other/.xlings");
    expect(eq(data_(there).path, "/other/.xlings/data/xpkgs/xim-x-tool/1.0.0/bin"));
    expect(eq(data_(there).includedir, "/other/.xlings/data/xpkgs/xim-x-tool/1.0.0/include")) << "another home's store";
    // A primary index's bare store name, and the payload root itself.
    auto bare = xvm::versions_from_json(versions_(Json{{"path", kHome + "/data/xpkgs/tool/1.0.0"}}));
    const auto bareRecord = xvm::versions_to_record(bare, kHome);
    expect(eq(bareRecord["tool"]["versions"]["1.0.0"]["payload"].value("package", ""), "tool"));
    expect(!static_cast<bool>(bareRecord["tool"]["versions"]["1.0.0"].contains("dir")));
    expect(eq(data_(xvm::versions_from_record(bareRecord, kHome)).path, kHome + "/data/xpkgs/tool/1.0.0"));
    expect(!static_cast<bool>(xvm::record_names_paths(record, kHome)));
}};

UTest XvmRecordIdentity__AnOlderRecordIsReadAsAnIdentity{"XvmRecordIdentity.AnOlderRecordIsReadAsAnIdentity", tag{"area:xvm"}, clause{"RECORD-IDENTITY-MIGRATION"}, clause{"SCOPE-FOREIGN-RECORD"}, [] {
    // This home's path: what the migration step brings forward.
    const auto older = versions_(Json{{"path", kHome + "/data/xpkgs/xim-x-tool/1.0.0/bin"}});
    expect(static_cast<bool>(xvm::record_names_paths(older, kHome)));
    expect(eq(data_(xvm::versions_from_record(older, kHome)).path, kHome + "/data/xpkgs/xim-x-tool/1.0.0/bin"));
    // The home's own terms.
    const auto marked = versions_(Json{{"path", "${XLINGS_HOME}/data/xpkgs/xim-x-tool/1.0.0/bin"}});
    expect(eq(data_(xvm::versions_from_record(marked, kHome)).path, kHome + "/data/xpkgs/xim-x-tool/1.0.0/bin"));
    // Another home's store, by its shape: this home's store.
    const auto foreign = versions_(Json{{"path", "/elsewhere/.xlings/data/xpkgs/xim-x-tool/1.0.0/bin"}});
    expect(!static_cast<bool>(xvm::record_names_paths(foreign, kHome)));
    expect(eq(data_(xvm::versions_from_record(foreign, kHome)).path, kHome + "/data/xpkgs/xim-x-tool/1.0.0/bin"));
    // No store at all: a host program, kept as it is.
    const auto external = versions_(Json{{"path", "/usr/local/bin"}});
    expect(eq(data_(xvm::versions_from_record(external, kHome)).path, "/usr/local/bin"));
    // A borrowed registration names its source's store: kept as it is.
    const auto borrowed = versions_(Json{{"path", "/run/source/data/xpkgs/xim-x-tool/1.0.0/bin"},
                                         {"layer", {{"home", "/source"}, {"scope", "default"}}}});
    const auto kept = xvm::versions_from_record(borrowed, kHome);
    expect(eq(data_(kept).path, "/run/source/data/xpkgs/xim-x-tool/1.0.0/bin"));
    expect(!static_cast<bool>(xvm::versions_to_record(kept, kHome)["tool"]["versions"]["1.0.0"].contains("payload")));
}};

UTest XvmRecordIdentity__AnIdentityThatCannotBeReadIsNamedAndKept{"XvmRecordIdentity.AnIdentityThatCannotBeReadIsNamedAndKept", tag{"area:xvm"}, clause{"RECORD-IDENTITY-MIGRATION"}, [] {
    const auto unreadable = versions_(Json{{"payload", {{"package", 7}}}, {"path", "${XLINGS_HOME}/data/xpkgs/xim-x-tool/1.0.0"}});
    const auto db = xvm::versions_from_record(unreadable, kHome);
    expect(eq(data_(db).path, std::string())) << "not a location to use";
    expect(fatal(eq(data_(db).bindingIntegrityIssues.size(), 1u)));
    expect(eq(data_(db).bindingIntegrityIssues.front().code, "payload-identity-unreadable"));
    const auto written = xvm::versions_to_record(db, kHome);
    expect(eq(written["tool"]["versions"]["1.0.0"]["payload"], Json{{"package", 7}})) << written.dump();
    // Another store than the home's is not one this client reads: named, not guessed.
    const auto other = versions_(Json{{"payload", {{"package", "xim:tool"}, {"version", "1.0.0"}, {"store", "system"}}}});
    expect(eq(data_(xvm::versions_from_record(other, kHome)).bindingIntegrityIssues.size(), 1u));
}};
