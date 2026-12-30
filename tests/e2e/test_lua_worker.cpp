import luban.testkit;
import std;
import mcpplibs.xpkg.executor;
import luban.subos.worker;
import xlings.core.xim.lua_protocol;
import luban.okelf;
import nlohmann.json;
import luban.hostdoor;
import mcpplibs.os;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace xp = mcpplibs::xpkg;
namespace protocol = xlings::xim::lua_protocol;
namespace transport = luban::subos::worker;

E2E LuaWorker__DedicatedControlPipesPreserveOneLuaStateAndCumulativeEffects{"LuaWorker.DedicatedControlPipesPreserveOneLuaStateAndCumulativeEffects", tag{"area:xim"}, cap::xlings_bin, cap::native_xlings, [] {
    auto home = tk::Home::isolated("lua-worker-protocol");
    const auto recipe = home.root() / "worker.lua";
    tk::write_file(recipe, R"LUA(
        io.stdout:write('raw top-level output is never a control message\n')
        import('xim.libxpkg.xvm')
        import('xim.libxpkg.pkgmanager')
        local configured = false
        function install()
            configured = true
            xvm.add('first', {version='1.0.0', args={'space value'}})
            pkgmanager.install('fixture:extra@1.0.0')
            return true
        end
        function config()
            assert(configured, 'Lua state was reloaded')
            xvm.add('second', {type='files', src='share/data', dst='usr/share/data'})
            pkgmanager.remove('fixture:old')
            return true
        end
    )LUA");
    auto process = transport::Process::launch({tk::xlings_binary().string(), "__xpkg-worker"}, home.env());
    expect(fatal(static_cast<bool>(process))) << process.error();
    auto invoke = [&](xp::HookInvocation request) {
        nlohmann::json input = {{"protocol", xp::kHookBoundaryProtocol},
                                {"operation", "executor"},
                                {"invocation", protocol::encode(request)},
                                {"environment", nlohmann::json::object()},
                                {"cwd", home.root().generic_string()},
                                {"capture_log", (home.root() / "recipe.log").generic_string()}};
        auto wire = process->exchange(input.dump());
        if (!wire)
            throw std::runtime_error(wire.error());
        auto answer = nlohmann::json::parse(*wire);
        if (!answer.at("ok").get<bool>())
            throw std::runtime_error(answer.at("error").get<std::string>());
        return protocol::response(answer.at("value"));
    };
    auto executor = xp::create_executor(recipe, invoke);
    expect(fatal(static_cast<bool>(executor))) << executor.error();
    expect(ne(tk::read_file(home.root() / "recipe.log").find("raw top-level output"), std::string::npos));
    xp::ExecutionContext context;
    context.install_dir = home.root() / "payload";
    context.pkg_name = "worker";
    context.version = "1.0.0";
    expect(fatal(static_cast<bool>(executor->run_hook(xp::HookType::Install, context).success)));
    expect(fatal(eq(executor->xvm_operations().size(), 1u)));
    expect(fatal(static_cast<bool>(executor->run_hook(xp::HookType::Config, context).success)));
    expect(fatal(eq(executor->xvm_operations().size(), 2u)));
    expect(eq(executor->xvm_operations()[0].args, (std::vector<std::string>{"space value"})));
    expect(fatal(eq(executor->install_requests().size(), 2u)));
    expect(eq(executor->install_requests()[1].target, "fixture:old"));
}};

