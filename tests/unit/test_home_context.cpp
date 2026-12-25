// xlings.core.home (C5): which home, in which mode, at which layout.
import luban.testkit;
import std;
import xlings.core.home;
import xlings.core.home_identity;
import nlohmann.json;
import luban.platform;
import luban.subos.door;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace h = xlings::home;
namespace fs = std::filesystem;
namespace tk = luban::testkit;

namespace {
fs::path fresh_home(std::string_view name) {
    auto d = fs::temp_directory_path() / std::format("xlings-home-ctx-{}-{}", name,
        std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(d);
    return d;
}
}  // namespace

UTest HomeContext__DeclaredModeAndLayoutComeFromTheMarker{"HomeContext.DeclaredModeAndLayoutComeFromTheMarker", tag{"area:home"}, clause{"HOME-CONTEXT"}, clause{"HOME-MODE-DECLARED"}, [] {
    auto home = fresh_home("declared");
    tk::write_file(home / ".xlings-home",
                   R"({"schema":1,"id":"abc","mode":"system","layout":2,"future":{"k":1}})");
    auto ctx = h::describe(home, h::Source::Env);
    expect(eq(ctx.mode, h::Mode::System));
    expect(static_cast<bool>(ctx.modeDeclared));
    expect(eq(ctx.layout, 2));
    expect(eq(ctx.id, "abc"));
    expect(static_cast<bool>(ctx.writable()));
    fs::remove_all(home);
}};

UTest HomeContext__AMarkerWithoutAModeIsInferredAndSaysSo{"HomeContext.AMarkerWithoutAModeIsInferredAndSaysSo", tag{"area:home"}, clause{"HOME-CONTEXT"}, [] {
    auto home = fresh_home("inferred");
    tk::write_file(home / ".xlings-home", R"({"schema":1,"id":"abc"})");
    auto env = h::describe(home, h::Source::Env);
    expect(eq(env.mode, h::Mode::Custom));
    expect(!static_cast<bool>(env.modeDeclared));
    expect(eq(env.layout, 1));
    expect(eq(h::describe(home, h::Source::SelfContained).mode, h::Mode::Portable));
    fs::remove_all(home);
}};

UTest HomeContext__DeclareKeepsUnknownKeysAndOnlyRaisesTheLayout{"HomeContext.DeclareKeepsUnknownKeysAndOnlyRaisesTheLayout", tag{"area:home"}, clause{"HOME-KEEP-UNKNOWN-KEYS"}, clause{"HOME-MODE-DECLARED"}, [] {
    auto home = fresh_home("declare");
    tk::write_file(home / ".xlings-home", R"({"schema":1,"id":"abc","layout":5,"future":true})");
    expect(fatal(static_cast<bool>(h::declare(home, h::Mode::User, 2).has_value())));
    auto j = nlohmann::json::parse(tk::read_file(home / ".xlings-home"));
    expect(eq(j["mode"], "user"));
    expect(eq(j["layout"], 5));          // never lowered
    expect(eq(j["future"], true));       // kept
    expect(eq(j["id"], "abc"));
    fs::remove_all(home);
}};

UTest HomeContext__AHigherLayoutAllowsOnlyReadOnlyCommands{"HomeContext.AHigherLayoutAllowsOnlyReadOnlyCommands", tag{"area:home"}, clause{"HOME-LAYOUT-READONLY"}, [] {
    using v = std::vector<std::string_view>;
    auto ro = [](v a) { return h::is_read_only_command(a); };
    expect(static_cast<bool>(ro({"list"})));
    expect(static_cast<bool>(ro({"--agent", "list"}))) << "an option every command takes may stand before it";
    expect(static_cast<bool>(ro({"--ui-mode", "cli", "-q", "search", "x"})));
    expect(!static_cast<bool>(ro({"--agent", "install", "x"})));
    expect(static_cast<bool>(ro({"--version"})));
    expect(static_cast<bool>(ro({"subos", "list"})));
    expect(static_cast<bool>(ro({"subos", "status", "x"})));
    expect(static_cast<bool>(ro({"self", "doctor"})));
    expect(static_cast<bool>(ro({"interface", "network_endpoints", "--args", "{}"})));
    expect(static_cast<bool>(ro({"interface", "probe_url", "--args", "{}"})));
    expect(static_cast<bool>(ro({"interface", "system_status", "--args", "{}"})));
    expect(static_cast<bool>(ro({"interface", "payload_status", "--args", "{}"})));
    expect(!static_cast<bool>(ro({"interface", "install_packages", "--args", "{}"})));
    expect(!static_cast<bool>(ro({"self", "doctor", "--fix"})));
    expect(!static_cast<bool>(ro({"install", "gcc"})));
    expect(!static_cast<bool>(ro({"subos", "new", "x"})));
    expect(!static_cast<bool>(ro({"self", "update"})));

    h::HomeContext newer{ .layout = h::kLayout + 1 };
    expect(!static_cast<bool>(newer.writable()));
}};

UTest HomeContext__ACommandDeclaresTheModeAndLayoutOnce{"HomeContext.ACommandDeclaresTheModeAndLayoutOnce", tag{"area:home"}, tag{"medium"}, clause{"HOME-MODE-DECLARED"}, cap::xlings_bin, [] {
    // A home from before the marker: the first command adopts it (writes the
    // marker) and declares what it is. No network, no `self init`.
    auto home = tk::Home::isolated("home-ctx");
    fs::create_directories(home.dir() / "subos" / "default");
    auto r = home.xlings({"subos", "list"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    auto j = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings-home"));
    // Home::isolated is HOME=<root>, XLINGS_HOME=<root>/.xlings: a user's
    // default home, so "user" -- declared now, no longer inferred.
    expect(eq(j.value("mode", ""), "user"));
    expect(eq(j.value("layout", 0), h::kLayout));
}};

UTest HomeContext__ANewerLayoutIsReadNeverWritten{"HomeContext.ANewerLayoutIsReadNeverWritten", tag{"area:home"}, tag{"medium"}, clause{"HOME-LAYOUT-READONLY"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("home-newer");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "list"}).exit_code, 0)));
    auto marker = home.dir() / ".xlings-home";
    auto j = nlohmann::json::parse(tk::read_file(marker));
    j["layout"] = h::kLayout + 7;
    tk::write_file(marker, j.dump());

    auto write = home.xlings({"subos", "new", "box"});
    expect(eq(write.exit_code, 1)) << write.transcript();
    expect(ne(write.transcript().find("only reads it"), std::string::npos)) << write.transcript();
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos" / "box")));

    auto read = home.xlings({"subos", "list"});
    expect(eq(read.exit_code, 0)) << read.transcript();
    // and the marker was not lowered by anyone
    expect(eq(nlohmann::json::parse(tk::read_file(marker))["layout"], h::kLayout + 7));
}};

