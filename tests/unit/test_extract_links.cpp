// A symbolic link to a directory is a directory link, whatever the order of the
// archive's entries.
//
// A tar entry does not say whether a link names a directory, and Windows fixes
// that when the link is made: `usr/include/machine -> amd64` of a NetBSD sysroot
// was extracted as a file link, and no header under it could be opened. The
// archive is written here byte by byte, so the fixture exists on every host and
// holds the link BEFORE the directory it names. On a system with one kind of
// link these pass as they always did; the Windows lane is where they prove
// something.
import luban.testkit;
import std;
import xlings.core.xim.extract;
import luban.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace fs = std::filesystem;
namespace tk = luban::testkit;

namespace {

std::string ustar_entry(std::string_view name, char type, std::string_view link, std::string_view data, std::string_view mode = {}) {
    std::string h(512, '\0');
    auto put = [&](std::size_t at, std::string_view v) { std::copy(v.begin(), v.end(), h.begin() + static_cast<std::ptrdiff_t>(at)); };
    put(0, name);
    put(100, !mode.empty() ? mode : type == '5' ? "0000755" : "0000644");
    put(108, "0000000");
    put(116, "0000000");
    put(124, std::format("{:011o}", data.size()));
    put(136, "00000000000");
    put(148, "        ");
    h[156] = type;
    put(157, link);
    put(257, "ustar");
    put(263, "00");
    unsigned sum = 0;
    for (unsigned char c : h) sum += c;
    put(148, std::format("{:06o}", sum));
    h[154] = '\0';
    h[155] = ' ';
    std::string out = h + std::string(data);
    out.resize(512 + (data.size() + 511) / 512 * 512, '\0');
    return out;
}

}  // namespace

UTest ExtractLinks__ALinkToADirectoryIsTraversedWhateverTheOrderOfTheEntries{"ExtractLinks.ALinkToADirectoryIsTraversedWhateverTheOrderOfTheEntries", tag{"area:xim"}, clause{"EXTRACT-DIR-LINKS"}, [] {
    auto home = tk::Home::isolated("extract-dir-links");
    const auto archive = home.root() / "links-to-directories.tar";
    {
        std::ofstream out(archive, std::ios::binary);
        out << ustar_entry("inc/", '5', "", "")
            << ustar_entry("inc/machine", '2', "amd64", "")       // before what it names
            << ustar_entry("inc/arch", '2', "machine", "")        // a link to that link
            << ustar_entry("inc/amd64/", '5', "", "")
            << ustar_entry("inc/amd64/types.h", '0', "", "typedef int t;\n")
            << ustar_entry("inc/alias.h", '2', "amd64/types.h", "")
            << ustar_entry("inc/nothing", '2', "absent", "")
            << std::string(1024, '\0');
    }
    auto r = xlings::xim::extract_archive_detailed(archive, home.root() / "out");
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
    expect(fatal(static_cast<bool>(fs::is_symlink(*r / "inc/machine")))) << "the link of the archive is not a link on disk";
    expect(eq(tk::read_file(*r / "inc/machine/types.h"), "typedef int t;\n"));
    expect(eq(tk::read_file(*r / "inc/arch/types.h"), "typedef int t;\n"));
    expect(eq(tk::read_file(*r / "inc/alias.h"), "typedef int t;\n"));
    expect(eq(fs::read_symlink(*r / "inc/machine"), fs::path("amd64")));
    std::error_code ec;
    expect(!static_cast<bool>(fs::directory_iterator(*r / "inc/machine", ec) == fs::directory_iterator{}));
    expect(!static_cast<bool>(ec)) << ec.message();
    // A link that names nothing stays the link the archive holds.
    expect(static_cast<bool>(fs::is_symlink(*r / "inc/nothing")));
}};