// The host door's program starts a worker for an image (session family design S2c): it holds the
// worker's unit and hands back the exchange, over which a hook runs as over a worker this program
// started itself.
E2E LuaWorker__TheHostDoorStartsAWorkerAndHandsBackItsExchange{"LuaWorker.TheHostDoorStartsAWorkerAndHandsBackItsExchange", tag{"area:xim"}, clause{"HOSTDOOR-CONFINE-START"}, cap::xlings_bin, cap::native_xlings, [] {
    if (!mcpplibs::os::channel::available())
        skip((std::ostringstream{} << "no channels on this system").str());
    auto home = tk::Home::isolated("lua-worker-door");
    const auto recipe = home.root() / "worker.lua";
    tk::write_file(recipe, R"LUA(
        import('xim.libxpkg.xvm')
        function install()
            xvm.add('first', {version='1.0.0'})
            return true
        end
    )LUA");
    luban::hostdoor::Client door{luban::hostdoor::start(tk::xlings_binary(), {"__door"})};
    nlohmann::json env = nlohmann::json::object();
    for (const auto& [k, v] : home.env()) env[k] = v;
    auto started = door.call("confine_start", nlohmann::json{{"argv", {tk::xlings_binary().string(), "__xpkg-worker"}},
                                                             {"env", env}});
    expect(fatal(static_cast<bool>(started))) << started.reason;
    expect(fatal(eq(started.streams.size(), 2u)));
    auto process = transport::Process::adopt(std::move(started.streams[0]), std::move(started.streams[1]));
    auto invoke = [&](xp::HookInvocation request) {
        nlohmann::json input = {{"protocol", xp::kHookBoundaryProtocol},
                                {"operation", "executor"},
                                {"invocation", protocol::encode(request)},
                                {"environment", nlohmann::json::object()},
                                {"cwd", home.root().generic_string()},
                                {"capture_log", (home.root() / "recipe.log").generic_string()}};
        auto wire = process.exchange(input.dump());
        if (!wire)
            throw std::runtime_error(wire.error());
        auto answer = nlohmann::json::parse(*wire);
        if (!answer.at("ok").get<bool>())
            throw std::runtime_error(answer.at("error").get<std::string>());
        return protocol::response(answer.at("value"));
    };
    auto executor = xp::create_executor(recipe, invoke);
    expect(fatal(static_cast<bool>(executor))) << executor.error();
    xp::ExecutionContext context;
    context.install_dir = home.root() / "payload";
    context.pkg_name = "worker";
    context.version = "1.0.0";
    expect(fatal(static_cast<bool>(executor->run_hook(xp::HookType::Install, context).success)));
    expect(eq(executor->xvm_operations().size(), 1u));
    expect(eq(door.call("confine_start", nlohmann::json{{"argv", nlohmann::json::array()}}).kind,
              luban::hostdoor::Answer::Kind::Failed)) << "nothing to start";
}};

E2E LuaWorker__MalformedPolicyStopsBeforeAnyRecipeTopLevelCode{"LuaWorker.MalformedPolicyStopsBeforeAnyRecipeTopLevelCode", tag{"area:xim"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("lua-worker-no-fallback");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto marker = home.root() / "host-top-level";
    const auto script = home.root() / "script.lua";
    tk::write_file(script, "local f=assert(io.open([[" + marker.generic_string() +
                               "]],'w')); f:write('host');f:close()\nfunction xpkg_main() end\n");
    tk::write_file(home.dir() / "config" / "subos" / "box" / "policy.json", "{invalid policy");
    const auto result = home.xlings({"script", script.string()}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(result.exit_code, 0)) << result.transcript();
    expect(!static_cast<bool>(fs::exists(marker)));
    expect(ne(result.transcript().find("policy"), std::string::npos));
}};