UTest WriterRules__AnUnparseableDocumentIsAnErrorNotAnEmptyOne{"WriterRules.AnUnparseableDocumentIsAnErrorNotAnEmptyOne", tag{"area:home"}, clause{"HOME-KEEP-UNKNOWN-KEYS"}, [] {
    auto home = fresh_home("writer");
    auto missing = h::read_json_for_update(home / "absent.json");
    expect(fatal(static_cast<bool>(missing.has_value())));
    expect(static_cast<bool>(missing->empty()));

    tk::write_file(home / "kept.json", R"({"known":1,"unknown":{"x":true}})");
    auto kept = h::read_json_for_update(home / "kept.json");
    expect(fatal(static_cast<bool>(kept.has_value())));
    expect(static_cast<bool>(kept->contains("unknown")));

    tk::write_file(home / "broken.json", R"({"workspace": )");
    expect(!static_cast<bool>(h::read_json_for_update(home / "broken.json").has_value()));
    tk::write_file(home / "array.json", "[1,2]");
    expect(!static_cast<bool>(h::read_json_for_update(home / "array.json").has_value()));
    fs::remove_all(home);
}};

UTest WriterRules__SubosNewDoesNotBlankAnUnparseableManifest{"WriterRules.SubosNewDoesNotBlankAnUnparseableManifest", tag{"area:home"}, tag{"medium"}, clause{"HOME-KEEP-UNKNOWN-KEYS"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("writer-subos");
    fs::create_directories(home.dir() / "subos" / "default");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto manifest = home.dir() / "subos" / "box" / ".xlings.json";
    const std::string broken = R"({"workspace": {"gcc": "16.1.0"}, )";
    tk::write_file(manifest, broken);

    // Adopting the existing directory again must not rebuild it from {}.
    auto r = home.xlings({"subos", "new", "box", "-y"});
    expect(ne(r.exit_code, 0)) << r.transcript();
    expect(eq(tk::read_file(manifest), broken));
}};

