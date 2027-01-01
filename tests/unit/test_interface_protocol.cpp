// InterfaceProtocol — `xlings interface` v1 NDJSON wire format
// (see docs/plans/2026-04-25-interface-api-v1.md and
//  docs/plans/2026-04-26-interface-api-v1-eval.md)
//
// These end-to-end tests spawn the real xlings binary and validate the
// wire-format guarantees: protocol_version, capability registry, NDJSON
// envelope shape, error semantics, and capability lifecycles.
//
// Kept in its own translation unit so this test surface can be iterated
// on without recompiling the multi-thousand-line test_main.cpp.


import std;
import nlohmann.json;

import luban.testkit.sys;
import mcpplibs.os;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace os = mcpplibs::os;
namespace sys = luban::testkit::sys;
namespace cap = luban::testkit::cap;
namespace {

// Resolve once on first call and cache the absolute path. mcpp places binaries
// under target/<triple>/<fingerprint>/bin.
std::string find_xlings_binary_() {
    namespace fs = std::filesystem;
    static const std::string cached = []() -> std::string {
        const char* exe = os::is_windows ? "xlings.exe" : "xlings";
        auto absolute_or_original = [](const fs::path& path) -> std::string {
            std::error_code ec;
            auto abs = fs::absolute(path, ec);
            if (!ec) return abs.string();
            return path.string();
        };

        std::error_code ec;
        fs::path newest_mcpp_candidate;
        fs::file_time_type newest_mcpp_time {};
        if (fs::exists("target", ec)) {
            for (auto it = fs::recursive_directory_iterator("target", ec);
                 !ec && it != std::default_sentinel; it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                if (it->path().filename() != exe) continue;
                if (it->path().parent_path().filename() != "bin") continue;
                auto t = fs::last_write_time(it->path(), ec);
                if (ec) continue;
                if (newest_mcpp_candidate.empty() || t > newest_mcpp_time) {
                    newest_mcpp_candidate = it->path();
                    newest_mcpp_time = t;
                }
            }
        }
        if (!newest_mcpp_candidate.empty()) {
            return absolute_or_original(newest_mcpp_candidate);
        }

        return std::string{};
    }();
    return cached;
}

// Run `xlings <args...>` with an isolated XLINGS_HOME, capture stdout.
// Returns {stdout, exit_code}. Sets XLINGS_HOME via putenv (portable
// across cmd.exe / sh) and silences stderr via shell redirection.
//
// Windows portability hack: if any arg contains a `"` character (typical
// of JSON args like `{"name":"x"}`), we cannot reliably round-trip it
// through cmd.exe + the MSVC CRT command-line parser. Detect that case,
// rewrite the trailing `--args <JSON>` into `--args-file <tmpPath>`, and
// drop the JSON body into a temp file. xlings interface reads the file
// directly, sidestepping all shell quoting concerns.
std::pair<std::string, int> run_xlings_(
        std::vector<std::string> args,
        const std::string& xlings_home = "") {
    auto bin = find_xlings_binary_();
    if (bin.empty()) return std::pair<std::string, int>{"", -1};

    if (!xlings_home.empty()) {
        luban::testkit::set_env("XLINGS_HOME", xlings_home);
        // XLINGS_PROJECT_DIR is auto-set by xlings whenever it loads a
        // project config (config.cppm). It can leak in from the user's
        // shell (e.g., running xlings in the repo before the test) and
        // would override the `cd <neutral_cwd>` isolation below by
        // forcing the spawned binary to use the leaked project root.
        luban::testkit::unset_env("XLINGS_PROJECT_DIR");
        // Same leak, one level down: a shell inside a subos exports which
        // subos it is in, and the spawned binary obeys it over the test
        // home's own choice.
        luban::testkit::unset_env("XLINGS_ACTIVE_SUBOS");
    }

    if constexpr (os::is_windows) {
        // Reroute any --args <JSON-with-quotes> through --args-file <tmp>.
        std::filesystem::path args_tmp;
        for (std::size_t i = 0; i + 1 < args.size(); ++i) {
            if (args[i] == "--args" && args[i + 1].find('"') != std::string::npos) {
                args_tmp = std::filesystem::temp_directory_path() / ("xlings-iface-args-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
                std::ofstream(args_tmp) << args[i + 1];
                args[i] = "--args-file";
                args[i + 1] = args_tmp.string();
                break;
            }
        }
    }

    std::string cmd = "\"" + bin + "\"";
    for (auto& a : args) cmd += os::is_windows ? " \"" + a + "\"" : " '" + a + "'";

    // Run from a clean directory so the spawned xlings doesn't walk up
    // and pick up an unrelated project-scope `.xlings.json` (e.g. the
    // repo root's, which now ships its own `.xlings.json` for CI
    // self-host purposes). The system temp dir typically has no
    // ancestor `.xlings.json`, so project-scope detection cleanly
    // returns "no project". XLINGS_HOME (set above) still routes the
    // spawned binary to the sandbox global config.
    auto neutral_cwd = std::filesystem::temp_directory_path().string();
    cmd = (os::is_windows ? "cd /D \"" : "cd \"") + neutral_cwd + "\" && " + cmd;
    cmd += os::is_windows ? " 2>NUL" : " 2>/dev/null";

    // The system's command interpreter runs it (on Windows cmd.exe, whose quoting the binding
    // keeps); its output and its exit code.
    auto reply = sys::shell_output(cmd);
    return std::pair<std::string, int>{std::move(reply.out), reply.code};
}

std::vector<nlohmann::json> parse_ndjson_(const std::string& s) {
    std::vector<nlohmann::json> v;
    std::stringstream ss(s);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        auto j = nlohmann::json::parse(line, nullptr, false);
        if (!j.is_discarded()) v.push_back(std::move(j));
    }
    return v;
}

std::string make_sandbox_home_() {
    namespace fs = std::filesystem;
    auto root = fs::temp_directory_path() / ("xlings-iface-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    return root.string();
}

// The same, with an index of its own that holds no package: what a name that is not in it is answered with is asked
// here, and never the published index.
std::string make_home_with_an_index_() {
    namespace fs = std::filesystem;
    const fs::path home = make_sandbox_home_();
    fs::create_directories(home / "index" / "pkgs");
    std::ofstream(home / "index" / "xim-indexrepos.lua") << "xim_indexrepos = {}\n";
    const nlohmann::json repo{{"name", "xim"}, {"url", (home / "index").generic_string()}, {"source", "git"}};
    std::ofstream(home / ".xlings.json") << nlohmann::json{{"mirror", "GLOBAL"}, {"index_repos", nlohmann::json::array({repo})}}.dump(2);
    return home.string();
}

}  // namespace

// ─── Protocol skeleton ──────────────────────────────────────
UTest InterfaceProtocol__VersionFlagPrintsProtocolVersion{"InterfaceProtocol.VersionFlagPrintsProtocolVersion", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "--version"}, home);
    expect(fatal(eq(rc, 0))) << "xlings interface --version exit non-zero, out=" << out;
    auto j = nlohmann::json::parse(out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << "non-JSON output: " << out;
    expect(fatal(static_cast<bool>(j.contains("protocol_version"))));
    expect(eq(j["protocol_version"].get<std::string>(), "1.28"));
    // 1.21: the handshake in opencaps' words.
    expect(static_cast<bool>(j.contains("provides") && j["provides"].is_array()));
    expect(static_cast<bool>(j.contains("needs") && j["needs"].is_array()));
    // 1.11: a client that relies on the currency fields or the binding-state
    // summary checks for them here before it uses this xlings.
    expect(fatal(static_cast<bool>(j.contains("features"))));
    const auto& features = j["features"];
    // 1.12: a reader of index namespaces and of a system's plan, the same.
    // 1.13: diagnostics that read only. 1.14: a recipe's extensions and status
    // handed on; a domain's routed command answering in events; a template
    // used only because it is installed, said. 1.15: a user's view of a
    // system's store; the administrator needed and nobody to ask, E_NEEDS_ROOT.
    // 1.16: what a SubOS declares for its programs, resolved (subos_env).
    // 1.17: install_packages into a subos, where it lives (install_into_subos).
    // 1.18: a package's published versions as data (package_versions); a
    // private domain tried before a system is moved into it (domain_check).
    // 1.19: `self clean` keeps what the roots under `data/roots` hold (store_roots).
    // 1.20: refused nodes as outcomes, the packages' notices, a newer xlings
    // as an event, a payload of another machine refused (design 2026-11-27);
    // every diagnostic as its whole record (diagnostics, X2d).
    // 1.24: a project's SubOS made what its files declare, writing neither (install_declared); a home
    // made from a bundle (home_create_bundle).
    for (const char* feature : {"payload_currency", "binding_state", "reserved_namespaces", "subos_plan",
                                "network_diagnostics", "download_socket_budgets", "read_only_queries",
                                "package_extensions", "domain_relayed", "installed_only", "user_views", "needs_root", "subos_env", "install_into_subos",
                                "package_versions", "domain_check", "store_roots",
                                "step_outcomes", "hook_notices", "update_available", "machine_rule", "diagnostics",
                                "install_declared", "home_create_bundle"})
        expect(ne(std::ranges::find(features, nlohmann::json(feature)), features.end())) << feature;
    std::filesystem::remove_all(home);
}};

