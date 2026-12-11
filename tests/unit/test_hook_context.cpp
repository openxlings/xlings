// The context a recipe's code runs with has one constructor (#566): every
// entry gets the same bin directory, SubOS root and architecture.
import xlings.test.support;
import std;
import mcpplibs.xpkg.executor;
import xlings.core.config;
import xlings.core.xim.hook_context;
import xlings.platform.target;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;

UTest HookContext__EveryEntryGetsTheSameArtifactPathsAndTheArchitecture{"HookContext.EveryEntryGetsTheSameArtifactPathsAndTheArchitecture", tag{"area:xim"}, clause{"HOOK-CONTEXT-ONE"}, [] {
    // A package's hooks and a script: two entries, one constructor.
    const auto hook = xlings::xim::make_execution_context({
        .pkg_name = "probe", .version = "1.0.0",
        .recipe = "/index/pkgs/p/probe.lua", .install_dir = "/store/probe/1.0.0",
        .xpkg_dir = "/index/pkgs/p",
    });
    const auto script = xlings::xim::make_execution_context({
        .xpkg_dir = "/store", .args = {"a", "b"},
    });
    const auto subos = xlings::Config::xvm_artifact_subos_dir();
    for (const auto* ctx : {&hook, &script}) {
        expect(eq(ctx->bin_dir, subos / "bin"));
        expect(eq(fs::path(ctx->subos_sysrootdir), subos));
        // The home's host machine: what pkginfo.arch() answers in a hook.
        expect(eq(ctx->arch, std::string(xlings::platform::build_arch())));
        expect(!static_cast<bool>(ctx->platform.empty()));
        expect(!static_cast<bool>(ctx->run_dir.empty()));
        expect(!static_cast<bool>(ctx->dependency_store_roots.empty()));
    }
    expect(eq(hook.install_dir, fs::path("/store/probe/1.0.0")));
    expect(eq(script.args, (std::vector<std::string>{"a", "b"})));
}};

// The index root is the recipe's index, by its layout: three levels up from a
// file in no index is any directory -- `/` for /tmp/x/script.lua -- and the
// worker mounts the root it is given (read-only, all of it).
UTest HookContext__AFileInNoIndexHasNoIndexRootOfItsOwn{"HookContext.AFileInNoIndexHasNoIndexRootOfItsOwn", tag{"area:xim"}, clause{"HOOK-INDEX-ROOT"}, [] {
    auto home = xlings::test::Home::isolated("hook-context-index-root");
    const auto index = home.root() / "idx";
    fs::create_directories(index / "pkgs" / "p");
    fs::create_directories(index / "libs");
    bool libs = false;
    expect(eq(fs::path(xlings::xim::pkgindex_root_for(index / "pkgs" / "p" / "probe.lua", &libs)), index));
    expect(static_cast<bool>(libs));

    const auto primary = xlings::Config::global_data_dir() / "xim-pkgindex";
    for (const auto& file : {fs::path("/s.lua"), fs::path("/x/s.lua"), fs::path("/tmp/x/s.lua"),
                             home.root() / "scripts" / "s.lua", index / "pkgs" / "s.lua"}) {
        const auto root = xlings::xim::pkgindex_root_for(file);
        expect(static_cast<bool>(root.empty() || fs::path(root) == primary)) << file << " -> " << root;
    }
    // A script's context has no index.
    const auto script = xlings::xim::make_execution_context({ .xpkg_dir = "/store" });
    expect(static_cast<bool>(script.pkgindex_dir.empty())) << script.pkgindex_dir;
}};
