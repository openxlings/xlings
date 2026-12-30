import luban.testkit;
import xlings.test.support.presenter;
import std;
import mcpplibs.os;
import luban.platform;
import nlohmann.json;
import xlings.core.config;
import xlings.core.subos.root;
import xlings.core.subos.store_closure;
import luban.subos.root_view;
import luban.subos.rootfs;
import luban.subos.roles;
import luban.subos.session;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.broker;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace p = luban::platform;
namespace session = luban::subos::session;
namespace closure = xlings::subos_root::store_closure;
namespace view = luban::subos::root_view;

namespace {
// The view of a scope: its plan, carried out.
std::expected<std::shared_ptr<view::View>, std::string> prepare_(const xlings::subos_root::store_closure::Inputs& inputs) {
    auto plan = xlings::subos_root::store_closure::view_plan(inputs);
    if (!plan) return std::unexpected(plan.error());
    return view::prepare(*plan);
}
// A running view brought to its scope's next plan.
std::expected<void, std::string> refresh_(view::View& current, std::span<const int, 3> target) {
    auto inputs = xlings::subos_root::store_closure::inputs_of(current.owner());
    if (!inputs) return std::unexpected(inputs.error());
    auto plan = xlings::subos_root::store_closure::view_plan(*inputs);
    if (!plan) return std::unexpected(plan.error());
    return current.refresh(target, *plan);
}
}  // namespace
namespace rf = luban::subos::rootfs;
using Json = nlohmann::json;

namespace {
constexpr auto roleVariable = "XLINGS_TEST_ROOT_VIEW_ROLE";

struct NamespaceProbe {
    NamespaceProbe() {
        const auto* role = std::getenv(roleVariable);
        if (!role || !*role)
            return;
        const auto value = std::string(role);
        p::unset_env_variable(roleVariable);
        if (value == "init") {
            const std::vector<std::string> arguments;
            std::_Exit(luban::subos::session::session_init(arguments));
        }
        if (value != "probe")
            std::_Exit(125);
        const fs::path home(std::getenv("XLINGS_HOME"));
        const auto visible = home / "data/xpkgs/fixture-x-old-visible/1.0.0/bin/old-visible";
        const auto hidden = home / "data/xpkgs/fixture-x-other-scope/9.0.0/private.txt";
        const auto added = home / "data/xpkgs/fixture-x-root-new/1.0.0/.xlings-resolution.json";
        std::ofstream write(visible, std::ios::app);
        const bool writable = write.good();
        write.close();
        const Json result{
            {"visible", fs::exists(visible)},
            {"visible_content", tk::read_file(visible)},
            {"hidden", fs::exists(hidden)},
            {"writable", writable},
            {"added", fs::exists(added)},
            {"projected", fs::exists(home / "subos/box/root/usr/bin/root-new")},
            {"root_pointer", fs::read_symlink(home / "subos/box/root").generic_string()}};
        tk::write_file("/run/root-view-result/result.json", result.dump());
        std::_Exit(0);
    }
} namespaceProbe;

std::string backend() {
    for (const auto& candidate :
         {std::string(std::getenv("XLINGS_TEST_BWRAP") ? std::getenv("XLINGS_TEST_BWRAP") : ""),
          std::string("/usr/lib/xlings/bwrap"), std::string("/usr/bin/bwrap"),
          std::string("/usr/local/bin/bwrap")}) {
        if (!candidate.empty() && fs::exists(candidate) &&
            tk::run({.argv = {candidate, "--ro-bind", "/", "/", "--", "/bin/true"}}).exit_code == 0)
            return candidate;
    }
    return {};
}

struct RunningView {
    tk::Home home = tk::Home::isolated("root-view-broker");
    std::shared_ptr<view::View> prepared;
    int generation{};
    // The session runs in this process, on a thread of its own: its root view's refresh is this
    // fixture's (supervise_here), not a view a detached supervisor takes over.
    std::jthread supervisor;
    ~RunningView() {
        (void)luban::subos::session::stop({home.dir()}, "box");
        if (supervisor.joinable())
            supervisor.join();
        if (prepared)
            prepared->close();
    }