UTest InterfaceProtocol__ListEmitsAllCapabilitiesWithSchema{"InterfaceProtocol.ListEmitsAllCapabilitiesWithSchema", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "--list"}, home);
    expect(fatal(eq(rc, 0))) << "rc=" << rc << " out=" << out;
    auto j = nlohmann::json::parse(out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << "non-JSON: " << out;
    expect(fatal(static_cast<bool>(j.contains("protocol_version"))));
    expect(fatal(static_cast<bool>(j.contains("capabilities"))));
    expect(fatal(static_cast<bool>(j["capabilities"].is_array())));
    expect(ge(j["capabilities"].size(), 9u))
        << "expected at least 9 capabilities (search/install/remove/...)";
    for (auto& c : j["capabilities"]) {
        expect(static_cast<bool>(c.contains("name")));
        expect(static_cast<bool>(c.contains("description")));
        expect(static_cast<bool>(c.contains("inputSchema")));
        expect(static_cast<bool>(c.contains("destructive")));
    }
    std::filesystem::remove_all(home);
}};

UTest InterfaceProtocol__SystemStatusEmitsResultLine{"InterfaceProtocol.SystemStatusEmitsResultLine", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "system_status", "--args", "{}"}, home);
    expect(fatal(eq(rc, 0))) << out;
    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << "no NDJSON output";
    auto& last = events.back();
    expect(fatal(static_cast<bool>(last.contains("kind"))));
    expect(eq(last["kind"].get<std::string>(), "result"));
    expect(fatal(static_cast<bool>(last.contains("exitCode"))));
    expect(eq(last["exitCode"].get<int>(), 0));
    std::filesystem::remove_all(home);
}};

