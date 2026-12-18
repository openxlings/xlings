// A home whose entry becomes a runner (design 2026-12-18 X7): the names its xlings program provided
// are links to the runner afterwards, each with its launch record, and the program's own names are
// gone. A program of its own: a process holds one home, and this one makes it twice.
import std;
import mcpplibs.mtest;
import luban.testkit;
import libxlings;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

UTest LibxlingsEntryChange__AHomesNamesFollowItsEntryWhenItBecomesARunner{"LibxlingsEntryChange.AHomesNamesFollowItsEntryWhenItBecomesARunner", tag{"area:libxlings"}, clause{"LIBXLINGS-RUNNER-ENTRY"}, only{mcpplibs::mtest::platform::linux, mcpplibs::mtest::platform::macos}, [] {
    auto fixture = tk::Home::isolated("libxlings-entry-change");
    const auto primary = fixture.root() / "primary";
    fs::create_directories(primary / "pkgs");
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    const auto index = fixture.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", R"LUA(
        package = {
            spec = '1', name = 'demo', type = 'package', archs = {'x86_64', 'aarch64'},
            description = 'a package of the entry test', programs = {'demo'}, status = 'stable',
            xpm = {linux = {['1.0.0'] = {}}, macosx = {['1.0.0'] = {}}, windows = {['1.0.0'] = {}}}
        }
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            local dir = pkginfo.install_dir()
            os.mkdir(path.join(dir, 'bin'))
            io.writefile(path.join(dir, 'bin', 'demo'), '#!/bin/sh\necho demo\n')
            return true
        end
        function config()
            xvm.add('demo', {bindir = path.join(pkginfo.install_dir(), 'bin')})
            return true
        end
        function uninstall()
            xvm.remove('demo')
            return true
        end
    )LUA");
    // The home's first entry, an xlings program as an earlier client placed it, and the runner that
    // replaces it; the test reads links and records, it starts neither.
    const auto root = fixture.root() / "made";
    const auto program = root / "bin" / "xlings";
    tk::write_file(program, "#!/bin/sh\nexit 0\n");
    fs::permissions(program, fs::perms::owner_all, fs::perm_options::add);
    const auto runner = fixture.root() / "runner" / "okrun";
    tk::write_file(runner, "#!/bin/sh\nexit 0\n");
    fs::permissions(runner, fs::perms::owner_all, fs::perm_options::add);
    const std::vector<libxlings::IndexSource> indexes{{.name = "xim", .url = primary.generic_string(), .source = "git"},
                                                      {.name = "fixture", .url = index.generic_string(), .source = "git"}};

    auto home = libxlings::Home::create(root, {.indexes = indexes});
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error().summary);
    auto scope = home->scope();
    expect(fatal(static_cast<bool>(scope)));
    const libxlings::PackageRef demo{.ns = "fixture", .name = "demo", .version = "1.0.0"};
    auto plan = libxlings::install::plan(*scope, std::span(&demo, 1), {.activate = true});
    expect(fatal(static_cast<bool>(plan))) << (plan ? "" : plan.error().summary);
    auto done = libxlings::install::apply(*scope, *plan);
    expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().summary);
    const auto bin = home->layout().environments / "default" / "bin";
    std::error_code ec;
    expect(fatal(static_cast<bool>(fs::equivalent(bin / "demo", program, ec)))) << "before: the name is the program's";

    home = libxlings::Home::create(root, {.indexes = indexes, .runner = runner});
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error().summary);
    expect(fatal(static_cast<bool>(fs::is_symlink(bin / "demo")))) << "the name is a link";
    expect(static_cast<bool>(fs::equivalent(bin / "demo", runner, ec))) << "after: to the runner";
    std::ifstream in(bin / "demo.okrun");
    const std::string record{std::istreambuf_iterator<char>(in), {}};
    const auto payload = libxlings::layout::payload_dir(home->layout().store, demo);
    expect(ne(record.find("program " + (payload / "bin" / "demo").string()), std::string::npos)) << record;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(bin / "xlings")))) << "the program's own names are gone";
}};
