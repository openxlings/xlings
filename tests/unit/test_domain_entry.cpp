import luban.testkit;
import std;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer;
import xlings.core.entry_binary;
import xlings.core.xvm.shim_identity;
import nlohmann.json;
import luban.sha.sha256;
import xlings.core.xvm.lock;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace domain = xlings::home::prefix_domain;
namespace producer = xlings::home::domain_producer;
using Json = nlohmann::json;

namespace {
fs::path client_(const fs::path& path, std::string_view version) {
    tk::write_file(path, "#!/bin/sh\nprintf 'xlings " + std::string(version) + "\\n'\n# " +
                        xlings::xvm::multicall_statement() + "\n");
    fs::permissions(path, fs::perms::owner_all, fs::perm_options::replace);
    return path;
}
Json record_(const domain::Domain& selected) {
    return Json::parse(tk::read_file(selected.physicalHome / ".xlings-domain-entry.json"));
}
void write_record_(const domain::Domain& selected, const Json& record) {
    tk::write_file(selected.physicalHome / ".xlings-domain-entry.json", record.dump());
}
}

UTest DomainEntry__FollowsTheCurrentCallerAcrossPathsAndSamePathUpgrades{"DomainEntry.FollowsTheCurrentCallerAcrossPathsAndSamePathUpgrades", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, clause{"DOM-BUILD-INSIDE"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-upgrade");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected))) << selected.error();
    const auto first = client_(home.root() / "old-build/xlings", "2026.10.7.1");
    const auto next = client_(home.root() / "different-build/xlings", "2026.10.8.1");
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    const auto entry = selected->physicalHome / "bin/xlings";
    expect(eq(record_(*selected)["schema"], 2));
    expect(eq(record_(*selected)["sha256"], *luban::sha256::hex_file(first)));
    tk::write_file(selected->physicalHome / "data/keep", "scope data remains");
    expect(fatal(static_cast<bool>(producer::refresh_entry(*selected, next))));
    expect(eq(tk::read_file(entry), tk::read_file(next)));
    expect(eq(record_(*selected)["source"], fs::canonical(next).generic_string()));
    client_(next, "2026.10.8.2");
    expect(fatal(static_cast<bool>(producer::refresh_entry(*selected, next))));
    expect(eq(tk::read_file(entry), tk::read_file(next)));
    expect(eq(record_(*selected)["state"], "ready"));
    expect(eq(record_(*selected)["sha256"], *luban::sha256::hex_file(next)));
    expect(eq(tk::read_file(selected->physicalHome / "data/keep"), "scope data remains"));
}};

UTest DomainEntry__RefusesUnknownOrModifiedEntriesAndUnmarkedSources{"DomainEntry.RefusesUnknownOrModifiedEntriesAndUnmarkedSources", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-foreign");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected)));
    const auto first = client_(home.root() / "client-one", "2026.10.7.1");
    const auto next = client_(home.root() / "client-two", "2026.10.8.1");
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    const auto entry = selected->physicalHome / "bin/xlings";
    const auto proof = selected->physicalHome / ".xlings-domain-entry.json";
    const auto before = tk::read_file(proof);
    tk::write_file(entry, "user custom client");
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(tk::read_file(entry), "user custom client"));
    expect(eq(tk::read_file(proof), before));
    fs::remove(proof);
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(tk::read_file(entry), "user custom client"));
    tk::write_file(proof, before);
    tk::write_file(entry, tk::read_file(first));
    tk::write_file(next, "foreign executable");
    const auto foreign = producer::refresh_entry(*selected, next);
    expect(fatal(!foreign.has_value()));
    // The refusal says what sets a home up: the file met here is mostly the script of an unpacked release.
    expect(foreign.error().contains("`xlings self install`")) << foreign.error();
    expect(eq(tk::read_file(entry), tk::read_file(first)));
    expect(eq(tk::read_file(proof), before));
    tk::write_file(proof, "{invalid");
    expect(!static_cast<bool>(producer::refresh_entry(*selected, first)));
    expect(eq(tk::read_file(proof), "{invalid"));
}};