UTest InterfaceProtocol__DataEventWiredAsKindData{"InterfaceProtocol.DataEventWiredAsKindData", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "system_status", "--args", "{}"}, home);
    expect(fatal(eq(rc, 0))) << out;
    auto events = parse_ndjson_(out);
    bool found_data = false;
    for (auto& e : events) {
        if (e.contains("kind") && e["kind"].get<std::string>() == "data") {
            expect(fatal(static_cast<bool>(e.contains("dataKind"))));
            expect(fatal(static_cast<bool>(e.contains("payload"))));
            expect(!static_cast<bool>(e["dataKind"].get<std::string>().empty()));
            found_data = true;
            break;
        }
    }
    expect(static_cast<bool>(found_data)) << "no kind:\"data\" event in: " << out;
    std::filesystem::remove_all(home);
}};

UTest InterfaceProtocol__NoCapabilityArgEmitsResultExitOne{"InterfaceProtocol.NoCapabilityArgEmitsResultExitOne", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface"}, home);
    std::filesystem::remove_all(home);
    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    auto& last = events.back();
    expect(eq(last["kind"].get<std::string>(), "result"));
    expect(eq(last["exitCode"].get<int>(), 1));
}};

// ─── Error model (enum strings since 2026-04-26) ───────────
UTest InterfaceProtocol__UnknownCapabilityEmitsErrorThenResult{"InterfaceProtocol.UnknownCapabilityEmitsErrorThenResult", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "no_such_capability_xyz"}, home);
    std::filesystem::remove_all(home);
    auto events = parse_ndjson_(out);
    expect(fatal(ge(events.size(), 2u))) << "expected error + result lines, got: " << out;
    bool saw_error = false;
    for (auto& e : events) {
        if (e.contains("kind") && e["kind"].get<std::string>() == "error") {
            expect(fatal(static_cast<bool>(e["code"].is_string()))) << "code field must be enum string in: " << out;
            expect(eq(e["code"].get<std::string>(), "E_NOT_FOUND"));
            expect(!static_cast<bool>(e["recoverable"].get<bool>()));
            expect(static_cast<bool>(e.contains("hint"))) << "expected remediation hint";
            saw_error = true;
        }
    }
    expect(static_cast<bool>(saw_error));
    auto& last = events.back();
    expect(eq(last["kind"].get<std::string>(), "result"));
    expect(eq(last["exitCode"].get<int>(), 1));
}};

