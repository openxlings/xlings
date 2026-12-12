import xlings.test.support;
import std;
import xlings.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;
namespace tk = xlings::test;
namespace p = xlings::platform;

UTest PlatformAtomicWrite__ReplacesAnExistingFileAndDoesNotOverwriteTheOldFixedScratchName{"PlatformAtomicWrite.ReplacesAnExistingFileAndDoesNotOverwriteTheOldFixedScratchName", [] {
    auto home = tk::Home::isolated("atomic-file");
    const auto target = home.root() / "policy.json";
    const auto sentinel = home.root() / (".policy.json.xlings-tmp." + std::to_string(p::get_pid()));
    tk::write_file(target, "old complete content");
    tk::write_file(sentinel, "unowned scratch name");
    expect(nothrow([&] { p::write_file_atomic(target.string(), "new complete content"); }));
    expect(eq(tk::read_file(target), "new complete content"));
    expect(eq(tk::read_file(sentinel), "unowned scratch name"));
}};

UTest PlatformAtomicWrite__PublicationFailurePreservesThePreviousDestination{"PlatformAtomicWrite.PublicationFailurePreservesThePreviousDestination", [] {
    auto home = tk::Home::isolated("atomic-failure");
    const auto target = home.root() / "policy.json";
    fs::create_directories(target);
    tk::write_file(target / "user-file", "old complete content");
    expect(throws<std::runtime_error>([&] { p::write_file_atomic(target.string(), "new content"); }));
    expect(static_cast<bool>(fs::is_directory(target)));
    expect(eq(tk::read_file(target / "user-file"), "old complete content"));
    std::size_t entries = 0;
    for (const auto& entry : fs::directory_iterator(home.root()))
        if (entry.path().filename().string().starts_with(".policy.json.xlings-tmp.")) ++entries;
    expect(eq(entries, 0u)) << "only an owned, unpublished scratch may be cleaned";
}};

UTest PlatformAtomicWrite__FollowsAUserSymlinkWithoutReplacingTheLink{"PlatformAtomicWrite.FollowsAUserSymlinkWithoutReplacingTheLink", [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "symlink privileges are not available on every Windows host").str());
    auto home = tk::Home::isolated("atomic-link");
    const auto original = home.root() / "user-rc";
    const auto link = home.root() / "linked-rc";
    tk::write_file(original, "old rc");
    fs::create_symlink(original.filename(), link);
    expect(nothrow([&] { p::write_file_atomic(link.string(), "new rc"); }));
    expect(static_cast<bool>(fs::is_symlink(link)));
    expect(eq(tk::read_file(original), "new rc"));
}};

UTest PlatformAtomicWrite__PublicationWithoutReplacementPreservesEveryExistingDestination{"PlatformAtomicWrite.PublicationWithoutReplacementPreservesEveryExistingDestination", [] {
    auto home = tk::Home::isolated("atomic-publish");
    const auto source = home.root() / "scratch";
    const auto existing = home.root() / "existing";
    tk::write_file(source, "new artefact");
    tk::write_file(existing, "old artefact");
    expect(!static_cast<bool>(p::rename_no_replace(source, existing)));
    expect(eq(tk::read_file(source), "new artefact"));
    expect(eq(tk::read_file(existing), "old artefact"));
    const auto directory = home.root() / "empty-dir";
    const auto scratch_directory = home.root() / "scratch-dir";
    fs::create_directories(directory);
    fs::create_directories(scratch_directory);
    expect(!static_cast<bool>(p::rename_no_replace(scratch_directory, directory)));
    expect(static_cast<bool>(fs::is_directory(scratch_directory)));
    expect(static_cast<bool>(fs::is_empty(directory)));
    if constexpr (tk::is_posix) {
        const auto dangling = home.root() / "dangling";
        fs::create_symlink("missing", dangling);
        expect(!static_cast<bool>(p::rename_no_replace(source, dangling)));
        expect(eq(fs::read_symlink(dangling), "missing"));
        expect(eq(tk::read_file(source), "new artefact"));
    }
    const auto published = home.root() / "published";
    auto result = p::rename_no_replace(source, published);
    expect(fatal(static_cast<bool>(result))) << result.error();
    expect(!static_cast<bool>(fs::exists(source)));
    expect(eq(tk::read_file(published), "new artefact"));
}};

