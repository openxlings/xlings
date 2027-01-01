import luban.testkit;
import std;
import mcpplibs.xpkg;
import mcpplibs.xpkg.executor;
import xlings.core.xim.lua_protocol;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace xp = mcpplibs::xpkg;
namespace protocol = xlings::xim::lua_protocol;

UTest LuaProtocol__PreservesArchitectureResourcesAndAllDependencyDomains{"LuaProtocol.PreservesArchitectureResourcesAndAllDependencyDomains", [] {
    xp::Package package;
    package.spec = "2";
    package.name = "tool";
    package.namespace_ = "fixture";
    package.description = "unicode 路径";
    package.type = xp::PackageType::Config;
    package.status = xp::PackageStatus::Stable;
    package.programs = {"tool", "tool-cc"};
    package.archs = {"aarch64"};
    package.xpm.source = "xlings-res";
    package.xpm.source_mirrors = {{"CN", "cn/${version}"}};
    package.xpm.platform_sources = {{"linux", "mirror/${arch}"}};
    package.xpm.platform_source_mirrors = {{"linux", {{"GLOBAL", "global"}}}};
    auto& resource = package.xpm.entries["linux"]["1.2.3"];
    resource.revision = 7;
    resource.is_res = true;
    resource.ref = "stable";
    resource.archs["aarch64"] = {.url = "url", .sha256 = "sha", .mirrors = {{"CN", "cn-url"}}};
    resource.sha256_by_arch = {{"aarch64", "checksum"}};
    resource.arch_alias = {{"aarch64", "arm64"}};
    package.xpm.runtime_deps["linux"] = {"fixture:lib@>=2"};
    package.xpm.build_deps["linux"] = {"host:compiler@4"};
    package.xpm.deps["linux"] = {"fixture:lib@>=2", "host:compiler@4"};
    package.xpm.exports["linux"].runtime = {.loader = "ld", .libdirs = {"lib64"}, .abi = "musl", .host_libdirs = {"lib"}};
    package.xpm.inherits = {{"ubuntu", "linux"}};
    // An image's table, what starts its programs, and what one entry states of its own.
    package.xpm.runner_deps["openkal"] = "xim:okrun@>=0.10.0";
    package.xpm.dep_binds["linux"].runtime["fixture:lib"] = "follow";
    auto& image = package.xpm.entries["openkal"]["1.2.3"];
    image.runtime_deps = {"fixture:data"};
    image.runtime_deps_stated = image.deps_written = true;
    image.runner_dep = "xim:okrun@^0.11";
    image.dep_binds.runtime["fixture:data"] = "bound";
    package.runs["ok"] = {.program = "tool", .command = {"${program}", "--", "${file}"}};
    package.presents["luban"] = {.program = "tool", .command = {"${program}", "__present", "${scope}"}};
    const auto restored = protocol::package(protocol::encode(package));
    expect(eq(restored.type, package.type));
    expect(eq(restored.description, package.description));
    expect(eq(restored.xpm.entries.at("linux").at("1.2.3").archs.at("aarch64").mirrors.at("CN"), "cn-url"));
    expect(eq(restored.xpm.entries.at("linux").at("1.2.3").revision, 7));
    expect(eq(restored.xpm.entries.at("linux").at("1.2.3").arch_alias.at("aarch64"), "arm64"));
    expect(eq(restored.xpm.platform_source_mirrors.at("linux").at("GLOBAL"), "global"));
    expect(eq(restored.xpm.runtime_deps, package.xpm.runtime_deps));
    expect(eq(restored.xpm.build_deps, package.xpm.build_deps));
    expect(eq(restored.xpm.runner_deps, package.xpm.runner_deps));
    expect(restored.xpm.dep_binds == package.xpm.dep_binds);
    const auto& taken = restored.xpm.entries.at("openkal").at("1.2.3");
    expect(eq(taken.runtime_deps, image.runtime_deps));
    expect(taken.runtime_deps_stated && !taken.build_deps_stated && taken.deps_written);
    expect(eq(taken.runner_dep, image.runner_dep));
    expect(taken.dep_binds == image.dep_binds);
    expect(eq(restored.xpm.exports.at("linux").runtime.abi, "musl"));
    expect(eq(restored.xpm.exports.at("linux").runtime.host_libdirs, package.xpm.exports.at("linux").runtime.host_libdirs));
    // What a package declares the host runs crosses whole: a presenter read in the worker presents.
    expect(eq(restored.runs.at("ok").command, package.runs.at("ok").command));
    expect(eq(restored.presents.at("luban").program, "tool"));
    expect(eq(restored.presents.at("luban").command.back(), "${scope}"));
    auto malformed = protocol::encode(package);
    malformed.erase("xpm");
    expect(throws<nlohmann::json::exception>([&] { protocol::package(malformed); }));
}};