// ─── Capability surface coverage ────────────────────────────
UTest InterfaceProtocol__ListIncludesSubosEnvAndRepos{"InterfaceProtocol.ListIncludesSubosEnvAndRepos", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "--list"}, home);
    std::filesystem::remove_all(home);
    expect(fatal(eq(rc, 0))) << out;
    auto j = nlohmann::json::parse(out, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded())));
    std::set<std::string> names;
    for (auto& c : j["capabilities"]) names.insert(c["name"].get<std::string>());
    for (auto* expected : {"list_subos", "list_subos_shims", "create_subos",
                           "switch_subos", "remove_subos", "env",
                           "list_repos", "add_repo", "remove_repo"}) {
        expect(static_cast<bool>(names.count(expected) == 1))
            << "missing capability: " << expected;
    }
}};

UTest InterfaceProtocol__EnvCapabilityReturnsHomeAndPaths{"InterfaceProtocol.EnvCapabilityReturnsHomeAndPaths", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "env", "--args", "{}"}, home);
    auto events = parse_ndjson_(out);
    std::filesystem::remove_all(home);
    expect(fatal(eq(rc, 0))) << out;
    nlohmann::json data;
    for (auto& e : events) {
        if (e.value("kind", "") == "data" && e.value("dataKind", "") == "env") {
            data = e["payload"];
            break;
        }
    }
    expect(fatal(!static_cast<bool>(data.is_null()))) << "no kind:data dataKind:env event in: " << out;
    expect(eq(data["xlingsHome"].get<std::string>(), home));
    expect(static_cast<bool>(data.contains("activeSubos")));
    expect(static_cast<bool>(data.contains("binDir")));
    expect(static_cast<bool>(data.contains("subosDir")));
    expect(static_cast<bool>(data.contains("dataDir")));
    expect(eq(events.back().value("exitCode", -1), 0));
}};

// ─── SubOS lifecycle ────────────────────────────────────────
UTest InterfaceProtocol__ListSubosEmitsSubosListDataKind{"InterfaceProtocol.ListSubosEmitsSubosListDataKind", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "list_subos", "--args", "{}"}, home);
    auto events = parse_ndjson_(out);
    std::filesystem::remove_all(home);
    expect(fatal(eq(rc, 0))) << out;
    bool found = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "data" && e.value("dataKind", "") == "subos_list") {
            expect(fatal(static_cast<bool>(e["payload"].contains("entries"))));
            expect(static_cast<bool>(e["payload"]["entries"].is_array()));
            found = true;
        }
    }
    expect(static_cast<bool>(found)) << "no subos_list dataKind in: " << out;
}};

UTest InterfaceProtocol__SubosLifecycleCreateSwitchRemove{"InterfaceProtocol.SubosLifecycleCreateSwitchRemove", [] {
    auto home = make_sandbox_home_();

    // Fresh sandbox has no .xlings.json, so "default" doesn't exist as a
    // tracked entry. Create it first so we can switch back to it before
    // removing the test subos (subos::remove refuses to delete the active).
    {
        auto [out, rc] = run_xlings_(
            {"interface", "create_subos", "--args", R"({"name":"default"})"}, home);
        expect(eq(rc, 0)) << out;
    }

    {
        auto [out, rc] = run_xlings_(
            {"interface", "create_subos", "--args", R"({"name":"iface_test_subos"})"}, home);
        expect(eq(rc, 0)) << out;
    }
    expect(static_cast<bool>(std::filesystem::exists(
        std::filesystem::path(home) / "subos" / "iface_test_subos")));

    {
        auto [out, rc] = run_xlings_(
            {"interface", "switch_subos", "--args", R"({"name":"iface_test_subos"})"}, home);
        expect(eq(rc, 0)) << out;
    }

    // env reflects the switch
    {
        auto [out, rc] = run_xlings_({"interface", "env", "--args", "{}"}, home);
        auto events = parse_ndjson_(out);
        expect(eq(rc, 0));
        nlohmann::json data;
        for (auto& e : events)
            if (e.value("kind", "") == "data" && e.value("dataKind", "") == "env")
                data = e["payload"];
        expect(fatal(!static_cast<bool>(data.is_null())));
        expect(eq(data["activeSubos"].get<std::string>(), "iface_test_subos"));
    }

    // switch back to default before removing
    {
        auto [out, rc] = run_xlings_(
            {"interface", "switch_subos", "--args", R"({"name":"default"})"}, home);
        expect(eq(rc, 0)) << out;
    }

    // Without the user's confirmation nothing is deleted, and the agent is
    // told what WOULD be and how to confirm -- a SubOS home is user data.
    {
        auto [out, rc] = run_xlings_(
            {"interface", "remove_subos", "--args", R"({"name":"iface_test_subos"})"}, home);
        expect(eq(rc, 2)) << out;
        const auto events = parse_ndjson_(out);
        bool informed = false;
        for (const auto& e : events) {
            if (e.value("kind", "") != "error") continue;
            const auto hint = e.value("hint", std::string{});
            const auto message = e.value("message", std::string{});
            informed = hint.find("\"yes\": true") != std::string::npos
                    && hint.find("user") != std::string::npos
                    && message.find("nothing was removed") != std::string::npos;
        }
        expect(static_cast<bool>(informed)) << out;
    }
    expect(static_cast<bool>(std::filesystem::exists(
        std::filesystem::path(home) / "subos" / "iface_test_subos")));

    {
        auto [out, rc] = run_xlings_(
            {"interface", "remove_subos", "--args",
             R"({"name":"iface_test_subos","yes":true})"}, home);
        expect(eq(rc, 0)) << out;
    }
    expect(!static_cast<bool>(std::filesystem::exists(
        std::filesystem::path(home) / "subos" / "iface_test_subos")));

    std::filesystem::remove_all(home);
}};