// Every filesystem a home may be on publishes without replacing (design
// 2026-10-15-filesystem-capabilities): each strategy, chosen by what the
// filesystem was measured to do, is driven here on this one by stating the
// capabilities -- the NFSv3 lane proves the measurement on the real thing.
UTest AtomicPublication__EveryStrategyPublishesAndNoneReplaces{"AtomicPublication.EveryStrategyPublishesAndNoneReplaces", tag{"area:platform"}, clause{"ATOMIC-PUBLICATION"}, [] {
    auto home = tk::Home::isolated("publication-strategies");
    const auto root = home.root();
    p::FsCaps noFlag;                         // NFSv3: no rename flags, hard links
    noFlag.rename_no_replace = false;
    noFlag.rename_exchange = false;
    p::FsCaps noLinks = noFlag;               // and no hard links either
    noLinks.hard_links = false;
    for (const auto& [label, caps] : {std::pair{"native", p::FsCaps{}}, std::pair{"no-flag", noFlag},
                                      std::pair{"no-links", noLinks}}) {
        if (std::string_view(label) == "native" && !p::fs_caps(root).rename_no_replace) continue;
        const auto dir = root / label;
        fs::create_directories(dir);
        tk::write_file(dir / "file-scratch", "bytes");
        tk::write_file(dir / "taken", "old");
        expect(!static_cast<bool>(p::publish_no_replace(dir / "file-scratch", dir / "taken", caps))) << label;
        expect(eq(tk::read_file(dir / "taken"), "old")) << label;
        expect(fatal(static_cast<bool>(p::publish_no_replace(dir / "file-scratch", dir / "file", caps)))) << label;
        expect(!static_cast<bool>(fs::exists(dir / "file-scratch"))) << label;
        expect(eq(tk::read_file(dir / "file"), "bytes")) << label;
        if constexpr (tk::is_posix) {         // a symbolic link is published as itself
            fs::create_symlink("/nowhere/target", dir / "link-scratch");
            expect(!static_cast<bool>(p::publish_no_replace(dir / "link-scratch", dir / "taken", caps))) << label;
            expect(eq(tk::read_file(dir / "taken"), "old")) << label;
            expect(fatal(static_cast<bool>(p::publish_no_replace(dir / "link-scratch", dir / "link", caps)))) << label;
            expect(eq(fs::read_symlink(dir / "link"), "/nowhere/target")) << label;
        }
        fs::create_directories(dir / "dir-scratch/inside");
        fs::create_directories(dir / "full/kept");
        fs::create_directories(dir / "empty");
        expect(!static_cast<bool>(p::publish_no_replace(dir / "dir-scratch", dir / "full", caps))) << label;
        expect(static_cast<bool>(fs::is_directory(dir / "full/kept"))) << label;
        expect(!static_cast<bool>(p::publish_no_replace(dir / "dir-scratch", dir / "empty", caps)))
            << label << ": an existing name, even an empty directory, is refused";
        expect(fatal(static_cast<bool>(p::publish_no_replace(dir / "dir-scratch", dir / "dir", caps)))) << label;
        expect(static_cast<bool>(fs::is_directory(dir / "dir/inside"))) << label;
    }
}};

// The measurement: what this test's own filesystem does, found by trying.
UTest AtomicPublication__AFilesystemIsMeasuredWhereItIs{"AtomicPublication.AFilesystemIsMeasuredWhereItIs", tag{"area:platform"}, clause{"ATOMIC-PUBLICATION"}, [] {
    auto home = tk::Home::isolated("fs-caps");
    const auto caps = p::probe_fs_caps(home.root());
    expect(static_cast<bool>(caps.measured));
    if constexpr (tk::is_posix) {
        expect(static_cast<bool>(caps.symlinks));
        expect(static_cast<bool>(caps.hard_links));
    }
    if constexpr (tk::is_linux) expect(!static_cast<bool>(caps.type.empty()));
    for (const auto& e : fs::directory_iterator(home.root()))
        expect(!static_cast<bool>(e.path().filename().string().starts_with(".xlings-fsprobe-"))) << "the probe left " << e.path();
}};
