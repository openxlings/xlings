// A root's /usr/bin links a program straight to its payload file -- unless
// something has to be added when it runs. Arguments were; the environment its
// recipe registered was not, and vim in a root could not find its runtime
// files (`E1187: Failed to source defaults.vim`: $VIM is how it finds them).
import luban.testkit;
import std;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.subos.root;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xvm = xlings::xvm;

UTest RootProgramEnv__AProgramWithARegisteredEnvironmentKeepsItsShimInARoot{"RootProgramEnv.AProgramWithARegisteredEnvironmentKeepsItsShimInARoot", tag{"area:subos"}, clause{"ROOT-PROGRAM-ENV"}, [] {
    auto home = tk::Home::isolated("root-program-env");
    const auto vim = home.dir() / "data/xpkgs/xim-x-vim/9.2/bin";
    const auto jq = home.dir() / "data/xpkgs/xim-x-jq/1.7/bin";
    tk::write_file(vim / "vim", "vim");
    tk::write_file(jq / "jq", "jq");
    xvm::VersionDB db;
    xvm::add_version(db, "vim", "9.2", vim.string());
    xvm::add_version(db, "jq", "1.7", jq.string());
    db["vim"].versions["9.2"].envs["VIM"] = (vim.parent_path() / "share/vim").string();

    const auto in = xlings::subos_root::inputs(home.dir(), home.dir() / "subos/box",
                                               xvm::Workspace{{"vim", "9.2"}, {"jq", "1.7"}}, db);
    const auto target_of = [&](std::string_view name) {
        for (const auto& p : in.programs)
            if (p.name == name) return p.target;
        return fs::path{};
    };
    expect(eq(target_of("vim"), home.dir() / "bin/xlings")) << "its environment is added by the shim";
    expect(eq(target_of("jq"), jq / "jq")) << "nothing to add: linked straight to the payload";
}};

// The system starts no ok file, and nothing by a link to a file that is not there. `/usr/bin/xlings` was such a link in
// every system since xlings is an ok package. Both keep their shim; that of xlings is its version's launcher.
UTest RootProgramEnv__WhatTheSystemCannotStartKeepsItsShim{"RootProgramEnv.WhatTheSystemCannotStartKeepsItsShim", tag{"area:subos"}, clause{"ROOT-PROGRAM-ENV"}, [] {
    auto home = tk::Home::isolated("root-program-ok");
    const auto store = home.dir() / "data/xpkgs";
    xvm::VersionDB db;
    const auto ok = [&](const std::string& name, const std::string& version, const std::string& file) {
        const auto payload = store / ("xim-x-" + name) / version;
        tk::write_file(payload / file, "image");
        xvm::add_version(db, name, version, payload.string());
        db[name].versions[version].format = "ok";
        db[name].versions[version].file = file;
        return payload;
    };
    ok("gitany", "0.1.2", "gitany.okb");
    xvm::add_version(db, "gone", "1.0.0", (store / "xim-x-gone/1.0.0/bin").string());
    const auto client = ok("xlings", "2026.12.22.2", "xlings.okb");
    const auto program = [&](std::string_view name) {
        const auto in = xlings::subos_root::inputs(home.dir(), home.dir() / "subos/box",
                                                   xvm::Workspace{{"gitany", "0.1.2"}, {"gone", "1.0.0"}, {"xlings", "2026.12.22.2"}}, db);
        for (const auto& p : in.programs)
            if (p.name == name) return p.target;
        return fs::path{};
    };
    expect(eq(program("gitany"), home.dir() / "bin/xlings")) << "its runner is chosen by the shim";
    expect(eq(program("gone"), home.dir() / "bin/xlings")) << "its shim says what is missing";
    expect(eq(program("xlings"), home.dir() / "bin/xlings")) << "a payload without its launcher";
    const auto launcher = client / "bin" / ("xlings" + std::string(tk::is_windows ? ".exe" : ""));
    tk::write_file(launcher, "launcher");
    expect(eq(program("xlings"), launcher)) << "the version runs that the generation holds";
}};

// A root's default runtime is the one its generation carries (part 3 §4):
// usr/lib/xlings-abi/<family>, what the home's runtime indirection is inside it.
UTest RootProgramEnv__ARootCarriesItsOwnRuntimeInItsGeneration{"RootProgramEnv.ARootCarriesItsOwnRuntimeInItsGeneration", tag{"area:subos"}, clause{"RUNTIME-SCOPE"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the runtime indirection is Linux's").str());
    auto home = tk::Home::isolated("root-runtime");
    const auto glibc = home.dir() / "data/xpkgs/xim-x-glibc/2.44.3";
    tk::write_file(glibc / "lib64/ld-linux-x86-64.so.2", "loader");
    tk::write_file(glibc / "lib64/libc.so.6", "libc");
    tk::write_file(glibc / "bin/ldd", "ldd");
    xvm::VersionDB db;
    xvm::add_version(db, "ldd", "2.44.3", (glibc / "bin").string());
    const auto in = xlings::subos_root::inputs(home.dir(), home.dir() / "subos/box", xvm::Workspace{{"ldd", "2.44.3"}}, db);
    std::map<std::string, fs::path> runtime(in.runtime.begin(), in.runtime.end());
    expect(eq(runtime["linux-x86_64-glibc/libc.so.6"], glibc / "lib64/libc.so.6"));
    expect(eq(runtime["linux-x86_64-glibc/ld-linux-x86-64.so.2"], glibc / "lib64/ld-linux-x86-64.so.2"));
}};
