// A home reached by another name is the home it was created as.
//
// Measured in mcpp#949 (2026-11-17): a test home whose `registry` was a symbolic
// link to the shared home installed a toolchain through it. The shared home's
// runtime generation was written with 52 links through the test home's path,
// and the interpreter bound into clang named it too; when the test home was
// removed, no compiler of the shared home started ("No such file or
// directory") until another install rewrote the generation. What a run writes
// for later names the home as the home names itself.
import xlings.test.support;
import std;
import xlings.core.abi;
import xlings.core.home_identity;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;
namespace tk = xlings::test;
namespace hi = xlings::home_identity;

namespace {
fs::path marked_home(const tk::Home& home) {
    const auto h = home.dir();
    fs::create_directories(h);
    if (!hi::has_marker(h)) expect(static_cast<bool>(hi::write_marker(h).has_value()));
    return h;
}
}  // namespace

UTest HomeOwnName__TheHomeAnswersToThePathItWasCreatedAtWhileThatPathNamesIt{"HomeOwnName.TheHomeAnswersToThePathItWasCreatedAtWhileThatPathNamesIt", tag{"area:home"}, clause{"HOME-OWN-NAME"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("own-name");
    const auto h = marked_home(home);
    expect(eq(hi::own_name(h), h));

    const auto alias = home.root() / "another-name";
    fs::create_directory_symlink(h, alias);
    expect(eq(hi::own_name(alias), h)) << "a link to the home is not its name";

    // A copy is another home: it has only the name it is reached by.
    const auto copy = home.root() / "a-copy";
    fs::copy(h, copy, fs::copy_options::recursive);
    expect(eq(hi::own_name(copy), copy));

    // Moved: the path it was created at names nothing.
    const auto moved = home.root() / "moved";
    fs::remove(alias);
    fs::rename(h, moved);
    expect(eq(hi::own_name(moved), moved));
    // A directory without a marker is named as it is reached.
    expect(eq(hi::own_name(home.root()), home.root()));
}};

UTest HomeOwnName__ARuntimeGenerationMadeThroughAnotherNameOutlivesThatName{"HomeOwnName.ARuntimeGenerationMadeThroughAnotherNameOutlivesThatName", tag{"area:xim"}, clause{"HOME-OWN-NAME"}, clause{"RUNTIME-SCOPE"}, except{mcpplibs::mtest::platform::windows}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the runtime indirection is Linux's").str());
    auto home = tk::Home::isolated("own-name-abi");
    const auto h = marked_home(home);
    const auto lib = h / "data/xpkgs/xim-x-glibc/2.44.3/lib64";
    tk::write_file(lib / "ld-linux-x86-64.so.2", "loader");
    tk::write_file(lib / "libc.so.6", "libc");

    const auto alias = home.root() / "another-name";
    fs::create_directory_symlink(h, alias);
    auto made = xlings::abi::refresh(alias, "install through another name");
    expect(fatal(static_cast<bool>(made))) << made.error();
    expect(static_cast<bool>(made->changed));
    const auto link = h / "abi/linux-x86_64-glibc/libc.so.6";
    const auto target = fs::read_symlink(link).generic_string();
    expect(static_cast<bool>(target.starts_with(h.generic_string()))) << target;
    expect(eq(target.find("another-name"), std::string::npos)) << target;

    // By its own name the home asks for the same links: nothing is written.
    auto same = xlings::abi::refresh(h, "again, by its own name");
    expect(fatal(static_cast<bool>(same))) << same.error();
    expect(!static_cast<bool>(same->changed)) << "two names of one home do not make two runtimes";

    fs::remove(alias);
    expect(eq(tk::read_file(link), "libc")) << "the runtime is reached after the other name is gone";
    expect(eq(tk::read_file(h / "abi/linux-x86_64-glibc/ld-linux-x86-64.so.2"), "loader"));
}};

UTest HomeOwnName__ACommandGivenAnotherNameActsOnTheHomeByItsOwn{"HomeOwnName.ACommandGivenAnotherNameActsOnTheHomeByItsOwn", tag{"area:home"}, clause{"HOME-OWN-NAME"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("own-name-cli");
    expect(fatal(eq(home.xlings({"subos", "list"}).exit_code, 0)));
    const auto h = marked_home(home);
    const auto alias = home.root() / "another-name";
    fs::create_directory_symlink(h, alias);
    auto config = home.xlings({"self", "config"}, {{"XLINGS_HOME", alias.string()}});
    expect(fatal(eq(config.exit_code, 0))) << config.transcript();
    // The home, its data and its subos are named by the home's own path; the
    // locator is still read where the run was pointed (the raw home).
    for (std::string_view key : {"XLINGS_HOME", "XLINGS_DATA", "XLINGS_SUBOS"}) {
        const auto at = config.out.find(key);
        expect(fatal(ne(at, std::string::npos))) << config.out;
        const auto line = config.out.substr(at, config.out.find('\n', at) - at);
        expect(ne(line.find(h.string()), std::string::npos)) << line;
        expect(eq(line.find("another-name"), std::string::npos)) << line;
    }
}};