UTest DomainEntry__RecoversOnlyTheOldOrNewDigestAuthorizedByTheJournal{"DomainEntry.RecoversOnlyTheOldOrNewDigestAuthorizedByTheJournal", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-journal");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected)));
    const auto first = client_(home.root() / "client-one", "2026.10.7.1");
    const auto next = client_(home.root() / "client-two", "2026.10.8.1");
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    const auto entry = selected->physicalHome / "bin/xlings";
    const auto initial = record_(*selected);
    auto pending = initial;
    pending["state"] = "pending";
    pending["pending_sha256"] = *luban::sha256::hex_file(next);
    const auto interruptedStage = fs::path(entry.string() + ".xlings.new");
    pending["pending_staging"] = interruptedStage.generic_string();
    tk::write_file(interruptedStage, tk::read_file(next));
    write_record_(*selected, pending);
    expect(fatal(static_cast<bool>(producer::refresh_entry(*selected, next))));
    expect(eq(record_(*selected)["state"], "ready"));
    expect(!static_cast<bool>(fs::exists(interruptedStage)));
    expect(eq(tk::read_file(entry), tk::read_file(next)));
    // Model a crash after the executable swap but before the proof commit.
    write_record_(*selected, pending);
    expect(fatal(static_cast<bool>(producer::refresh_entry(*selected, next))));
    expect(eq(record_(*selected)["sha256"], *luban::sha256::hex_file(next)));
    expect(!static_cast<bool>(record_(*selected).contains("pending_sha256")));
    write_record_(*selected, pending);
    tk::write_file(entry, "an unauthorized third client");
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(tk::read_file(entry), "an unauthorized third client"));
    expect(eq(record_(*selected), pending));
}};

UTest DomainEntry__MigratesLegacyOnlyWhenItsOriginalBytesAreStillProved{"DomainEntry.MigratesLegacyOnlyWhenItsOriginalBytesAreStillProved", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-legacy");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected)));
    const auto first = client_(home.root() / "original-build", "2026.10.7.1");
    const auto next = client_(home.root() / "new-build", "2026.10.8.1");
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    write_record_(*selected, Json{{"schema", 1}, {"source", first.generic_string()}});
    expect(fatal(static_cast<bool>(producer::refresh_entry(*selected, next))));
    expect(eq(record_(*selected)["schema"], 2));
    const auto entry = selected->physicalHome / "bin/xlings";
    const auto before = tk::read_file(entry);
    write_record_(*selected, Json{{"schema", 1}, {"source", first.generic_string()}});
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(tk::read_file(entry), before));
    expect(eq(record_(*selected)["schema"], 1));
}};

UTest DomainEntry__PreservesUnknownStagingAndRejectsChangedAuthority{"DomainEntry.PreservesUnknownStagingAndRejectsChangedAuthority", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-authority");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected)));
    const auto first = client_(home.root() / "client-one", "2026.10.7.1");
    const auto next = client_(home.root() / "client-two", "2026.10.8.1");
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    const auto entry = selected->physicalHome / "bin/xlings";
    const auto before = record_(*selected);
    const auto staging = fs::path(entry.string() + ".xlings.new");
    tk::write_file(staging, "user-owned staging name");
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(tk::read_file(staging), "user-owned staging name"));
    expect(eq(record_(*selected), before));
    fs::remove(staging);
    auto marker = Json::parse(tk::read_file(selected->physicalHome / ".xlings-domain.json"));
    marker["extension"] = "changed domain authority";
    tk::write_file(selected->physicalHome / ".xlings-domain.json", marker.dump());
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(tk::read_file(entry), tk::read_file(first)));
    expect(eq(record_(*selected), before));
}};

UTest DomainEntry__LockRefusalCannotPublishTheEntryOrJournal{"DomainEntry.LockRefusalCannotPublishTheEntryOrJournal", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-locked");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected)));
    const auto first = client_(home.root() / "client-one", "2026.10.7.1");
    const auto next = client_(home.root() / "client-two", "2026.10.8.1");
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    const auto entry = selected->physicalHome / "bin/xlings";
    const auto before = record_(*selected);
    const auto lockPath = xlings::xvm::state_lock_path(selected->physicalHome);
    fs::remove(lockPath);
    fs::create_directory(lockPath);
    tk::write_file(lockPath / "sentinel", "unwritable lock path remains");
    expect(!static_cast<bool>(producer::refresh_entry(*selected, next)));
    expect(eq(record_(*selected), before));
    expect(eq(tk::read_file(entry), tk::read_file(first)));
    expect(eq(tk::read_file(lockPath / "sentinel"), "unwritable lock path remains"));
}};