E2E LuaWorker__DeclaredPolicyIsolatesWholeLuaIncludingIoExecuteAndPopen{"LuaWorker.DeclaredPolicyIsolatesWholeLuaIncludingIoExecuteAndPopen", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    auto home = tk::Home::isolated("lua-worker-isolation");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=dev"}).exit_code, 0)));
    const auto recipe_logs = home.dir() / "logs" / "recipes";
    expect(fatal(!static_cast<bool>(fs::exists(recipe_logs))));
    const auto forbidden = home.root() / "host-secret";
    const auto external = home.root() / "external-recipes";
    const auto script = home.dir() / "data/external-recipes/script.lua";
    fs::create_directories(external);
    fs::create_directories(script.parent_path().parent_path());
    fs::create_directory_symlink(external, script.parent_path());
    tk::write_file(forbidden, "host original");
    const auto quoted = "'" + forbidden.generic_string() + "'";
    const std::string load_output = "RECIPE_LOAD_OUTPUT_BELONGS_IN_ITS_LOG";
    tk::write_file(script, "print('" + load_output + "')\nlocal r=io.open([[" +
                               forbidden.generic_string() +
                               "]],'r'); assert(r==nil, 'unrelated host file became visible')\n"
                               "local f=io.open([[" +
                               forbidden.generic_string() +
                               "]],'w'); if f then f:write('virtual top-level'); f:close() end\n"
                               "function xpkg_main()\n"
                               " os.execute([[printf escaped > " +
                               quoted +
                               "]])\n"
                               " local p=assert(io.popen([[printf escaped > " +
                               quoted +
                               "; printf alive]])); assert(p:read('*a')=='alive'); p:close()\n"
                               "end\n");
    const auto result = home.xlings({"script", script.string()}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(eq(result.exit_code, 0)) << result.transcript();
    expect(eq(result.out.find(load_output), std::string::npos));
    expect(fatal(static_cast<bool>(fs::is_directory(recipe_logs))));
    bool output_published = false;
    for (const auto& file : fs::directory_iterator(recipe_logs)) {
        if (file.path().filename().string().ends_with(".executor.load.log") &&
            tk::read_file(file.path()).find(load_output) != std::string::npos)
            output_published = true;
    }
    expect(static_cast<bool>(output_published));
    expect(eq(tk::read_file(forbidden), "host original"));
    expect(static_cast<bool>(fs::is_symlink(script.parent_path())));
}};

// A person's own index lies where they keep it, in a place the worker has a private one of: each recipe is shown there.
E2E LuaWorker__AnIndexKeptOutsideTheHomeIsReadUnderAPolicy{"LuaWorker.AnIndexKeptOutsideTheHomeIsReadUnderAPolicy", tag{"area:xim"}, tag{"medium"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("lua-worker-index");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=dev"}).exit_code, 0)));
    const auto index = home.root() / "my-index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs/k/kept.lua", R"LUA(
        package = { spec = "1", name = "kept", type = "package", xpm = { linux = { ["1.0.0"] = {} } } }
        import("xim.libxpkg.pkginfo")
        function install()
            os.mkdir(path.join(pkginfo.install_dir(), "share"))
            io.writefile(path.join(pkginfo.install_dir(), "share", "said"), "by its hook")
            return true
        end
    )LUA");
    expect(fatal(eq(home.xlings({"config", "--index-repo", "mine:" + index.string()}).exit_code, 0)));
    const auto installed = home.xlings({"install", "-y", "mine:kept@1.0.0"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    expect(eq(tk::read_file(home.dir() / "data/xpkgs/mine-x-kept/1.0.0/share/said"), "by its hook"));
}};

E2E LuaWorker__RecipeLogDirectorySymlinkRefusesBeforeRecipeLoad{"LuaWorker.RecipeLogDirectorySymlinkRefusesBeforeRecipeLoad", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    auto home = tk::Home::isolated("lua-log-symlink");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=dev"}).exit_code, 0)));
    const auto outside = home.root() / "user-log-directory";
    const auto sentinel = outside / "user-file";
    tk::write_file(sentinel, "user-owned bytes");
    const auto before = fs::last_write_time(sentinel);
    const auto recipe_logs = home.dir() / "logs" / "recipes";
    fs::create_directories(recipe_logs.parent_path());
    fs::create_directory_symlink(outside, recipe_logs);
    const auto script = home.root() / "script.lua";
    tk::write_file(script, "error('RECIPE_TOP_LEVEL_MUST_NOT_RUN')\nfunction xpkg_main() end\n");
    const auto result = home.xlings({"script", script.string()}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(result.exit_code, 0)) << result.transcript();
    expect(ne(result.transcript().find("recipe log directory"), std::string::npos));
    expect(eq(result.transcript().find("RECIPE_TOP_LEVEL_MUST_NOT_RUN"), std::string::npos));
    expect(static_cast<bool>(fs::is_symlink(recipe_logs)));
    expect(eq(tk::read_file(sentinel), "user-owned bytes"));
    expect(eq(fs::last_write_time(sentinel), before));
    expect(eq(std::distance(fs::directory_iterator(outside), fs::directory_iterator{}), 1));
}};