// ── Deployment S and M (design §4) ───────────────────────────────────
UTest Deployment__AUserCannotCreateOrMutateASystemLayerEvenWhenItsPathIsWritable{"Deployment.AUserCannotCreateOrMutateASystemLayerEvenWhenItsPathIsWritable", tag{"area:home"}, clause{"DEPLOY-M-SYSTEM"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    if (luban::subos::door::is_admin()) skip((std::ostringstream{} << "requires an unprivileged caller").str());
    auto home = tk::Home::isolated("system-root-authority");
    const auto layer = home.root() / "system-layer";
    const auto absent = home.xlings({"install", "--system", "-y", "xz"},
                                   {{"XLINGS_SYSTEM_LAYER", layer.string()}});
    expect(eq(absent.exit_code, 13)) << absent.transcript();
    expect(!static_cast<bool>(fs::exists(layer)));
    tk::write_file(layer / ".xlings-write-probe", "user-owned file");
    const auto existing = home.xlings({"install", "--system", "-y", "xz"},
                                     {{"XLINGS_SYSTEM_LAYER", layer.string()}});
    expect(eq(existing.exit_code, 13)) << existing.transcript();
    expect(eq(tk::read_file(layer / ".xlings-write-probe"), "user-owned file"));
    expect(!static_cast<bool>(fs::exists(layer / "bin")));
}};

UTest Deployment__AnEntryIsASystemPackagesOnlyWhereRootInstallsThem{"Deployment.AnEntryIsASystemPackagesOnlyWhereRootInstallsThem", tag{"area:home"}, clause{"HOME-SYSTEM-MODE"}, [] {
    auto home = tk::Home::isolated("entry");
    expect(!static_cast<bool>(xlings::home::describe_entry(home.dir() / "bin" / "xlings", home.dir()).system))
        << "the home's own entry";
    expect(!static_cast<bool>(xlings::home::describe_entry(home.root() / "work" / "xlings", home.dir()).system))
        << "a binary of the user's, outside the home";
    if constexpr (tk::is_linux) {
        // Root's, under /usr: what a system package installs. (A container
        // can map /usr to another owner; then the premise does not hold.)
        auto owner = tk::run({.argv = {"/usr/bin/stat", "-c", "%u", "/usr/bin/env"}});
        if (owner.exit_code == 0 && owner.out.starts_with("0\n"))
            expect(static_cast<bool>(xlings::home::describe_entry("/usr/bin/env", home.dir()).system));
    }
}};

UTest Deployment__TheSystemConfigIsADefaultTheHomeOverrides{"Deployment.TheSystemConfigIsADefaultTheHomeOverrides", tag{"area:home"}, tag{"medium"}, clause{"HOME-SYSTEM-MODE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("sysconfig");
    const auto sys = home.root() / "etc" / "config.json";
    tk::write_file(sys, R"({"lang":"zh","mirror":"CN"})");
    auto layer = home.root() / "layer";
    tk::write_file(layer / ".xlings-home", R"({"layout":2,"mode":"multi"})");
    const std::map<std::string, std::string> env{
        {"XLINGS_SYSTEM_CONFIG", sys.string()}, {"XLINGS_SYSTEM_LAYER", layer.string()},
        {"XLINGS_TEST_MIRROR", ""}, {"XLINGS_RELEASE_MIRROR", ""}};
    // Fix this fixture's home mirror independently of the lane's CN override.
    tk::write_file(home.dir() / ".xlings.json", R"({"mirror":"GLOBAL"})");
    auto r = home.xlings({"config"}, env);
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(ne(r.out.find("zh"), std::string::npos)) << "the system's language\n" << r.out;
    expect(eq(r.out.find("CN"), std::string::npos)) << "the home's mirror wins\n" << r.out;

    auto doctor = home.xlings({"self", "doctor"}, env);
    expect(ne(doctor.transcript().find("system config: " + sys.string()), std::string::npos))
        << doctor.transcript();
    expect(ne(doctor.transcript().find("system layer: " + fs::canonical(layer).string()), std::string::npos))
        << doctor.transcript();
}};

