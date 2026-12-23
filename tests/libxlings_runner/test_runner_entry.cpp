// A home whose entry is a runner (design 2026-12-18 X7): each program an environment provides is a
// link to the runner with its launch record beside it, and the home has no xlings program among
// its names. A program of its own: a process holds one home, and this one makes it.
import std;
import mcpplibs.mtest;
import luban.testkit;
import libxlings;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

UTest LibxlingsRunner__ANamesLinkIsTheRunnerAndItsRecordSaysWhatItStarts{"LibxlingsRunner.ANamesLinkIsTheRunnerAndItsRecordSaysWhatItStarts", tag{"area:libxlings"}, clause{"LIBXLINGS-RUNNER-ENTRY"}, only{mcpplibs::mtest::platform::linux, mcpplibs::mtest::platform::macos}, [] {
    static_assert(libxlings::has_feature("home_runner_entry"));
    auto fixture = tk::Home::isolated("libxlings-runner");
    const auto primary = fixture.root() / "primary";
    fs::create_directories(primary / "pkgs");
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    const auto index = fixture.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs" / "d" / "demo.lua", R"LUA(
        package = {
            spec = '1', name = 'demo', type = 'package', archs = {'x86_64', 'aarch64'},
            description = 'a package of the runner test', programs = {'demo'}, status = 'stable',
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
            xvm.add('demo-as', {bindir = path.join(pkginfo.install_dir(), 'bin'), alias = 'demo --as'})
            return true
        end
        function uninstall()
            xvm.remove('demo')
            xvm.remove('demo-as')
            return true
        end
    )LUA");
    // A stand-in for okrun: the test reads the links and the records, it starts nothing.
    const auto runner = fixture.root() / "runner" / "okrun";
    tk::write_file(runner, "#!/bin/sh\nexit 0\n");
    fs::permissions(runner, fs::perms::owner_all, fs::perm_options::add);

    const auto root = fixture.root() / "made";
    auto home = libxlings::Home::create(root, {.indexes = {{.name = "xim", .url = primary.generic_string(), .source = "git"},
                                                           {.name = "fixture", .url = index.generic_string(), .source = "git"}},
                                               .runner = runner});
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error().summary);
    auto scope = home->scope();
    expect(fatal(static_cast<bool>(scope)));
    const libxlings::PackageRef demo{.ns = "fixture", .name = "demo", .version = "1.0.0"};
    auto plan = libxlings::install::plan(*scope, std::span(&demo, 1), {.activate = true});
    expect(fatal(static_cast<bool>(plan))) << (plan ? "" : plan.error().summary);
    std::vector<std::string> warnings;
    const libxlings::Call call{.observer = [&](const libxlings::Event& e) {
        if (const auto* line = std::get_if<libxlings::LogEvent>(&e);
            line && (line->level == libxlings::LogLevel::warn || line->level == libxlings::LogLevel::error))
            warnings.push_back(line->message);
    }};
    auto done = libxlings::install::apply(*scope, *plan, call);
    expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().summary);

    const auto bin = home->layout().environments / "default" / "bin";
    std::error_code ec;
    expect(fatal(static_cast<bool>(fs::is_symlink(bin / "demo")))) << "the name is a link";
    expect(static_cast<bool>(fs::equivalent(bin / "demo", runner, ec))) << "to the runner";
    std::ifstream in(bin / "demo.okrun");
    const std::string record{std::istreambuf_iterator<char>(in), {}};
    const auto payload = libxlings::layout::payload_dir(home->layout().store, demo);
    expect(ne(record.find("program " + (payload / "bin" / "demo").string()), std::string::npos)) << record;
    expect(ne(record.find("prepend PATH="), std::string::npos)) << record;
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(bin / "xlings")))) << "no xlings program among its names";
    // A name only the xlings program can start (an alias) is not there, which is no warning: a program that
    // reports a failed install would put it before the cause.
    expect(!static_cast<bool>(fs::exists(fs::symlink_status(bin / "demo-as"))));
    expect(warnings.empty()) << (warnings.empty() ? "" : warnings.front());
}};