    void setup() {
        const auto primary = home.root() / "empty-index";
        const auto fixture = home.root() / "fixture-index";
        tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        fs::create_directories(primary / "pkgs");
        tk::write_file(fixture / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        tk::write_file(fixture / "pkgs/r/root-new.lua", R"LUA(
            package = {
                spec = '1', name = 'root-new', type = 'script',
                archs = {'x86_64', 'aarch64'},
                xpm = {linux = {['1.0.0'] = {}}}
            }
            function xpkg_main() return true end
        )LUA");
        Json config{
            {"mirror", "GLOBAL"},
            {"xim", {{"index-repo", primary.string()}}},
            {"index_repos",
             Json::array({{{"name", std::string(xlings::Config::DEFAULT_INDEX_REPO_NAME)},
                           {"url", primary.string()},
                           {"source", "git"}},
                          {{"name", "fixture"}, {"url", fixture.string()}, {"source", "git"}}})}};
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        fs::create_directories(home.dir() / "bin");
        tk::place_entry(home.dir() / "bin/xlings");
        const auto initialized = home.xlings({"self", "init"});
        if (initialized.exit_code != 0)
            throw std::runtime_error(initialized.transcript());
        const auto payload = home.dir() / "data/xpkgs/fixture-x-old-visible/1.0.0";
        tk::write_file(payload / "bin/old-visible", "old visible sentinel");
        tk::write_file(payload / ".xlings-resolution.json",
                       R"({"package":"fixture:old-visible@1.0.0","deps":[]})");
        tk::write_file(home.dir() / "data/xpkgs/fixture-x-other-scope/9.0.0/private.txt",
                       "other scope must stay hidden");
        config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
        config["versions"] = {
            {"old-visible",
             {{"type", "program"},
              {"versions", {{"fixture:1.0.0", {{"path", (payload / "bin").string()}}}}}}}};
        tk::write_file(home.dir() / ".xlings.json", config.dump());
        const auto scope = home.dir() / "subos/box";
        tk::write_file(scope / ".xlings.json",
                       Json{{"workspace",
                             {{"old-visible",
                               {{"active", "fixture:1.0.0"}, {"installed", {"fixture:1.0.0"}}}}}}}
                           .dump());
        const auto declared =
            xlings::subos_root::declare_kind(home.dir(), "box", luban::subos::roles::Kind::Rootfs);
        if (!declared)
            throw std::runtime_error(declared.error());
        // Presented by its owner: the tests' presenter.
        const auto ownerFile = home.dir() / "config/subos/box/instance.json";
        auto owner = Json::parse(tk::read_file(ownerFile));
        owner["presenter"] = "luban";
        tk::write_file(ownerFile, owner.dump());
        xlings::test::place_presenter(home.dir());
        rf::Inputs initial;
        initial.payloads = {payload};
        initial.programs = {{"old-visible", payload / "bin/old-visible"}};
        const auto committed = rf::commit(scope, rf::plan(initial), "initial fixture");
        if (!committed)
            throw std::runtime_error(committed.error());
        generation = *committed;
        const auto laid = rf::lay_out(scope / "rootfs", rf::usr_of(scope), home.dir());
        if (!laid)
            throw std::runtime_error(laid.error());
        auto inputs = closure::read_scope(home.dir(), "box", scope / "rootfs");
        if (!inputs)
            throw std::runtime_error(inputs.error());
        auto result = prepare_(*inputs);
        if (!result)
            throw std::runtime_error(result.error());
        prepared = std::move(*result);
        fs::create_directories(home.root() / "results");
    }

    int start(const std::string& bwrap, bool failRefresh) {
        std::vector<std::string> argv{bwrap,  "--unshare-user", "--ro-bind",   "/",
                                      "/",    "--proc",         "/proc",       "--tmpfs",
                                      "/run", "--dir",          "/run/xlings", "--die-with-parent"};
        for (const auto& binding : prepared->bindings())
            argv.insert(argv.end(),
                        {"--ro-bind", binding.source.string(), binding.destination.string()});
        argv.insert(argv.end(),
                    {"--bind", (home.root() / "results").string(), "/run/root-view-result", "--bind",
                     luban::subos::HomeView{home.dir()}.broker_name("box").string(),
                     std::string(luban::subos::broker::kNameInside), "--",
                     p::get_executable_path().string()});
        auto environment = tk::inherited_env();
        environment[roleVariable] = "init";
        environment["XLINGS_HOME"] = home.dir().string();
        auto owner = tk::inherited_env();
        owner["XLINGS_HOME"] = home.dir().string();
        owner["XLINGS_ACTIVE_SUBOS"] = "box";
        owner["XLINGS_NON_INTERACTIVE"] = "1";
        owner.erase("XLINGS_SUBOS_MODE");
        owner.erase("XLINGS_PROJECT_DIR");
        luban::subos::session::Launch launch{
                .instance = "box",
                .argv = std::move(argv),
                .env = environment,
                .backend = "bwrap",
                .digest = "root-view-fixture",
                .exec_env = {{roleVariable, "probe"}, {"XLINGS_HOME", home.dir().string()}},
                .default_cwd = "/",
                .ttl = 30,
                .detached = true,
                .broker_policy = luban::subos::policy::preset(luban::subos::policy::Preset::Dev),
                .broker_exe = {tk::xlings_binary().string()},
                .broker_env = std::move(owner),
                .refresh_root =
                    [current = prepared, failRefresh](std::span<const int, 3> target) {
                        if (failRefresh) {
                            const std::array<int, 3> broken{-1, target[1], target[2]};
                            return refresh_(*current, broken);
                        }
                        return refresh_(*current, target);
                    },
                .finalize_root = [current = prepared] { current->close(); }};
        auto started = std::make_shared<std::promise<bool>>();
        auto said = started->get_future();
        supervisor = std::jthread([this, started, launch = std::move(launch)]() mutable {
            auto once = std::make_shared<std::once_flag>();
            const int rc = luban::subos::session::supervise_here({home.dir()}, std::move(launch), [started, once](bool ok) {
                std::call_once(*once, [&] { started->set_value(ok); });
            });
            std::call_once(*once, [&] { started->set_value(false); });
            (void)rc;
        });
        if (said.wait_for(std::chrono::seconds(15)) != std::future_status::ready || !said.get())
            return 125;
        return 0;
    }

    Json command(const std::vector<std::string>& arguments) {
        namespace ch = mcpplibs::os::channel;
        auto peer = ch::endpoint::connect(luban::subos::HomeView{home.dir()}.broker_name("box").parent_path(), "broker");
        if (!peer)
            throw std::runtime_error("fixture broker unavailable");
        auto input = p::stream_of_descriptor(p::open_null());
        auto output = p::stream_of_descriptor(p::open_for_append(home.root() / "broker.log"));
        const ch::stream* stdio[] = {&input, &output, &output};
        const Json request{{"op", "run"}, {"argv", arguments}};
        if (!peer->send(request.dump(), {}, stdio))
            throw std::runtime_error("cannot send fixture install");
        input.close();
        output.close();
        for (;;) {
            auto packet = peer->receive();
            if (!packet)
                throw std::runtime_error("fixture broker closed before reply");
            auto reply = Json::parse(packet->bytes);
            if (reply.contains("started"))
                continue;
            return reply;
        }
    }
    Json install() {
        return command({"install", "fixture:root-new@1.0.0"});
    }
};
} // namespace

E2E RootStoreClosureIsolation__BrokerSuccessPublishesNewPayloadAndProjectionBeforeReply{"RootStoreClosureIsolation.BrokerSuccessPublishesNewPayloadAndProjectionBeforeReply", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-STORE-CLOSURE"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ROOT-STORE-CLOSURE"}, [] {
    if constexpr (!tk::is_linux)
        skip((std::ostringstream{} << "Linux mount namespaces").str());
    if (const auto why = tk::probe("bwrap"))
        skip((std::ostringstream{} << *why).str());
    const auto bwrap = backend();
    expect(fatal(!static_cast<bool>(bwrap.empty())));
    RunningView running;
    expect(fatal(nothrow([&] { running.setup(); })));
    expect(fatal(eq(running.start(bwrap, false), 0)))
        << tk::read_file(running.home.dir() / "logs/subos/box/session.log")
        << tk::read_file(running.home.dir() / "logs/subos/box/events.ndjson");
    const auto visible = running.home.dir() / "data/xpkgs/fixture-x-old-visible/1.0.0";
    fs::rename(visible, running.home.root() / "parked-old-payload");
    tk::write_file(visible / "bin/old-visible", "replacement at the same payload path");
    tk::write_file(visible / ".xlings-resolution.json",
                   R"({"package":"fixture:old-visible@1.0.0","deps":[]})");
    const auto reply = running.install();
    expect(fatal(eq(reply.value("exit", -1), 0)))
        << reply << tk::read_file(running.home.root() / "broker.log");
    const auto inspected = luban::subos::session::join({running.home.dir()}, "box",
                                         {.argv = {p::get_executable_path().string()}, .cwd = "/"});
    expect(fatal(eq(inspected.exit_code, 0))) << inspected.error;
    const auto result = Json::parse(tk::read_file(running.home.root() / "results/result.json"));
    expect(static_cast<bool>(result["visible"].get<bool>()));
    expect(eq(result["visible_content"].get<std::string>(), "replacement at the same payload path"));
    expect(!static_cast<bool>(result["hidden"].get<bool>()));
    expect(!static_cast<bool>(result["writable"].get<bool>()));
    expect(static_cast<bool>(result["added"].get<bool>()));
    expect(static_cast<bool>(result["projected"].get<bool>()));
    expect(ne(result["root_pointer"].get<std::string>(), "root.gen/" + std::to_string(running.generation)));
    expect(eq(tk::read_file(running.home.dir() / "data/xpkgs/fixture-x-other-scope/9.0.0/private.txt"), "other scope must stay hidden"));
    const auto removed = running.command({"remove", "old-visible@fixture:1.0.0", "-y", "--force"});
    expect(fatal(eq(removed.value("exit", -1), 0)))
        << removed << tk::read_file(running.home.root() / "broker.log");
    const auto afterRemoval = luban::subos::session::join(
        {running.home.dir()}, "box", {.argv = {p::get_executable_path().string()}, .cwd = "/"});
    expect(fatal(eq(afterRemoval.exit_code, 0))) << afterRemoval.error;
    const auto retired = Json::parse(tk::read_file(running.home.root() / "results/result.json"));
    expect(!static_cast<bool>(retired["visible"].get<bool>()))
        << "withdrawing a replacement must not reveal its previous mount";
    expect(!static_cast<bool>(retired["hidden"].get<bool>()));
    expect(static_cast<bool>(retired["added"].get<bool>()));
    expect(eq(tk::read_file(running.home.root() / "parked-old-payload/bin/old-visible"), "old visible sentinel"));
}};

