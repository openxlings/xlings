// The programs of a new generation that a run of the system which goes on cannot start (design 2026-12-31 D342).
import std;
import luban.platform;
import luban.testkit;
import xlings.core.view.late;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;
namespace late = xlings::view::late;

// The files are this machine's own: `ls` or whatever of these is linked against a library beside the C library.
UTest ViewLate__AProgramThatFindsALibraryByTheListStartsInTheNextRun{"ViewLate.AProgramThatFindsALibraryByTheListStartsInTheNextRun", clause{"RUN-STARTS-LATER"}, only{mcpplibs::mtest::platform::linux}, [] {
    const fs::path tmp = temp_dir();
    const auto home = tmp / "home", base = tmp / "1" / "usr", next = tmp / "2" / "usr";
    fs::path program;
    for (const char* candidate : {"/usr/bin/bash", "/bin/bash", "/usr/bin/sh"}) if (program.empty() && fs::exists(candidate)) program = fs::canonical(candidate);
    if (program.empty()) skip("no program of this machine to look at");
    for (const auto& usr : {base, next}) { fs::create_directories(usr / "bin"); fs::create_directories(usr / "lib"); }
    fs::create_directories(home / "data" / "bin");
    fs::copy_file(program, home / "data" / "bin" / "tool");
    // A link as a view holds it leads into the system's own /xlings, which is the home here.
    fs::create_symlink("/xlings/data/bin/tool", next / "bin" / "tool");
    fs::create_symlink("/xlings/data/bin/tool", next / "bin" / "same");
    fs::create_symlink("/xlings/data/bin/tool", base / "bin" / "same");

    expect(late::programs(home, base, next).empty()) << "neither list has its libraries: nothing is said of what is not known";
    std::ofstream(next / "lib" / "libc.so.6") << "x";
    const auto found = late::programs(home, base, next);
    expect(fatal(eq(found.size(), 1u))) << "one that was there before starts as before";
    expect(eq(found.front().name, "tool") && eq(found.front().library, "libc.so.6"));
    expect(eq(late::said(found, "box"), "tool finds libc.so.6 by the list of libraries, which a run of box keeps from its start: it starts from the next one on"));
    std::ofstream(base / "lib" / "libc.so.6") << "x";
    expect(late::programs(home, base, next).empty()) << "the list the run was given has it";
}};