UTest DomainEntry__CarriesTheProgramsAnOlderArchivePlacedBesideTheEntry{"DomainEntry.CarriesTheProgramsAnOlderArchivePlacedBesideTheEntry", tag{"area:home"}, clause{"DOM-BOOTSTRAP"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip((std::ostringstream{} << "private domains use POSIX namespaces").str());
    auto home = tk::Home::isolated("domain-entry-companions");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected)));
    const auto first = client_(home.root() / "client-one", "2026.10.7.1");
    const auto bin = selected->physicalHome / "bin";
    tk::write_file(home.dir() / "bin/companion-a", "a one\n");
    tk::write_file(home.dir() / "bin/companion-b", "b one\n");
    tk::write_file(home.dir() / "bin/.not-a-program", "hidden\n");
    // The root a domain makes is laid out from the domain's bin: the programs are there by then.
    expect(fatal(static_cast<bool>(producer::prepare(*selected, first))));
    expect(eq(tk::read_file(bin / "companion-a"), "a one\n"));
    expect(eq(tk::read_file(bin / "companion-b"), "b one\n"));
    expect(!fs::exists(bin / ".not-a-program"));
    // A program that differs is replaced whole, one that does not is left, and no staged name stays.
    tk::write_file(home.dir() / "bin/companion-a", "a two\n");
    expect(fatal(static_cast<bool>(producer::refresh_entry(*selected, first))));
    expect(eq(tk::read_file(bin / "companion-a"), "a two\n"));
    expect(eq(tk::read_file(bin / "companion-b"), "b one\n"));
    expect(!fs::exists(bin / ".companion-a.new"));
    // Without any beside the entry, nothing is placed.
    auto bare = tk::Home::isolated("domain-entry-no-companions");
    auto bareDomain = domain::resolve(bare.dir(), "/xlings", bare.root() / "absent-system");
    expect(fatal(static_cast<bool>(bareDomain)));
    expect(fatal(static_cast<bool>(producer::prepare(*bareDomain, client_(bare.root() / "client", "2026.10.7.1")))));
    std::vector<std::string> placed;
    for (const auto& item : fs::directory_iterator(bareDomain->physicalHome / "bin")) placed.push_back(item.path().filename().string());
    expect(eq(placed, std::vector<std::string>{"xlings"}));
}};

// An index the owner reads from a directory of theirs is a link in their home, and that directory is not there inside.
UTest DomainEntry__AnIndexTheOwnerLinksIsCarriedAsItsFiles{"DomainEntry.AnIndexTheOwnerLinksIsCarriedAsItsFiles", tag{"area:home"}, clause{"DOM-INDEX-CARRIED"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (tk::is_windows) skip("private domains use POSIX namespaces");
    auto home = tk::Home::isolated("domain-entry-index");
    auto selected = domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(selected))) << selected.error();
    const auto client = client_(home.root() / "client", "2026.10.7.1");
    const auto mine = home.root() / "my-index", extension = home.root() / "my-extension";
    tk::write_file(mine / "pkgs/d/demo.lua", "demo 1");
    tk::write_file(mine / ".git/objects/pack", "history");
    tk::write_file(extension / "pkgs/e/extra.lua", "extra");
    fs::create_directories(home.dir() / "data/xim-index-repos");
    fs::create_directory_symlink(mine, home.dir() / "data/xim-pkgindex");
    fs::create_directory_symlink(extension, home.dir() / "data/xim-index-repos/ext");
    const auto carried = selected->physicalHome / "data/xim-pkgindex";
    const auto prepared = [&] {
        const auto done = producer::prepare(*selected, client);
        expect(fatal(done.has_value())) << done.error();
    };
    prepared();
    expect(fatal(!fs::is_symlink(carried) && fs::is_directory(carried)));
    expect(eq(tk::read_file(carried / "pkgs/d/demo.lua"), "demo 1"));
    expect(!fs::exists(carried / ".git"));
    expect(eq(tk::read_file(selected->physicalHome / "data/xim-index-repos/ext/pkgs/e/extra.lua"), "extra"));

    // It says no version, and is followed all the same; a link made inside is no way to write to the owner's.
    tk::write_file(mine / "pkgs/d/demo.lua", "demo 2");
    fs::remove_all(carried);
    fs::create_directory_symlink(mine, carried);
    fs::remove(home.dir() / "data/xim-index-repos/ext");
    prepared();
    expect(!fs::is_symlink(carried));
    expect(eq(tk::read_file(carried / "pkgs/d/demo.lua"), "demo 2"));
    expect(eq(tk::read_file(mine / ".git/objects/pack"), "history"));
    expect(!fs::exists(selected->physicalHome / "data/xim-index-repos/ext"));
}};