UTest InterfaceProtocol__RemoveSubosRefusesDefault{"InterfaceProtocol.RemoveSubosRefusesDefault", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_(
        {"interface", "remove_subos", "--args", R"({"name":"default"})"}, home);
    auto events = parse_ndjson_(out);
    std::filesystem::remove_all(home);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(ne(events.back().value("exitCode", 0), 0))
        << "remove_subos default should fail with non-zero exit";
}};

UTest InterfaceProtocol__ListSubosShimsEmitsShimsArray{"InterfaceProtocol.ListSubosShimsEmitsShimsArray", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "list_subos_shims", "--args", "{}"}, home);
    auto events = parse_ndjson_(out);
    std::filesystem::remove_all(home);
    expect(fatal(eq(rc, 0))) << out;
    bool found = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "data" && e.value("dataKind", "") == "subos_shims") {
            expect(fatal(static_cast<bool>(e["payload"].contains("shims"))));
            expect(static_cast<bool>(e["payload"]["shims"].is_array()));
            expect(fatal(static_cast<bool>(e["payload"].contains("binDir"))));
            found = true;
        }
    }
    expect(static_cast<bool>(found)) << "no subos_shims dataKind in: " << out;
}};

// ─── dataKind rename (info_panel → system_info) ────────────
UTest InterfaceProtocol__SystemStatusEmitsSystemInfoDataKind{"InterfaceProtocol.SystemStatusEmitsSystemInfoDataKind", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "system_status", "--args", "{}"}, home);
    auto events = parse_ndjson_(out);
    std::filesystem::remove_all(home);
    expect(fatal(eq(rc, 0))) << out;
    bool found_new = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "data" && e.value("dataKind", "") == "system_info") {
            found_new = true;
        }
    }
    expect(static_cast<bool>(found_new))
        << "expected dataKind:\"system_info\" (renamed from info_panel) in: " << out;
}};

// ─── Repo lifecycle ─────────────────────────────────────────
UTest InterfaceProtocol__RepoListBaselineHasDefault{"InterfaceProtocol.RepoListBaselineHasDefault", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "list_repos", "--args", "{}"}, home);
    std::filesystem::remove_all(home);
    expect(eq(rc, 0)) << out;
    auto events = parse_ndjson_(out);
    bool found = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "data" && e.value("dataKind", "") == "repo_list") {
            expect(fatal(static_cast<bool>(e["payload"].contains("repos"))));
            expect(static_cast<bool>(e["payload"]["repos"].is_array()));
            found = true;
        }
    }
    expect(static_cast<bool>(found));
}};