// #640 F14: the AUR package made its shared config world-writable (766).
UTest Deployment__ThePackageRecipesInstallNothingWorldWritable{"Deployment.ThePackageRecipesInstallNothingWorldWritable", tag{"area:home"}, clause{"F14"}, [] {
    const auto recipes = fs::current_path() / "config" / "aur";
    if (!fs::exists(recipes)) skip((std::ostringstream{} << "not run from the repository root").str());
    // chmod with an octal mode whose last digit grants others write (2, 3, 6, 7).
    const std::regex world_writable(R"(chmod\s+(-\w+\s+)*0?[0-7]?[0-7][0-7][2367]\b|chmod\s+(-\w+\s+)*[ao]?\+w|-m\s*0?[0-7]?[0-7][0-7][2367]\b)");
    for (const auto package : {"xlings-bin", "xlings"}) {
        const auto text = tk::read_file(recipes / package / "PKGBUILD");
        std::smatch m;
        expect(fatal(ne(text.find("package()"), std::string::npos))) << package;
        expect(!static_cast<bool>(std::regex_search(text, m, world_writable))) << package << ": " << m.str();
    }
}};

// SPEC-010 for xlings (2026-10-26): `--home` is this run's home, exactly as
// XLINGS_HOME; `self init --home` selects a home persistently through the raw
// home's home.json, followed one hop; a locator naming nothing usable is
// refused with the repair, never stepped over to another home.
UTest HomeContext__HomeIsSelectedForOneRunByFlagAndPersistentlyByLocator{"HomeContext.HomeIsSelectedForOneRunByFlagAndPersistentlyByLocator", tag{"area:home"}, clause{"HOME-SELECT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("home-select");
    const auto actual = home.root() / "actual-home";
    auto init = home.xlings({"self", "init", "--home", actual.string()}, {}, std::chrono::minutes(3));
    expect(fatal(eq(init.exit_code, 0))) << init.err;
    const auto locator = nlohmann::json::parse(tk::read_file(home.dir() / "home.json"));
    expect(eq(fs::path(locator.at("home").get<std::string>()), actual.lexically_normal()));
    expect(static_cast<bool>(xlings::home_identity::has_marker(actual)));

    auto config = home.xlings({"self", "config"});
    expect(ne(config.out.find(actual.string()), std::string::npos)) << config.out;
    // A different directory than the selection, on the flag: this run only.
    auto once = home.xlings({"--home", home.dir().string(), "self", "config"});
    expect(ne(once.out.find(actual.string()), std::string::npos))
        << "the flag names the raw home, whose locator still selects: " << once.out;

    auto nested = home.xlings({"self", "init", "--home", (home.dir() / "inner").string()});
    expect(eq(nested.exit_code, 2)) << nested.err;
    auto clash = home.xlings({"--home", actual.string(), "self", "init", "--home", home.dir().string()});
    expect(eq(clash.exit_code, 2)) << clash.err;

    tk::write_file(home.dir() / "home.json", R"({"home":"/nonexistent/xlings-home"})");
    auto broken = home.xlings({"self", "config"});
    expect(eq(broken.exit_code, 1));
    expect(ne(broken.err.find("self init --force --home"), std::string::npos)) << broken.err;
    auto repaired = home.xlings({"self", "init", "--force", "--home", actual.string()}, {}, std::chrono::minutes(3));
    expect(eq(repaired.exit_code, 0)) << repaired.err;
}};
