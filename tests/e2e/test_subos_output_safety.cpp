import luban.testkit;
import std;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

void expect_no_staging(const fs::path& dir) {
    for (const auto& entry : fs::directory_iterator(dir))
        expect(!static_cast<bool>(entry.path().filename().string().starts_with(".xlings-stage-")));
}

}  // namespace

E2E SubosOutputSafety__PackPreservesExistingDirectoriesAndRefusesExistingArchives{"SubosOutputSafety.PackPreservesExistingDirectoriesAndRefusesExistingArchives", tag{"area:subos"}, clause{"OUTPUT-PRESERVE"}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("pack-safety");
    const auto created = home.xlings({"subos", "new", "box"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto out = home.root() / "out";
    tk::write_file(out / "bundle-1/user.txt", "keep directory");
    auto packed = home.xlings({"subos", "pack", "box", "--as", "demo:bundle@1", "--out", out.string()});
    expect(fatal(eq(packed.exit_code, 0))) << packed.transcript();
    expect(eq(tk::read_file(out / "bundle-1/user.txt"), "keep directory"));
    expect(static_cast<bool>(fs::is_regular_file(out / "bundle-1.tar.gz")));
    const auto archive = tk::read_file(out / "bundle-1.tar.gz");
    auto again = home.xlings({"subos", "pack", "box", "--as", "demo:bundle@1", "--out", out.string()});
    expect(ne(again.exit_code, 0)) << again.transcript();
    expect(ne(again.transcript().find("output already exists"), std::string::npos));
    expect(eq(tk::read_file(out / "bundle-1.tar.gz"), archive));
    expect_no_staging(out);
}};

E2E SubosOutputSafety__PackRejectsPathTraversalNeedsNoHostTarAndCleansUpAfterAFailure{"SubosOutputSafety.PackRejectsPathTraversalNeedsNoHostTarAndCleansUpAfterAFailure", tag{"area:subos"}, clause{"OUTPUT-PRESERVE"}, clause{"TOOL-RESOLVE"}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("pack-errors");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto out = home.root() / "out";
    fs::create_directory(out);
    for (const auto& spec : {"demo:../escape@1", "demo:bundle@../escape", "demo:bundle@1@2"}) {
        const auto r = home.xlings({"subos", "pack", "box", "--as", spec, "--out", out.string()});
        expect(ne(r.exit_code, 0)) << spec << ": " << r.transcript();
    }
    expect(static_cast<bool>(fs::is_empty(out)));
    if constexpr (tk::is_posix) {
        // The archive is written in-process: a broken `tar` first on PATH
        // changes nothing (it used to be what pack ran).
        const auto tools = home.root() / "tools";
        tk::write_file(tools / "tar", "#!/bin/sh\nexit 37\n");
        fs::permissions(tools / "tar", fs::perms::owner_all);
        const auto r = home.xlings({"subos", "pack", "box", "--as", "demo:bundle@1", "--out", out.string()},
                                   {{"PATH", tools.string()}});
        expect(eq(r.exit_code, 0)) << r.transcript();
        expect(static_cast<bool>(fs::exists(out / "bundle-1.tar.gz")));
        expect_no_staging(out);

        // A failure leaves nothing behind: an output directory nobody may
        // write into (root may, so there it proves nothing and is skipped).
        const auto locked = home.root() / "locked";
        fs::create_directory(locked);
        fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);
        if (std::ofstream(locked / "probe")) {
            fs::remove(locked / "probe");
        } else {
            const auto failed = home.xlings({"subos", "pack", "box", "--as", "demo:bundle@2", "--out",
                                             locked.string()});
            expect(ne(failed.exit_code, 0)) << failed.transcript();
            expect(static_cast<bool>(fs::is_empty(locked)));
        }
        fs::permissions(locked, fs::perms::owner_all);
    }
}};

E2E SubosOutputSafety__ExportRefusesFilesDirectoriesAndDanglingLinksBeforeStaging{"SubosOutputSafety.ExportRefusesFilesDirectoriesAndDanglingLinksBeforeStaging", tag{"area:subos"}, clause{"OUTPUT-PRESERVE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("export-safety");
    const auto created = home.xlings({"subos", "new", "box", "--rootfs"});
    expect(fatal(eq(created.exit_code, 0))) << created.transcript();
    const auto out = home.root() / "out";
    fs::create_directory(out);
    const auto empty = out / "existing-root";
    fs::create_directory(empty);
    const auto archive = out / "existing.tar.gz";
    tk::write_file(archive, "keep archive");
    const auto disk = out / "existing.img";
    fs::create_symlink("missing-image", disk);
    for (const auto& [flag, path] : std::vector<std::pair<std::string, fs::path>>{
             {"--rootfs", empty}, {"--tar", archive}, {"--disk", disk}}) {
        const auto r = home.xlings({"subos", "export", "box", flag, path.string()});
        expect(ne(r.exit_code, 0)) << r.transcript();
        expect(ne(r.transcript().find("output already exists"), std::string::npos)) << r.transcript();
    }
    expect(static_cast<bool>(fs::is_empty(empty)));
    expect(eq(tk::read_file(archive), "keep archive"));
    expect(eq(fs::read_symlink(disk), fs::path("missing-image")));
    expect_no_staging(out);
}};