UTest InterfaceProtocol__RepoAddListUpdateRemove{"InterfaceProtocol.RepoAddListUpdateRemove", [] {
    auto home = make_sandbox_home_();

    {
        auto [out, rc] = run_xlings_({"interface", "add_repo", "--args",
            R"({"name":"myns","url":"https://example.com/x.git"})"}, home);
        expect(eq(rc, 0)) << out;
    }

    {
        auto [out, rc] = run_xlings_({"interface", "list_repos", "--args", "{}"}, home);
        expect(eq(rc, 0)) << out;
        auto events = parse_ndjson_(out);
        bool saw_myns = false;
        for (auto& e : events) {
            if (e.value("kind", "") == "data" && e.value("dataKind", "") == "repo_list") {
                for (auto& r : e["payload"]["repos"]) {
                    std::string name  = r.value("name",  std::string{});
                    std::string url   = r.value("url",   std::string{});
                    std::string scope = r.value("scope", std::string{});
                    if (name == "myns") {
                        expect(eq(url, "https://example.com/x.git"));
                        expect(eq(scope, "global"));
                        saw_myns = true;
                    }
                }
            }
        }
        expect(static_cast<bool>(saw_myns)) << out;
    }

    // update URL by re-adding same name
    {
        auto [out, rc] = run_xlings_({"interface", "add_repo", "--args",
            R"({"name":"myns","url":"https://newurl.com/y.git"})"}, home);
        expect(eq(rc, 0)) << out;
    }
    {
        auto [out, _rc] = run_xlings_({"interface", "list_repos", "--args", "{}"}, home);
        auto events = parse_ndjson_(out);
        for (auto& e : events) {
            if (e.value("kind", "") == "data" && e.value("dataKind", "") == "repo_list") {
                for (auto& r : e["payload"]["repos"]) {
                    std::string name = r.value("name", std::string{});
                    std::string url  = r.value("url",  std::string{});
                    if (name == "myns") expect(eq(url, "https://newurl.com/y.git"));
                }
            }
        }
    }

    {
        auto [out, rc] = run_xlings_({"interface", "remove_repo", "--args",
            R"({"name":"myns"})"}, home);
        expect(eq(rc, 0)) << out;
    }

    std::filesystem::remove_all(home);
}};

UTest InterfaceProtocol__RemoveRepoNonexistentEmitsNotFound{"InterfaceProtocol.RemoveRepoNonexistentEmitsNotFound", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "remove_repo", "--args",
        R"({"name":"never_existed"})"}, home);
    std::filesystem::remove_all(home);
    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(ne(events.back().value("exitCode", 0), 0));
    bool saw_err = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "error") {
            std::string code = e.value("code", std::string{});
            expect(eq(code, "E_NOT_FOUND"));
            saw_err = true;
        }
    }
    expect(static_cast<bool>(saw_err));
}};

// ─── plan_install (dry-run) ────────────────────────────────
UTest InterfaceProtocol__PlanInstallMissingPackageEmitsStructuredError{"InterfaceProtocol.PlanInstallMissingPackageEmitsStructuredError", [] {
    auto home = make_home_with_an_index_();

    // #374: plan_install for a resolution that fails (catalog not loadable in
    // a fresh sandbox, or the explicit-namespace package genuinely absent)
    // must exit non-zero AND carry a structured error on the wire — never a
    // bare {"exitCode":1,"kind":"result"} with an empty stream. Both failure
    // paths map to E_NOT_FOUND. This is the core regression guarantee for the
    // multi-repo silent-exit bug (mcpp consumed the empty envelope as an
    // opaque failure).
    auto [out, _rc] = run_xlings_({"interface", "plan_install", "--args",
        R"({"targets":["xim:nonexistent_pkg_xyz"]})"}, home);
    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(eq(events.back().value("kind", ""), "result"));
    expect(ne(events.back().value("exitCode", 0), 0)) << out;

    bool saw_err = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "error") {
            expect(eq(e.value("code", std::string{}), "E_NOT_FOUND")) << out;
            saw_err = true;
        }
    }
    expect(static_cast<bool>(saw_err))
        << "non-zero plan_install exit produced no error event (issue #374): " << out;

    // A dry run installs nothing, so it reports no install_targets.
    for (auto& e : events) {
        expect(ne(e.value("dataKind", std::string{}), "install_targets")) << out;
    }

    std::filesystem::remove_all(home);
}};

// Protocol 1.1: every top-level install reports, per request, what it
// resolved to -- on the failure paths too, including one that stops before
// anything resolves. A client reads the entry for its request instead of
// inferring "nothing happened" from an event that never came.
UTest InterfaceProtocol__InstallPackagesReportsEveryRequestEvenWhenNothingResolves{"InterfaceProtocol.InstallPackagesReportsEveryRequestEvenWhenNothingResolves", [] {
    auto home = make_home_with_an_index_();
    auto [out, _rc] = run_xlings_({"interface", "install_packages", "--args",
        R"({"targets":["xim:nonexistent_pkg_xyz"],"yes":true})"}, home);
    std::filesystem::remove_all(home);

    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(ne(events.back().value("exitCode", 0), 0)) << out;

    int reports = 0;
    for (auto& e : events) {
        if (e.value("dataKind", std::string{}) != "install_targets") continue;
        ++reports;
        expect(fatal(static_cast<bool>(e["payload"].is_object()))) << out;
        const auto& targets = e["payload"]["targets"];
        expect(fatal(static_cast<bool>(targets.is_array()))) << out;
        expect(fatal(eq(targets.size(), 1u))) << out;
        const auto& t = targets[0];
        expect(eq(t.value("request", std::string{}), "xim:nonexistent_pkg_xyz"));
        expect(eq(t.value("status", std::string{}), "failed"));
        expect(eq(t.value("payload_dir", std::string{"?"}), ""));
        expect(eq(t.value("version", std::string{"?"}), ""));
        expect(static_cast<bool>(t.contains("revision") && t["revision"].is_number_integer()));
        expect(static_cast<bool>(t.contains("namespace") && t.contains("name")));
    }
    expect(eq(reports, 1)) << "exactly one install_targets per invocation: " << out;
}};