UTest ExtractLinks__FileLinksBecomeCopiesWhenTheDestinationCannotCreateSymlinks{"ExtractLinks.FileLinksBecomeCopiesWhenTheDestinationCannotCreateSymlinks", tag{"area:xim"}, clause{"EXTRACT-FILE-LINK-COPY"}, [] {
    auto home = tk::Home::isolated("extract-file-links");
    luban::platform::AssumedFsCaps caps(home.root(), {.symlinks = false, .measured = true});
    const auto archive = home.root() / "file-links.tar";
    {
        std::ofstream out(archive, std::ios::binary);
        out << ustar_entry("sub/alias", '2', "../source", "")
            << ustar_entry("source", '0', "", "the archived bytes\n")
            << ustar_entry("other", '2', "source", "")
            << std::string(1024, '\0');
    }
    std::string note;
    xlings::xim::ExtractOptions options;
    options.copyFileSymlinksWhenUnavailable = true;
    options.onNote = [&](std::string_view text) { note = text; };
    auto r = xlings::xim::extract_archive_detailed(archive, home.root() / "out", options);
    expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
    for (const auto& alias : {"sub/alias", "other"}) {
        expect(eq(fs::symlink_status(*r / alias).type(), fs::file_type::regular));
        expect(eq(tk::read_file(*r / alias), "the archived bytes\n"));
    }
    expect(ne(note.find("2 linked file(s)"), std::string::npos));
}};

UTest ExtractLinks__FileLinkCopiesRequireAnArchivedRegularFile{"ExtractLinks.FileLinkCopiesRequireAnArchivedRegularFile", tag{"area:xim"}, clause{"EXTRACT-FILE-LINK-COPY"}, [] {
    auto home = tk::Home::isolated("extract-file-link-rejections");
    luban::platform::AssumedFsCaps caps(home.root(), {.symlinks = false, .measured = true});
    xlings::xim::ExtractOptions options;
    options.copyFileSymlinksWhenUnavailable = true;
    for (const auto& target : {"dir", "missing", "../outside", "preexisting"}) {
        mcpplibs::mtest::test(std::format("{}", target)) = [&] {
        const auto archive = home.root() / (std::format("rejected-{}.tar", target == std::string_view("../outside")
                                                                         ? "outside" : target));
        const auto dest = archive.parent_path() / archive.stem();
        fs::create_directory(dest);
        std::ofstream(home.root() / "outside") << "outside the extraction";
        std::ofstream(dest / "preexisting") << "not from the archive";
        {
            std::ofstream out(archive, std::ios::binary);
            out << ustar_entry("dir/", '5', "", "")
                << ustar_entry("alias", '2', target, "")
                << std::string(1024, '\0');
        }
        auto r = xlings::xim::extract_archive_detailed(archive, dest, options);
        expect(fatal(!static_cast<bool>(r.has_value())));
        expect(eq(r.error().kind, xlings::xim::ExtractErrorKind::LocalWriteFailure));
        expect(ne(r.error().message.find("not a regular file from this archive"), std::string::npos));
        expect(!static_cast<bool>(fs::exists(dest / "alias")));
    };
    }
}};

// The walk of the links above a member: libarchive's, and xlings' where the destination begins with
// a volume (Windows: under an image libarchive would look `C:` up as a name, and its writer for
// Windows writes through a link whatever the flag says). Both are asked for here on one system, and
// both must leave the same tree and refuse the same member.
UTest ExtractLinks__NoMemberIsWrittenThroughALinkWhoeverWalksThePath{"ExtractLinks.NoMemberIsWrittenThroughALinkWhoeverWalksThePath", tag{"area:xim"}, clause{"EXTRACT-NO-THROUGH-LINK"}, [] {
    using Walk = xlings::xim::ExtractOptions::LinkWalk;
    for (const auto walk : {Walk::Auto, Walk::Own}) {
        mcpplibs::mtest::test(walk == Walk::Own ? "own" : "libarchive") = [&] {
            auto home = tk::Home::isolated(walk == Walk::Own ? "extract-through-link-own" : "extract-through-link-lib");
            const auto outside = home.root() / "outside";
            fs::create_directories(outside);
            const auto archive = home.root() / "through.tar";
            {
                std::ofstream out(archive, std::ios::binary);
                out << ustar_entry("door", '2', outside.string(), "")
                    << ustar_entry("door/escaped.txt", '0', "", "written outside\n")
                    << std::string(1024, '\0');
            }
            xlings::xim::ExtractOptions options;
            options.linkWalk = walk;
            auto r = xlings::xim::extract_archive_detailed(archive, home.root() / "out", options);
            expect(!static_cast<bool>(r.has_value())) << "a member was written through a link";
            expect(!static_cast<bool>(fs::exists(outside / "escaped.txt"))) << "the file is outside the destination";
            if (!r.has_value() && walk == Walk::Own)
                expect(ne(r.error().message.find("through the link"), std::string::npos)) << r.error().message;
        };
    }
}};