UTest LuaProtocol__PreservesResolvedDependenciesLogsAndDeferredScopeEffects{"LuaProtocol.PreservesResolvedDependenciesLogsAndDeferredScopeEffects", [] {
    xp::HookInvocation invocation;
    invocation.action = xp::HookAction::RunHook;
    invocation.hook = xp::HookType::Config;
    invocation.package = "recipe.lua";
    invocation.context.args = {"a b", "--credential=secret"};
    invocation.context.install_dir = "payload";
    invocation.context.install_file = "archive.tar.gz";
    invocation.context.hook_log = "only-this-hook.log";
    invocation.context.dependency_store_roots = {"one", "two"};
    invocation.context.deps_exports["lib@>=2"] = {
        .loader = "/store/ld", .libdirs = {"/store/lib"}, .abi = "musl"};
    invocation.context.resolved_deps["lib@>=2"] = {.spec = "lib@>=2",
                                                   .name = "fixture:lib",
                                                   .version = "2.4",
                                                   .install_dir = "/store/lib",
                                                   .libdirs = {"/store/lib/lib64"},
                                                   .source = "plan-range"};
    // The build dependencies' records cross apart from the runtime ones (libxpkg 0.0.76).
    invocation.context.resolved_build_deps["xim:patchelf@0.18.0"] = {.spec = "xim:patchelf@0.18.0",
                                                                     .name = "xim:patchelf",
                                                                     .version = "0.18.0",
                                                                     .install_dir = "/store/patchelf",
                                                                     .libdirs = {},
                                                                     .source = "plan-exact"};
    const auto restored = protocol::invocation(protocol::encode(invocation));
    expect(eq(restored.context.resolved_build_deps.at("xim:patchelf@0.18.0").install_dir, "/store/patchelf"));
    expect(!restored.context.resolved_deps.contains("xim:patchelf@0.18.0"));
    expect(eq(restored.context.args, invocation.context.args));
    expect(eq(restored.context.hook_log, invocation.context.hook_log));
    expect(eq(restored.context.resolved_deps.at("lib@>=2").source, "plan-range"));
    expect(eq(restored.context.dependency_store_roots, invocation.context.dependency_store_roots));
    xp::HookResponse response;
    response.result = {.success = true, .output = "log output", .version = "2.4"};
    response.hooks[3] = true;
    response.xvm_ops.push_back({.op = "add",
                                .name = "tool",
                                .version = "2.4",
                                .binding = "suite@2.4",
                                .src = "share/data",
                                .dst = "usr/share/data",
                                .args = {"a b"},
                                .envs = {{"MODE", "value"}}});
    response.xvm_ops.front().file = "lib/${arch}/tool.oke";
    response.xvm_ops.front().format = "ok";
    response.xvm_ops.front().runner = "xim:okrun>=0.7.1";
    response.install_requests = {{.op = "install", .target = "fixture:extra@1"}};
    const auto answer = protocol::response(protocol::encode(response));
    expect(fatal(eq(answer.xvm_ops.size(), 1u)));
    expect(eq(answer.xvm_ops.front().binding, "suite@2.4"));
    expect(eq(answer.xvm_ops.front().args, (std::vector<std::string>{"a b"})));
    expect(eq(answer.xvm_ops.front().envs, response.xvm_ops.front().envs));
    // A program's file, format and runner cross whole: a program read in the worker keeps how it starts.
    expect(eq(answer.xvm_ops.front().file, "lib/${arch}/tool.oke"));
    expect(eq(answer.xvm_ops.front().format, "ok"));
    expect(eq(answer.xvm_ops.front().runner, "xim:okrun>=0.7.1"));
    expect(eq(answer.install_requests.front().target, "fixture:extra@1"));
    auto malformed = protocol::encode(response);
    malformed.erase("install_requests");
    expect(throws<nlohmann::json::exception>([&] { protocol::response(malformed); }));
}};

// What libxpkg 0.0.68 adds to a hook's result and to an entry crosses the
// worker boundary as it is: a hook run in a worker says the same as one run in
// this process (design 2026-11-27 §9.2, §9.3, §9.6, §9.7).
UTest LuaProtocol__CarriesNoticesFailedCallsThePatchResultAndStrip{"LuaProtocol.CarriesNoticesFailedCallsThePatchResultAndStrip", tag{"area:xim"}, clause{"HOOK-BOUNDARY-RESULT"}, [] {
    xp::HookResponse response;
    response.result = {.success = true, .output = "out"};
    response.result.notices = {{.level = "warn", .text = "the GPU driver is old"},
                               {.level = "error", .text = "路径 has no lib"}};
    response.result.call_failures = {{.call = "os.mv", .what = "a -> b", .why = "No such file or directory"}};
    response.result.elfpatch = xp::ElfpatchResult{.outcome = "skipped", .reason = "patchelf was not found",
                                                  .scanned = 9, .patched = 0, .failed = 0,
                                                  .skipped_foreign = 2, .skipped_static = 3,
                                                  .skipped_listed = 1, .tool_missing = "patchelf"};
    auto answer = protocol::response(protocol::encode(response));
    expect(fatal(eq(answer.result.notices.size(), 2u)));
    expect(eq(answer.result.notices[1].level, "error"));
    expect(eq(answer.result.notices[1].text, "路径 has no lib"));
    expect(fatal(eq(answer.result.call_failures.size(), 1u)));
    expect(eq(answer.result.call_failures[0].what, "a -> b"));
    expect(fatal(static_cast<bool>(answer.result.elfpatch.has_value())));
    expect(eq(answer.result.elfpatch->skipped_foreign, 2));
    expect(eq(answer.result.elfpatch->tool_missing, "patchelf"));
    response.result.elfpatch.reset();
    expect(!static_cast<bool>(protocol::response(protocol::encode(response)).result.elfpatch.has_value()));

    xp::Package package;
    package.name = "tool";
    package.xpm.platform_strip = {{"linux", 1}};
    auto& entry = package.xpm.entries["linux"]["1.0.0"];
    entry.strip = 0;
    entry.floor = 3;
    const auto restored = protocol::package(protocol::encode(package));
    expect(eq(restored.xpm.platform_strip.at("linux"), 1));
    expect(eq(restored.xpm.entries.at("linux").at("1.0.0").strip, 0));
    expect(eq(restored.xpm.entries.at("linux").at("1.0.0").floor, 3));
}};
