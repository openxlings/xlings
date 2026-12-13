import luban.testkit;
import std;
import nlohmann.json;
import xlings.store;
import luban.subos.rootfs;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
// What keeps a payload alive besides a workspace: a retained root generation
// that links into it (SubOS design part 3 §7.1).

namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace rf = luban::subos::rootfs;

namespace {

const std::map<std::string, std::string> kBox{{"XLINGS_ACTIVE_SUBOS", "box"}};

fs::path tool_payload(const tk::Home& home) {
    return home.dir() / "data/xpkgs/xim-x-fixture-tool/1.0.0";
}

}  // namespace

E2E RootRetention__RemoveKeepsWhatAnOlderGenerationLinksIntoAndRollbackFindsIt{"RootRetention.RemoveKeepsWhatAnOlderGenerationLinksIntoAndRollbackFindsIt", tag{"area:subos"}, clause{"ROOT-GC-ROOT"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("root-retention");
    auto created = home.xlings({"subos", "new", "box", "--rootfs"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto box = home.dir() / "subos/box";

    auto installed = home.xlings({"install", "fixture-tool", "-y"}, kBox);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto with_tool = rf::current(box);
    expect(fatal(static_cast<bool>(with_tool)));
    expect(fatal(static_cast<bool>(fs::exists(box / "root/usr/bin/fixture-tool")))) << installed.transcript();

    // Why the files stay is said in -v (design 2026-10-21 §3.5).
    auto removed = home.xlings({"remove", "fixture-tool", "-y", "-v"}, kBox);
    expect(fatal(eq(removed.exit_code, 0))) << removed.transcript();
    expect(ne(rf::current(box), with_tool));
    expect(!static_cast<bool>(fs::exists(box / "root/usr/bin/fixture-tool")));
    // Removed from every workspace, and still on disk: generation `with_tool`
    // links into it. The ledger says so.
    expect(static_cast<bool>(fs::exists(tool_payload(home) / "bin/fixture-tool"))) << removed.transcript();
    expect(ne(removed.transcript().find("stay for rollback"), std::string::npos)) << removed.transcript();
    auto ledger = xlings::store::read_ledger(xlings::store::ledger_path(home.dir() / "data"));
    expect(fatal(static_cast<bool>(ledger))) << ledger.error();
    expect(fatal(eq(ledger->size(), 1u)));
    expect(eq(ledger->front().target, "fixture-tool"));

    // The defect this replaces: rollback succeeded and /usr/bin pointed at a
    // payload `remove` had deleted.
    auto rolled = home.xlings({"subos", "rollback", "box", "--to", std::to_string(*with_tool)});
    expect(fatal(eq(rolled.exit_code, 0))) << rolled.transcript();
    expect(static_cast<bool>(fs::exists(box / "root/usr/bin/fixture-tool"))) << rolled.transcript();
}};

E2E RootRetention__PruningTheLastHolderReleasesTheRetainedPayload{"RootRetention.PruningTheLastHolderReleasesTheRetainedPayload", tag{"area:subos"}, clause{"ROOT-GC-ROOT"}, clause{"ROOT-GEN-RETAIN"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("root-release");
    expect(fatal(eq(home.xlings({"subos", "new", "box", "--rootfs"}).exit_code, 0)));
    const auto box = home.dir() / "subos/box";
    expect(fatal(eq(home.xlings({"install", "fixture-tool", "-y"}, kBox).exit_code, 0)));
    const auto holder = rf::current(box);
    expect(fatal(static_cast<bool>(holder)));
    expect(fatal(eq(home.xlings({"remove", "fixture-tool", "-y"}, kBox).exit_code, 0)));
    expect(fatal(static_cast<bool>(fs::exists(tool_payload(home)))));

    // Push the holder out of the kept window with generations of other
    // content, then let one more workspace change prune it.
    for (std::size_t i = 0; i <= rf::kKeepGenerations; ++i) {
        rf::Plan plan;
        plan.links.push_back({"usr/share/marker-" + std::to_string(i), "/nonexistent", "test"});
        expect(fatal(static_cast<bool>(rf::commit(box, plan, "filler"))));
    }
    auto installed = home.xlings({"install", "fixture-data", "-y"}, kBox);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(!static_cast<bool>(fs::exists(box / rf::kGenerations / std::to_string(*holder))));
    expect(!static_cast<bool>(fs::exists(tool_payload(home)))) << installed.transcript();
    auto ledger = xlings::store::read_ledger(xlings::store::ledger_path(home.dir() / "data"));
    expect(fatal(static_cast<bool>(ledger))) << ledger.error();
    expect(static_cast<bool>(ledger->empty()));
}};

E2E RootRetention__ARootPointerThatNamesNoGenerationPrunesNothing{"RootRetention.ARootPointerThatNamesNoGenerationPrunesNothing", tag{"area:subos"}, clause{"ROOT-GEN-RETAIN"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("root-prune-unknown");
    const auto box = home.dir() / "subos/box";
    for (int i = 0; i != 8; ++i) {
        rf::Plan plan;
        plan.links.push_back({"usr/share/m" + std::to_string(i), "/nonexistent", "test"});
        expect(fatal(static_cast<bool>(rf::commit(box, plan, "filler"))));
    }
    const auto before = rf::generations(box);
    fs::remove(box / rf::kPointer);
    fs::create_directory_symlink("somewhere-else", box / rf::kPointer);
    expect(static_cast<bool>(rf::prune(box, 1).empty()));
    expect(eq(rf::generations(box), before));
}};

E2E RootGeneration__ACommitFlushesItsRecordsAndDirectoriesBeforePublishingThem{"RootGeneration.ACommitFlushesItsRecordsAndDirectoriesBeforePublishingThem", tag{"area:subos"}, clause{"ROOT-GEN-DURABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("root-durable");
    expect(fatal(eq(home.xlings({"subos", "new", "box", "--rootfs"}).exit_code, 0)));
    auto env = kBox;
    env["XLINGS_TRACE"] = "durability";
    auto installed = home.xlings({"install", "fixture-tool", "-y"}, env);
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    const auto box = home.dir() / "subos/box";
    const auto generation = rf::current(box);
    expect(fatal(static_cast<bool>(generation)));

    // The order of the flushes is the guarantee: everything a rename
    // publishes is on disk before the directory that holds the rename is.
    std::vector<std::string> trace;
    std::istringstream lines(installed.transcript());
    for (std::string line; std::getline(lines, line);)
        if (line.starts_with("[trace:durability] ")) trace.push_back(line.substr(19));
    auto at = [&](std::string_view needle) {
        const auto it = std::ranges::find_if(trace, [&](const std::string& t) { return t.find(needle) != std::string::npos; });
        return it == trace.end() ? std::ptrdiff_t{-1} : it - trace.begin();
    };
    const auto records = at("links.tsv");
    const auto bin = at("/usr/bin");
    const auto placedLine = std::format("dir {}", (box / rf::kGenerations).string());
    const auto placedIt = std::ranges::find(trace, placedLine);   // exact: staging lives under it
    const auto placed = placedIt == trace.end() ? std::ptrdiff_t{-1} : placedIt - trace.begin();
    const auto pointer = static_cast<std::ptrdiff_t>(trace.size()) - 1;
    expect(fatal(ge(records, 0))) << installed.transcript();
    expect(fatal(ge(bin, 0))) << installed.transcript();
    expect(fatal(ge(placed, 0))) << installed.transcript();
    expect(lt(records, placed));
    expect(lt(bin, placed));
    expect(eq(trace.back(), std::format("dir {}", box.string()))) << "the pointer's directory is flushed last";
    expect(lt(placed, pointer));
    expect(static_cast<bool>(fs::exists(box / rf::kGenerations / std::format(".{}.inventory", *generation))));
}};

E2E RootGeneration__ACommitPublishesLinksToLogicalPathsThatExistOnlyWhereTheRootIsUsed{"RootGeneration.ACommitPublishesLinksToLogicalPathsThatExistOnlyWhereTheRootIsUsed", tag{"area:subos"}, clause{"ROOT-GC-ROOT"}, clause{"ROOT-GEN-ATOMIC"}, except{mcpplibs::mtest::platform::windows}, [] {
    // An exported image's generation names payloads at the image home's
    // path; at export time they live in the staging tree, not there.
    auto home = tk::Home::isolated("root-logical");
    const auto image = home.dir() / "stage/subos/default";
    const fs::path logical = "/nonexistent-logical-home/data/xpkgs/fixture-x-tool/1/bin/tool";
    const auto placed = rf::commit(image, {{{"usr/bin/tool", logical, "fixture"}}, {}}, "export");
    expect(fatal(static_cast<bool>(placed))) << placed.error();
    expect(eq(rf::current(image), placed));
    // Choosing it again later, here, is a rollback: that does check.
    expect(fatal(static_cast<bool>(rf::commit(image, {{{"usr/bin/other", logical, "fixture"}}, {}}, "second"))));
    expect(!static_cast<bool>(rf::switch_to(image, *placed)));
    expect(static_cast<bool>(rf::switch_to(image, *placed, rf::Flush::Durable, rf::Verify::Tree)));
}};

E2E RootGeneration__ASwitchRefusesAGenerationWhosePayloadIsGone{"RootGeneration.ASwitchRefusesAGenerationWhosePayloadIsGone", tag{"area:subos"}, clause{"ROOT-GC-ROOT"}, clause{"ROOT-SWITCH-SCALE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("root-switch-gone");
    const auto box = home.dir() / "subos/box";
    const auto payload = home.dir() / "data/xpkgs/fixture-x-tool/1";
    tk::write_file(payload / "bin/tool", "fixture");
    const auto first = rf::commit(box, {{{"usr/bin/tool", payload / "bin/tool", "fixture"}}, {}}, "first");
    expect(fatal(static_cast<bool>(first))) << first.error();
    const auto second = rf::commit(box, {{{"usr/bin/other", payload / "bin/tool", "fixture"}}, {}}, "second");
    expect(fatal(static_cast<bool>(second))) << second.error();
    fs::remove_all(payload);
    const auto refused = rf::switch_to(box, *first);
    expect(fatal(!static_cast<bool>(refused)));
    expect(ne(refused.error().find("which is gone"), std::string::npos)) << refused.error();
    expect(eq(rf::current(box), second));
    // Without the inventory the full walk decides, and says the same.
    fs::remove(box / rf::kGenerations / std::format(".{}.inventory", *first));
    const auto again = rf::switch_to(box, *first);
    expect(fatal(!static_cast<bool>(again)));
    expect(ne(again.error().find("which is gone"), std::string::npos)) << again.error();
}};