// #464: a params object that does not satisfy the capability's own declared
// `required` must not exit 0.
//
// The failure this pins is not "a bad request was accepted". It is that the
// bad request was INDISTINGUISHABLE from a good one: `plan_install` with the
// field misspelled answered `{"exitCode":0,"kind":"result"}` with no
// install_plan event -- byte-identical to the legitimate and common answer
// "this target needs nothing installed". A caller reading that as an empty
// plan is reading it correctly; there was nothing else to read.
UTest InterfaceProtocol__MissingRequiredFieldIsRefusedNotAnsweredEmpty{"InterfaceProtocol.MissingRequiredFieldIsRefusedNotAnsweredEmpty", [] {
    auto home = make_sandbox_home_();
    // The exact shape from the issue: `packages` where the schema says
    // `targets`.
    auto [out, rc] = run_xlings_({"interface", "plan_install", "--args",
                                  R"({"packages":["cpp"]})"}, home);
    std::filesystem::remove_all(home);

    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(eq(events.back().value("kind", ""), "result"));
    expect(ne(events.back().value("exitCode", 0), 0))
        << "a request missing a declared-required field exited 0: " << out;
    expect(ne(rc, 0)) << out;

    bool saw = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "error") {
            expect(eq(e.value("code", std::string{}), "E_INVALID_INPUT")) << out;
            // Naming the field is the whole point -- "invalid input" without
            // it sends the caller back to guess which key was wrong.
            expect(ne(e.value("message", std::string{}).find("targets"), std::string::npos)) << out;
            saw = true;
        }
    }
    expect(static_cast<bool>(saw)) << "no structured error for a missing required field: " << out;
}};

// Malformed params are refused for EVERY capability, not only the ones that
// declare `required`.
//
// A capability with no required field still reads optional ones, and params
// that did not parse silently become the defaults: `update_packages` updates
// the whole index instead of the package that was asked for, `list_packages`
// lists everything instead of filtering. The request did not happen and the
// answer looks like a legitimate one.
UTest InterfaceProtocol__MalformedParamsAreRefusedEvenWithoutRequired{"InterfaceProtocol.MalformedParamsAreRefusedEvenWithoutRequired", [] {
    auto home = make_sandbox_home_();
    for (const char* bad : {"{not json", "[1,2]", "\"a string\""}) {
        auto [out, rc] = run_xlings_({"interface", "list_subos", "--args", bad}, home);
        expect(ne(rc, 0)) << "list_subos accepted " << bad << ": " << out;
        auto events = parse_ndjson_(out);
        expect(fatal(!static_cast<bool>(events.empty()))) << out;
        expect(ne(events.back().value("exitCode", 0), 0)) << out;
        bool saw = false;
        for (auto& e : events) {
            if (e.value("kind", "") == "error") {
                expect(eq(e.value("code", std::string{}), "E_INVALID_INPUT")) << out;
                saw = true;
            }
        }
        expect(static_cast<bool>(saw)) << "no structured error for malformed params: " << out;
    }
    std::filesystem::remove_all(home);
}};

// An explicitly empty `--args` means what its absence means. A client writing
// `--args ""` is saying "no parameters", and the default when the flag is
// absent is already `{}` -- refusing one spelling and accepting the other
// would be a compatibility break for nothing.
UTest InterfaceProtocol__ExplicitlyEmptyArgsMeansNoParameters{"InterfaceProtocol.ExplicitlyEmptyArgsMeansNoParameters", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "list_subos", "--args", ""}, home);
    std::filesystem::remove_all(home);
    expect(eq(rc, 0)) << out;
    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(eq(events.back().value("exitCode", -1), 0)) << out;
}};