E2E RootStoreClosureIsolation__FailedNamespaceRefreshReturns125AndEndsTheSession{"RootStoreClosureIsolation.FailedNamespaceRefreshReturns125AndEndsTheSession", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-STORE-CLOSURE"}, clause{"ROOT-REFRESH-FAIL"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, cap::xlings_bin, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ROOT-STORE-CLOSURE"}, clause{"isolation:ROOT-REFRESH-FAIL"}, [] {
    if constexpr (!tk::is_linux)
        skip((std::ostringstream{} << "Linux mount namespaces").str());
    if (const auto why = tk::probe("bwrap"))
        skip((std::ostringstream{} << *why).str());
    RunningView running;
    expect(fatal(nothrow([&] { running.setup(); })));
    expect(fatal(eq(running.start(backend(), true), 0)))
        << tk::read_file(running.home.dir() / "logs/subos/box/session.log")
        << tk::read_file(running.home.dir() / "logs/subos/box/events.ndjson");
    const auto reply = running.install();
    expect(eq(reply.value("exit", -1), 125)) << reply;
    expect(!static_cast<bool>(reply.value("error", "").empty()));
    for (int attempt = 0; attempt < 100 && luban::subos::session::find({running.home.dir()}, "box"); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    expect(!static_cast<bool>(luban::subos::session::find({running.home.dir()}, "box")));
    expect(!static_cast<bool>(fs::exists(running.home.dir() / "run/subos/box/session.json")));
    expect(ne(tk::read_file(running.home.dir() / "logs/subos/box/events.ndjson")
                  .find("root-refresh-failed"), std::string::npos));
}};