UTest ExtractLinks__TheTwoWalksMakeTheSameTreeOfAnArchiveWithoutDirectoryMembers{"ExtractLinks.TheTwoWalksMakeTheSameTreeOfAnArchiveWithoutDirectoryMembers", tag{"area:xim"}, clause{"EXTRACT-NO-THROUGH-LINK"}, [] {
    using Walk = xlings::xim::ExtractOptions::LinkWalk;
    std::map<std::string, std::string> trees[2];
    int at = 0;
    for (const auto walk : {Walk::Auto, Walk::Own}) {
        auto home = tk::Home::isolated(walk == Walk::Own ? "extract-same-tree-own" : "extract-same-tree-lib");
        const auto archive = home.root() / "plain.tar";
        {
            std::ofstream out(archive, std::ios::binary);
            out << ustar_entry("deep/er/still/file.txt", '0', "", "no directory member made its directories\n")
                << ustar_entry("bin/", '5', "", "")
                << ustar_entry("bin/tool", '0', "", "#!/bin/sh\n")
                << ustar_entry("bin/alias", '2', "tool", "")
                << std::string(1024, '\0');
        }
        xlings::xim::ExtractOptions options;
        options.linkWalk = walk;
        auto r = xlings::xim::extract_archive_detailed(archive, home.root() / "out", options);
        expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
        for (const auto& entry : fs::recursive_directory_iterator(*r)) {
            const auto rel = entry.path().lexically_relative(*r).generic_string();
            trees[at][rel] = entry.is_symlink() ? "-> " + fs::read_symlink(entry.path()).string()
                           : entry.is_regular_file() ? tk::read_file(entry.path()) : "dir";
        }
        ++at;
    }
    expect(fatal(ne(trees[0].size(), std::size_t{0})));
    expect(trees[0] == trees[1]) << "libarchive's walk and xlings' walk made different trees";
}};

// The path of a destination on Windows begins with a volume, and libarchive looked `C:` up as a name for the file a hard
// link is to (#828, item 1): no archive with one was unpacked there by an image. `LinkWalk::Own` is that destination's
// way on any host.
UTest ExtractLinks__AHardLinkIsMadeWhereXlingsWalksThePath{"ExtractLinks.AHardLinkIsMadeWhereXlingsWalksThePath", tag{"area:xim"}, clause{"EXTRACT-HARD-LINK"}, [] {
    auto home = tk::Home::isolated("extract-hard-links");
    const auto archive = home.root() / "hard-links.tar";
    {
        std::ofstream out(archive, std::ios::binary);
        out << ustar_entry("lib/libform.so.7.0", '0', "", "a library\n", "0000444")
            << ustar_entry("lib/libformw.so.7.0", '1', "lib/libform.so.7.0", "")
            << ustar_entry("lib/more/libform.so", '1', "lib/libform.so.7.0", "")   // in a directory no entry names
            << std::string(1024, '\0');
    }
    for (const auto walk : {xlings::xim::ExtractOptions::LinkWalk::Auto, xlings::xim::ExtractOptions::LinkWalk::Own}) {
        xlings::xim::ExtractOptions options;
        options.linkWalk = walk;
        const auto place = home.root() / (walk == xlings::xim::ExtractOptions::LinkWalk::Own ? "own" : "auto");
        auto r = xlings::xim::extract_archive_detailed(archive, place, options);
        expect(fatal(static_cast<bool>(r.has_value()))) << r.error().message;
        expect(eq(tk::read_file(*r / "lib/libformw.so.7.0"), "a library\n"));
        expect(eq(tk::read_file(*r / "lib/more/libform.so"), "a library\n"));
        expect(eq(fs::hard_link_count(*r / "lib/libform.so.7.0"), 3u));
    }

    // A link to what this archive did not bring is refused.
    const auto outside = home.root() / "outside.tar";
    {
        std::ofstream out(outside, std::ios::binary);
        out << ustar_entry("there", '2', "..", "") << ustar_entry("name", '1', "there/hard-links.tar", "") << std::string(1024, '\0');
    }
    xlings::xim::ExtractOptions options;
    options.linkWalk = xlings::xim::ExtractOptions::LinkWalk::Own;
    expect(!xlings::xim::extract_archive_detailed(outside, home.root() / "refused", options).has_value());
}};