// Unknown fields stay accepted: this is `required` plus the top-level type,
// not full JSON Schema validation. Tightening beyond the published contract
// is a separate decision with its own blast radius.
UTest InterfaceProtocol__UnknownFieldsAreStillAccepted{"InterfaceProtocol.UnknownFieldsAreStillAccepted", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "list_subos", "--args",
                                  R"({"nosuchfield":1})"}, home);
    std::filesystem::remove_all(home);
    expect(eq(rc, 0)) << out;
}};

// The same gate, from the other side: a capability that declares no `required`
// must still answer a well-formed request. The validation is the published
// schema, not a new policy.
UTest InterfaceProtocol__CapabilityWithoutRequiredStillAcceptsEmptyParams{"InterfaceProtocol.CapabilityWithoutRequiredStillAcceptsEmptyParams", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "list_subos", "--args", "{}"}, home);
    std::filesystem::remove_all(home);
    expect(eq(rc, 0)) << out;
    auto events = parse_ndjson_(out);
    expect(fatal(!static_cast<bool>(events.empty()))) << out;
    expect(eq(events.back().value("exitCode", -1), 0)) << out;
}};

// Every capability that PUBLISHES a `required` list must enforce it. Asserting
// the property rather than a list of capability names: a capability added
// tomorrow is covered without anyone remembering to extend this test, which is
// exactly how the original gap survived across 12 capabilities.
UTest InterfaceProtocol__EveryDeclaredRequiredIsEnforced{"InterfaceProtocol.EveryDeclaredRequiredIsEnforced", [] {
    auto home = make_sandbox_home_();
    auto [listOut, listRc] = run_xlings_({"interface", "--list"}, home);
    expect(fatal(eq(listRc, 0))) << listOut;
    auto j = nlohmann::json::parse(listOut, nullptr, false);
    expect(fatal(!static_cast<bool>(j.is_discarded()))) << listOut;

    int checked = 0;
    for (auto& c : j["capabilities"]) {
        auto schema = c["inputSchema"];
        if (!schema.is_object()) continue;
        auto req = schema.find("required");
        if (req == schema.end() || !req->is_array() || req->empty()) continue;
        // Destructive capabilities are refused with empty params just the same;
        // nothing is executed, because validation happens before dispatch.
        auto name = c["name"].get<std::string>();
        auto [out, rc] = run_xlings_({"interface", name, "--args", "{}"}, home);
        expect(ne(rc, 0)) << name << " accepted {} despite declaring required: " << out;
        auto events = parse_ndjson_(out);
        expect(fatal(!static_cast<bool>(events.empty()))) << name << ": " << out;
        expect(ne(events.back().value("exitCode", 0), 0)) << name << ": " << out;
        ++checked;
    }
    std::filesystem::remove_all(home);
    // A zero here would mean the loop proved nothing -- the shape of
    // "not measured is never agreement".
    expect(gt(checked, 0)) << "no capability declared `required`; test is vacuous";
}};

UTest InterfaceProtocol__PlanInstallShowsUpInCapabilityList{"InterfaceProtocol.PlanInstallShowsUpInCapabilityList", [] {
    auto home = make_sandbox_home_();
    auto [out, rc] = run_xlings_({"interface", "--list"}, home);
    std::filesystem::remove_all(home);
    expect(fatal(eq(rc, 0))) << out;
    auto j = nlohmann::json::parse(out, nullptr, false);
    bool found_plan = false;
    for (auto& c : j["capabilities"]) {
        if (c["name"].get<std::string>() == "plan_install") {
            expect(!static_cast<bool>(c["destructive"].get<bool>()))
                << "plan_install must be non-destructive (read-only preflight)";
            found_plan = true;
        }
    }
    expect(static_cast<bool>(found_plan)) << "plan_install missing from --list";
}};

UTest InterfaceProtocol__AddRepoInvalidEmitsInvalidInput{"InterfaceProtocol.AddRepoInvalidEmitsInvalidInput", [] {
    auto home = make_sandbox_home_();
    auto [out, _rc] = run_xlings_({"interface", "add_repo", "--args",
        R"({"name":"x","url":""})"}, home);
    std::filesystem::remove_all(home);
    auto events = parse_ndjson_(out);
    bool saw_err = false;
    for (auto& e : events) {
        if (e.value("kind", "") == "error") {
            std::string code = e.value("code", std::string{});
            expect(eq(code, "E_INVALID_INPUT"));
            saw_err = true;
        }
    }
    expect(static_cast<bool>(saw_err)) << out;
}};