namespace {
void expect_payloadless_config_removal(bool sandbox) {
    auto home = tk::Home::isolated(sandbox ? "lua-config-remove" : "config-remove-legacy");
    if (sandbox)
        expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    for (const auto name : {"config-explicit", "config-bare"}) {
        tk::write_file(repo / "pkgs/c" / (std::string(name) + ".lua"),
                       "package={spec='1',name='" + std::string(name) +
                           "',type='config',archs={'x86_64','aarch64'},"
                           "xpm={linux={['latest']={ref='1.0.0'},['1.0.0']={}}}}\n"
                           "function uninstall() print('PAYLOADLESS_UNINSTALL_" +
                           name + "'); return true end\n");
    }
    tk::write_file(repo / "pkgs/c/config-failed.lua",
                   "package={spec='1',name='config-failed',type='config',"
                   "archs={'x86_64','aarch64'},xpm={linux={['1.0.0']={}}}}\n"
                   "function uninstall() error('PAYLOADLESS_UNINSTALL_ACTUAL_FAILURE') end\n");
    const auto primary = home.root() / "empty-primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    nlohmann::json config = {
        {"mirror", "GLOBAL"},
        {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos",
         nlohmann::json::array(
             {{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
              {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin/xlings");
    const auto initialized = home.xlings({"self", "init"});
    expect(fatal(eq(initialized.exit_code, 0))) << initialized.transcript();
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    if (sandbox)
        expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=dev"}).exit_code, 0)));
    for (const auto name : {"config-explicit", "config-bare"}) {
        const auto package_parent = home.dir() / "data/xpkgs" / ("fixture-x-" + std::string(name));
        expect(fatal(!static_cast<bool>(fs::exists(package_parent))));
        const auto coordinate = "fixture:" + std::string(name) +
                                (std::string_view(name) == "config-explicit" ? "@1.0.0" : "");
        const auto result =
            home.xlings({"remove", coordinate, "-y"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
        expect(fatal(eq(result.exit_code, 0))) << result.transcript();
        const auto log =
            home.dir() / "logs/hooks" / ("fixture-" + std::string(name) + "@1.0.0.uninstall.log");
        const auto output = tk::read_file(log);
        const auto marker = "PAYLOADLESS_UNINSTALL_" + std::string(name);
        const auto first = output.find(marker);
        expect(fatal(ne(first, std::string::npos))) << result.transcript() << '\n' << output;
        expect(eq(output.find(marker, first + marker.size()), std::string::npos));
        expect(!static_cast<bool>(fs::exists(package_parent / "1.0.0")));
    }
    const auto explicit_log = home.dir() / "logs/hooks/fixture-config-explicit@1.0.0.uninstall.log";
    const auto previous_log = tk::read_file(explicit_log);
    const auto invalid = home.xlings({"remove", "fixture:config-explicit@9.9.9", "-y"},
                                     {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(invalid.exit_code, 0)) << invalid.transcript();
    expect(eq(tk::read_file(explicit_log), previous_log));
    const auto failed = home.xlings({"remove", "fixture:config-failed@1.0.0", "-y"},
                                    {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(failed.exit_code, 0)) << failed.transcript();
    expect(ne(failed.transcript().find("PAYLOADLESS_UNINSTALL_ACTUAL_FAILURE"), std::string::npos))
        << failed.transcript();
}
} // namespace

E2E LuaWorker__PayloadlessConfigRemovalInspectsReadonlyAndRunsEachHookOnce{"LuaWorker.PayloadlessConfigRemovalInspectsReadonlyAndRunsEachHookOnce", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    expect_payloadless_config_removal(true);
}};

E2E LuaWorker__UndeclaredPayloadlessConfigRemovalRunsWithoutASandbox{"LuaWorker.UndeclaredPayloadlessConfigRemovalRunsWithoutASandbox", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    expect_payloadless_config_removal(false);
}};

E2E LuaWorker__RuntimeInterpreterAliasUnderPrivateTmpRemainsExecutableAndReadonly{"LuaWorker.RuntimeInterpreterAliasUnderPrivateTmpRemainsExecutableAndReadonly", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    const auto runtime = luban::okelf::read(tk::xlings_binary());
    expect(fatal(static_cast<bool>(runtime)));
    if (runtime->interpreter.empty())
        skip((std::ostringstream{} << "static entry has no PT_INTERP alias to exercise").str());
    auto home = tk::Home::isolated("lua-loader");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));

    struct LoaderStage {
        fs::path root;
        ~LoaderStage() {
            if (!root.empty()) {
                std::error_code error;
                fs::remove_all(root, error); // exclusively reserved fixture directory
            }
        }
    } stage;
    std::random_device random;
    for (int attempt = 0; attempt != 32; ++attempt) {
        const auto candidate = fs::path("/tmp") / std::format("lw{:08x}", random());
        if (fs::create_directory(candidate)) {
            stage.root = candidate;
            break;
        }
    }
    expect(fatal(!static_cast<bool>(stage.root.empty())));
    const auto loader = stage.root / "l" / "ld";
    fs::create_directory(stage.root / "s");
    fs::create_directory(stage.root / "f");
    fs::copy_file(fs::canonical(runtime->interpreter), stage.root / "f" / "ld");
    fs::create_symlink(stage.root / "f" / "ld", stage.root / "s" / "ld");
    fs::create_directory_symlink("s", stage.root / "l");
    expect(fatal(le(loader.generic_string().size(), runtime->interpreter.size())));
    const auto original_loader = tk::read_file(loader);
    auto entry_bytes = tk::read_file(tk::xlings_binary());
    const auto position = entry_bytes.find(runtime->interpreter + '\0');
    expect(fatal(ne(position, std::string::npos)));
    const auto replacement = loader.generic_string();
    entry_bytes.replace(position, runtime->interpreter.size(),
                        replacement +
                            std::string(runtime->interpreter.size() - replacement.size(), '\0'));
    const auto entry = home.root() / "entry" / "xlings";
    fs::create_directories(entry.parent_path());
    tk::place_entry(entry);
    tk::write_file(entry, entry_bytes);
    const auto patched = luban::okelf::read(entry);
    expect(fatal(static_cast<bool>(patched)));
    expect(fatal(eq(patched->interpreter, replacement)));
    auto environment = home.env();
    environment["XLINGS_ACTIVE_SUBOS"] = "box";
    const auto host =
        tk::run({.argv = {entry.string(), "--version"}, .env = environment, .cwd = home.root()});
    expect(fatal(eq(host.exit_code, 0))) << host.transcript();
    const auto secret = stage.root / "unrelated-host-data";
    tk::write_file(secret, "host secret");
    const auto script = home.root() / "script.lua";
    tk::write_file(script, "assert(io.open([[" + secret.generic_string() +
                               "]], 'r') == nil, 'runtime mount exposed its parent')\n"
                               "assert(io.open([[" +
                               replacement +
                               "]], 'w') == nil, 'runtime loader is writable')\n"
                               "function xpkg_main() os.execute('uname >/dev/null') end\n");
    for (const auto preset : {"dev", "locked"}) {
        expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=" + std::string(preset)}).exit_code, 0)));
        const auto result = tk::run({.argv = {entry.string(), "script", script.string()},
                                     .env = environment,
                                     .cwd = home.root()});
        expect(eq(result.exit_code, 0)) << preset << '\n' << result.transcript();
    }
    expect(eq(tk::read_file(loader), original_loader));
    expect(eq(tk::read_file(secret), "host secret"));
    expect(static_cast<bool>(fs::is_symlink(stage.root / "l")));
    const auto journal = tk::read_file(home.dir() / "logs" / "subos" / "box" / "events.ndjson");
    expect(ne(journal.find("uname"), std::string::npos));
}};

E2E LuaWorker__FullObservationAuditsHookSubprocessesWithoutArgumentValues{"LuaWorker.FullObservationAuditsHookSubprocessesWithoutArgumentValues", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    auto home = tk::Home::isolated("lua-worker-full-observe");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=locked"}).exit_code, 0)));
    const auto script = home.root() / "script.lua";
    tk::write_file(script,
                   "os.execute('true')\nfunction xpkg_main(argument)\n"
                   " os.execute('uname >/dev/null')\n"
                   " os.execute([[bash -c 'echo probe >/dev/tcp/127.0.0.1/9' >/dev/null 2>&1]])\n"
                   "end\n");
    const std::string secret = "ARGUMENT_VALUE_MUST_NOT_BE_AUDITED";
    const auto result =
        home.xlings({"script", script.string(), secret}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(fatal(eq(result.exit_code, 0))) << result.transcript();
    const auto journal = tk::read_file(home.dir() / "logs" / "subos" / "box" / "events.ndjson");
    expect(ne(journal.find("uname"), std::string::npos));
    expect(ne(journal.find("net-attempt"), std::string::npos));
    expect(ne(journal.find("127.0.0.1"), std::string::npos));
    expect(ne(journal.find("\"result\":\"unknown\""), std::string::npos));
    expect(ne(journal.find("\"worker\":\"lua\""), std::string::npos));
    expect(eq(journal.find(secret), std::string::npos));
}};

E2E LuaWorker__LockedAuditFailureRefusesLuaBeforeItsTopLevelRuns{"LuaWorker.LockedAuditFailureRefusesLuaBeforeItsTopLevelRuns", tag{"area:xim"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    auto home = tk::Home::isolated("lua-worker-locked-audit");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=locked"}).exit_code, 0)));
    const auto journal = home.dir() / "logs" / "subos" / "box" / "events.ndjson";
    std::error_code ec;
    fs::remove(journal, ec);
    fs::create_directories(journal);
    const auto script = home.root() / "script.lua";
    tk::write_file(script, "error('RECIPE_TOP_LEVEL_MUST_NOT_RUN')\nfunction xpkg_main() end\n");
    const auto result = home.xlings({"script", script.string()}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(result.exit_code, 0)) << result.transcript();
    expect(ne(result.transcript().find("audit"), std::string::npos));
    expect(eq(result.transcript().find("RECIPE_TOP_LEVEL_MUST_NOT_RUN"), std::string::npos));
}};

E2E LuaWorker__HostEffectsRejectHostSourcesTraversalAndSymlinksButAcceptOwnedPayloadAssets{"LuaWorker.HostEffectsRejectHostSourcesTraversalAndSymlinksButAcceptOwnedPayloadAssets", tag{"area:xim"}, tag{"medium"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, [] {
    auto home = tk::Home::isolated("lua-worker-host-effects");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    const auto secret = home.root() / "private-user-file";
    tk::write_file(secret, "never expose this host data through a recipe declaration");
    const auto sibling = home.dir() / "data/xpkgs/unrelated-x-payload/1.0.0/user-file";
    tk::write_file(sibling, "unrelated payload bytes");
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(
        repo / "pkgs" / "f" / "fixture.lua",
        R"LUA(
        package = {
            spec = '1', name = 'fixture', type = 'package', archs = {'x86_64','aarch64'},
            xpm = {linux = {['1.0.0']={}, ['2.0.0']={}, ['3.0.0']={}, ['4.0.0']={}}}
        }
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
    )LUA" + std::string("local sibling = io.open([[") + sibling.generic_string() +
            "]], 'w'); assert(not sibling, 'unrelated payload became writable')\n" + R"LUA(
            os.mkdir(pkginfo.install_dir())
            io.writefile(path.join(pkginfo.install_dir(), 'asset'), 'owned payload')
            if pkginfo.version() == '2.0.0' then
    )LUA" + std::string("os.execute('ln -s ' .. string.format('%q', [[") +
            secret.generic_string() +
            "]]) .. ' ' .. string.format('%q', path.join(pkginfo.install_dir(), 'escape')))\n" +
            R"LUA(
            end
            return true
        end
        function config()
            local dir = pkginfo.install_dir()
            xvm.add('fixture', {type='group'})
            if pkginfo.version() == '1.0.0' then
    )LUA" + std::string("xvm.add('escape', {type='files', bindir=[[") +
            secret.parent_path().generic_string() +
            "]], src='private-user-file', dst='usr/share/forbidden'})\n" + R"LUA(
            elseif pkginfo.version() == '2.0.0' then
                xvm.add('escape', {type='files', src='escape', dst='usr/share/forbidden'})
            elseif pkginfo.version() == '3.0.0' then
                xvm.add('escape', {type='files', src='../private-user-file', dst='usr/share/forbidden'})
            else
                xvm.add('owned', {type='files', src='asset', dst='usr/share/owned'})
            end
            return true
        end
    )LUA");
    const auto primary = home.root() / "empty-primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    nlohmann::json config = {
        {"mirror", "GLOBAL"}, {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array({
            {{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
            {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    const auto initialized = home.xlings({"self", "init"});
    expect(fatal(eq(initialized.exit_code, 0))) << initialized.transcript();
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=locked"}).exit_code, 0)));
    expect(fatal(!static_cast<bool>(fs::exists(home.dir() / "data/xpkgs/fixture-x-fixture"))));
    for (const auto version : {"1.0.0", "2.0.0", "3.0.0"}) {
        const auto result =
            home.xlings({"install", "fixture:fixture@" + std::string(version), "-y"},
                        {{"XLINGS_ACTIVE_SUBOS", "box"}});
        expect(ne(result.exit_code, 0)) << result.transcript();
        expect(ne(result.transcript().find("unsafe Lua host effect"), std::string::npos))
            << result.transcript();
        expect(!static_cast<bool>(fs::exists(home.dir() / "subos" / "box" / "usr" / "share" / "forbidden")));
    }
    const auto allowed =
        home.xlings({"install", "fixture:fixture@4.0.0", "-y"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(fatal(eq(allowed.exit_code, 0))) << allowed.transcript();
    expect(eq(tk::read_file(home.dir() / "subos" / "box" / "usr" / "share" / "owned"), "owned payload"));
    expect(eq(tk::read_file(secret), "never expose this host data through a recipe declaration"));
    expect(eq(tk::read_file(sibling), "unrelated payload bytes"));
}};

// A library's registration is its one file: a directory beside it holding a
// link into a payload this package does not record (libglvnd's
// lib/glx-vendor, which the graphics stack fills per host) does not refuse it
// -- a second Luban desktop on a host with the stack lost its desktop so --
// while a library that is itself such a link still is. A link to the
// operating system's own library (a host link sentinel's: NVIDIA's driver) is
// the host's, not a user's data, and is taken.
E2E LuaWorker__ALibraryIsItsOwnFileNotTheLinksBesideIt{"LuaWorker.ALibraryIsItsOwnFileNotTheLinksBesideIt", tag{"area:xim"}, tag{"medium"}, clause{"XIM-LIB-EFFECT-SOURCE"}, only{mcpplibs::mtest::platform::linux}, cap::sandbox, cap::xlings_bin, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("lua-worker-lib-effects");
    expect(fatal(static_cast<bool>(home.seed_sandbox_backend())));
    const auto sibling = home.dir() / "data/xpkgs/unrelated-x-payload/1.0.0/lib/libvendor.so.0";
    tk::write_file(sibling, "a vendor another package links here");
    // The C library this host runs, as a host link sentinel links a driver's.
    fs::path system;
    for (const auto* candidate : {"/usr/lib/x86_64-linux-gnu/libc.so.6", "/usr/lib/aarch64-linux-gnu/libc.so.6",
                                  "/usr/lib64/libc.so.6", "/lib/x86_64-linux-gnu/libc.so.6", "/lib64/libc.so.6"})
        if (std::error_code ec; fs::is_regular_file(candidate, ec)) { system = fs::canonical(candidate, ec); break; }
    expect(fatal(!static_cast<bool>(system.empty()))) << "no libc.so.6 in this host's system library directories";
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(
        repo / "pkgs" / "f" / "fixture.lua",
        R"LUA(
        package = {
            spec = '1', name = 'fixture', type = 'package', archs = {'x86_64','aarch64'},
            xpm = {linux = {['1.0.0']={}, ['2.0.0']={}, ['3.0.0']={}}}
        }
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            local lib = path.join(pkginfo.install_dir(), 'lib')
            os.mkdir(path.join(lib, 'vendor'))
    )LUA" + std::string("local target = [[") + sibling.generic_string() + "]]\n" +
            std::string("local system = [[") + system.generic_string() + "]]\n" + R"LUA(
            os.execute('ln -s ' .. string.format('%q', target) .. ' ' .. string.format('%q', path.join(lib, 'vendor', 'libvendor.so.0')))
            if pkginfo.version() == '1.0.0' then
                io.writefile(path.join(lib, 'libfixture.so.1'), 'the library')
            elseif pkginfo.version() == '2.0.0' then
                os.execute('ln -s ' .. string.format('%q', target) .. ' ' .. string.format('%q', path.join(lib, 'libfixture.so.1')))
            else
                os.execute('ln -s ' .. string.format('%q', system) .. ' ' .. string.format('%q', path.join(lib, 'libfixture.so.1')))
            end
            return true
        end
        function config()
            local lib = path.join(pkginfo.install_dir(), 'lib')
            xvm.add('fixture', {type='group'})
            xvm.add('libfixture.so.1', {type='lib', bindir=lib, filename='libfixture.so.1', alias='libfixture.so.1',
                                        binding='fixture@' .. pkginfo.version()})
            return true
        end
    )LUA");
    const auto primary = home.root() / "empty-primary";
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    fs::create_directories(primary / "pkgs");
    nlohmann::json config = {
        {"mirror", "GLOBAL"}, {"xim", {{"index-repo", primary.generic_string()}}},
        {"index_repos", nlohmann::json::array({
            {{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
            {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}};
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    const auto initialized = home.xlings({"self", "init"});
    expect(fatal(eq(initialized.exit_code, 0))) << initialized.transcript();
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "config", "box", "--sandbox=locked"}).exit_code, 0)));
    const auto own =
        home.xlings({"install", "fixture:fixture@1.0.0", "-y"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(eq(own.exit_code, 0)) << own.transcript();
    expect(eq(own.transcript().find("unsafe Lua host effect"), std::string::npos)) << own.transcript();
    const auto escaping =
        home.xlings({"install", "fixture:fixture@2.0.0", "-y"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(ne(escaping.exit_code, 0)) << escaping.transcript();
    expect(ne(escaping.transcript().find("unsafe Lua host effect"), std::string::npos)) << escaping.transcript();
    const auto host =
        home.xlings({"install", "fixture:fixture@3.0.0", "-y"}, {{"XLINGS_ACTIVE_SUBOS", "box"}});
    expect(eq(host.exit_code, 0)) << host.transcript();
    expect(eq(tk::read_file(sibling), "a vendor another package links here"));
}};
