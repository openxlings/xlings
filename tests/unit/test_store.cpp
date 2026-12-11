import xlings.test.support;
import std;
import xlings.store;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace st = xlings::store;

UTest Store__APayloadRootIsTheVersionDirectoryUnderXpkgs{"Store.APayloadRootIsTheVersionDirectoryUnderXpkgs", tag{"area:store"}, clause{"ROOT-GC-ROOT"}, [] {
    expect(eq(st::payload_root("/h/data/xpkgs/xim-x-gcc/16.1.0/bin/gcc"), fs::path("/h/data/xpkgs/xim-x-gcc/16.1.0")));
    expect(eq(st::payload_root("/h/data/xpkgs/xim-x-gcc/16.1.0"), fs::path("/h/data/xpkgs/xim-x-gcc/16.1.0")));
    expect(!static_cast<bool>(st::payload_root("/h/data/xpkgs/xim-x-gcc")));
    expect(!static_cast<bool>(st::payload_root("/usr/bin/sh")));
}};

UTest Store__PinsNameEveryGenerationThatLinksIntoThePayloadAndEveryUnreadableOne{"Store.PinsNameEveryGenerationThatLinksIntoThePayloadAndEveryUnreadableOne", tag{"area:store"}, clause{"ROOT-GC-ROOT"}, [] {
    const fs::path payload = "/h/data/xpkgs/xim-x-tool/1";
    const std::vector<st::RootSet> roots{
        {"dev", 3, {"/h/data/xpkgs/xim-x-tool/1/bin/tool", "/h/data/xpkgs/xim-x-other/2/bin/o"}},
        {"dev", 4, {"/h/data/xpkgs/xim-x-other/2/bin/o"}},
        // A sibling version whose name starts with the same text is not inside.
        {"ci", 1, {"/h/data/xpkgs/xim-x-tool/10/bin/tool"}},
    };
    auto none = st::pins(payload, roots, {});
    expect(fatal(eq(none.holders.size(), 1u)));
    expect(eq(none.holders.front(), (st::Holder{"dev", 3})));
    expect(static_cast<bool>(none.held()));

    const std::vector<std::string> unreadable{"generation 7 of 'ci'"};
    auto unknown = st::pins("/h/data/xpkgs/xim-x-absent/1", roots, unreadable);
    expect(static_cast<bool>(unknown.holders.empty()));
    expect(static_cast<bool>(unknown.held())) << "an unreadable generation might link into it";
    expect(!static_cast<bool>(st::pins("/h/data/xpkgs/xim-x-absent/1", roots, {}).held()));
}};

UTest Store__TheLedgerIsAbsentEmptyAndAnUnparseableOneReleasesNothing{"Store.TheLedgerIsAbsentEmptyAndAnUnparseableOneReleasesNothing", tag{"area:store"}, clause{"ROOT-GC-ROOT"}, [] {
    auto home = tk::Home::isolated("store-ledger");
    const auto ledger = st::ledger_path(home.dir() / "data");
    auto empty = st::read_ledger(ledger);
    expect(fatal(static_cast<bool>(empty))) << empty.error();
    expect(static_cast<bool>(empty->empty()));

    expect(fatal(static_cast<bool>(st::retain(ledger, {"/p/a", "a", "1", {}}))));
    expect(fatal(static_cast<bool>(st::retain(ledger, {"/p/b", "b", "2", {}}))));
    expect(fatal(static_cast<bool>(st::retain(ledger, {"/p/a", "a", "1", "2026-10-09T00:00:00Z"}))));  // replaces
    auto two = st::read_ledger(ledger);
    expect(fatal(static_cast<bool>(two))) << two.error();
    expect(fatal(eq(two->size(), 2u)));
    expect(fatal(static_cast<bool>(st::forget(ledger, "/p/a"))));
    expect(fatal(static_cast<bool>(st::forget(ledger, "/p/never"))));
    auto one = st::read_ledger(ledger);
    expect(fatal(static_cast<bool>(one))) << one.error();
    expect(fatal(eq(one->size(), 1u)));
    expect(eq(one->front().target, "b"));
    expect(!static_cast<bool>(one->front().since.empty()));

    tk::write_file(ledger, "{ not json");
    expect(!static_cast<bool>(st::read_ledger(ledger)));
    expect(!static_cast<bool>(st::retain(ledger, {"/p/c", "c", "3", {}}))) << "a ledger that cannot be read is not rewritten";
}};
