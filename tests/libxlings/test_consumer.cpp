// libxlings as a program other than the xlings binary uses it: only the public modules are
// imported (tools/lint_public_api.sh), nothing is printed, every answer is a value or a problem.
// This directory is a program of its own: a process holds one home, and the flow below opens one.
import std;
import mcpplibs.mtest;
import luban.testkit;
import libxlings;
import nlohmann.json;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

namespace {

void write_pkg(const fs::path& repo, std::string_view name, std::vector<std::string> versions, std::string_view ns = {}) {
    const auto space = ns.empty() ? std::string{} : std::format("namespace = '{}', ", ns);
    std::string keys;
    for (const auto& v : versions) keys += std::format("['{}'] = {{}}, ", v);
    tk::write_file(repo / "pkgs" / name.substr(0, 1) / std::format("{}.lua", name),
                   std::format(R"LUA(
        package = {{
            spec = '1', {2}name = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
            description = 'a package of the consumer test', programs = {{'{0}'}}, status = 'stable',
            xpm = {{linux = {{{1}}}, macosx = {{{1}}}, windows = {{{1}}}}}
        }}
        import('xim.libxpkg.pkginfo')
        import('xim.libxpkg.xvm')
        function install()
            local dir = pkginfo.install_dir()
            os.mkdir(path.join(dir, 'bin'))
            io.writefile(path.join(dir, 'bin', '{0}'), '#!/bin/sh\necho {0}\n')
            return true
        end
        function config()
            xvm.add('{0}', {{bindir = path.join(pkginfo.install_dir(), 'bin')}})
            return true
        end
        function uninstall()
            xvm.remove('{0}')
            return true
        end
    )LUA", name, keys, space));
}

// A package whose install hook reads a variable of its call (os.getenv) and runs a command that
// writes what it received: the two readers Call::variables reaches.
void write_env_pkg(const fs::path& repo) {
    tk::write_file(repo / "pkgs" / "e" / "envprobe.lua", R"LUA(
        package = {
            spec = '1', name = 'envprobe', type = 'package', archs = {'x86_64', 'aarch64'},
            description = 'reads the variables of its call', status = 'stable',
            xpm = {linux = {['1.0.0'] = {}}, macosx = {['1.0.0'] = {}}, windows = {['1.0.0'] = {}}}
        }
        import('xim.libxpkg.pkginfo')
        function install()
            local dir = pkginfo.install_dir()
            os.mkdir(dir)
            io.writefile(path.join(dir, 'getenv.txt'), tostring(os.getenv('XLINGS_CONSUMER_STATED')))
            local child = path.join(dir, 'child.txt')
            if os.host() == 'windows' then
                os.exec('cmd /d /c "echo %XLINGS_CONSUMER_STATED%>' .. child .. '"')
            else
                os.exec('echo "$XLINGS_CONSUMER_STATED" > \'' .. child .. '\'')
            end
            return true
        end
    )LUA");
}

fs::path seeded_home(std::string_view name, tk::Home& home) {
    const auto repo = home.root() / "index";
    tk::write_file(repo / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    write_pkg(repo, "demo", {"1.0.0", "2.0.0"});
    write_pkg(repo, "kept", {"1.0.0"});
    write_pkg(repo, "declared", {"1.0.0"});
    write_pkg(repo, "enclosed", {"1.0.0"});
    write_pkg(repo, "shared", {"1.0.0"}, "common");
    write_env_pkg(repo);
    // A package whose install hook runs a program of its own.
    tk::write_file(repo / "pkgs" / "s" / "selfrun.lua", R"LUA(
        package = {
            spec = '1', name = 'selfrun', type = 'package', archs = {'x86_64', 'aarch64'},
            description = 'its install runs its own program', status = 'stable',
            xpm = {linux = {['1.0.0'] = {}}, macosx = {['1.0.0'] = {}}, windows = {['1.0.0'] = {}}}
        }
        import('xim.libxpkg.pkginfo')
        function install()
            local bin = path.join(pkginfo.install_dir(), 'bin')
            os.mkdir(bin)
            io.writefile(path.join(bin, 'selfrun'), '#!/bin/sh\nexit 0\n')
            os.exec(path.join(bin, 'selfrun') .. ' --check')
            return true
        end
    )LUA");
    const auto primary = home.root() / "empty-primary-index";
    fs::create_directories(primary / "pkgs");
    tk::write_file(primary / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(home.dir() / ".xlings.json",
                   nlohmann::json{{"mirror", "GLOBAL"},
                                  {"xim", {{"index-repo", primary.generic_string()}}},
                                  {"index_repos",
                                   nlohmann::json::array({{{"name", "xim"}, {"url", primary.generic_string()}, {"source", "git"}},
                                                          {{"name", "fixture"}, {"url", repo.generic_string()}, {"source", "git"}}})}}
                       .dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings"));
    expect(eq(home.xlings({"self", "init"}).exit_code, 0));
    (void)name;
    return home.dir();
}

fs::path environment_config_(const fs::path& home, const std::string& environment) {
    return home / "subos" / environment / ".xlings.json";
}

}  // namespace

UTest Libxlings__ContractIsStated{"Libxlings.ContractIsStated", tag{"area:libxlings"}, clause{"LIBXLINGS-CONTRACT"}, [] {
    static_assert(libxlings::api_level >= 1);
    static_assert(libxlings::has_feature("install_plan"));
    static_assert(libxlings::has_feature("network_trust"));
    static_assert(libxlings::has_feature("network_check"));
    static_assert(libxlings::has_feature("store_collect"));
    static_assert(libxlings::has_feature("store_upstreams"));
    static_assert(libxlings::has_feature("store_bundle"));
    static_assert(libxlings::has_feature("environment_info"));
    static_assert(libxlings::has_feature("runtime_pin"));
    static_assert(libxlings::has_feature("scope_project"));
    static_assert(libxlings::has_feature("index_repos"));
    static_assert(libxlings::has_feature("home_status"));
    static_assert(libxlings::has_feature("call_variables"));
    static_assert(libxlings::has_feature("install_keep_selection"));
    static_assert(libxlings::has_feature("install_declared"));
    static_assert(libxlings::has_feature("home_create_bundle"));
    static_assert(libxlings::has_feature("store_fetch"));
    static_assert(!libxlings::has_feature("no_such_feature"));
    expect(!libxlings::release().empty());

    // One grammar for a reference, written back as it was read.
    for (const auto* text : {"demo", "demo@1.2.3", "ns:demo", "ns:demo@1.2.3"}) {
        auto ref = libxlings::parse_package_ref(text);
        expect(fatal(static_cast<bool>(ref))) << text;
        expect(eq(ref->text(), std::string(text)));
    }
    auto ref = libxlings::parse_package_ref("xim:gcc@16.1.0");
    expect(fatal(static_cast<bool>(ref)));
    expect(eq(ref->ns, std::string("xim"))) << ref->ns;
    expect(eq(ref->name, std::string("gcc")));
    expect(eq(ref->version, std::string("16.1.0")));
    for (const auto* bad : {"", "@1.0", "ns:", ":name", "a:b:c"}) {
        auto none = libxlings::parse_package_ref(bad);
        expect(!static_cast<bool>(none)) << bad;
        if (!none) expect(eq(none.error().code, std::string("libxlings.invalid_ref"))) << bad;
    }

    // The store's layout, both ways.
    const libxlings::PackageRef gcc{.ns = "xim", .name = "gcc", .version = "16.1.0"};
    expect(eq(libxlings::layout::store_name(gcc), std::string("xim-x-gcc")));
    const auto dir = libxlings::layout::payload_dir("/h/data/xpkgs", gcc);
    expect(eq(dir.generic_string(), std::string("/h/data/xpkgs/xim-x-gcc/16.1.0")));
    for (const auto* inside : {"/h/data/xpkgs/xim-x-gcc/16.1.0", "/h/data/xpkgs/xim-x-gcc/16.1.0/bin/g++",
                               "C:\\h\\data\\xpkgs\\xim-x-gcc\\16.1.0\\bin"}) {
        const auto owner = libxlings::layout::payload_of(inside);
        expect(fatal(owner.has_value())) << inside;
        expect(eq(*owner == gcc, true)) << inside;
    }
    const auto bare = libxlings::layout::payload_of("/h/data/xpkgs/musl/1.2.5");
    expect(fatal(bare.has_value()));
    expect(eq(bare->ns, std::string{}));
    expect(!libxlings::layout::payload_of("/h/data/elsewhere/xim-x-gcc/16.1.0").has_value());
}};

UTest Libxlings__EntriesListWhatAStoreHolds{"Libxlings.EntriesListWhatAStoreHolds", tag{"area:libxlings"}, clause{"LIBXLINGS-CONTRACT"}, [] {
    auto home = tk::Home::isolated("libxlings-entries");
    const auto store = home.root() / "a-store";
    tk::write_file(store / "xim-x-gcc" / "16.1.0" / "bin" / "g++", "x");
    tk::write_file(store / "xim-x-gcc" / "15.2.0" / "bin" / "g++", "x");
    tk::write_file(store / "musl" / "1.2.5" / "lib" / "libc.a", "x");
    fs::create_directories(store / "xim-x-empty" / "1.0.0");
    auto entries = libxlings::layout::entries(store);
    expect(fatal(static_cast<bool>(entries)));
    expect(eq(entries->size(), std::size_t{3})) << "an empty payload directory is not a payload";
    expect(eq(libxlings::layout::entries(store / "absent")->size(), std::size_t{0}));
}};

UTest Libxlings__AHomeIsOpenedOnlyWhereOneIs{"Libxlings.AHomeIsOpenedOnlyWhereOneIs", tag{"area:libxlings"}, clause{"LIBXLINGS-HOME"}, [] {
    auto home = tk::Home::isolated("libxlings-nohome");
    const auto empty = home.root() / "nothing-here";
    fs::create_directories(empty);
    for (const auto& path : {empty, home.root() / "does-not-exist"}) {
        auto opened = libxlings::Home::open(path);
        expect(fatal(!static_cast<bool>(opened))) << path.string();
        expect(eq(opened.error().code, std::string("libxlings.no_home")));
        expect(fatal(!opened.error().actions.empty()));
        expect(ne(opened.error().actions.front().command.find("xlings self init --home"), std::string::npos));
    }
}};

UTest Libxlings__TheWorkerAndTheDoorAreValues{"Libxlings.TheWorkerAndTheDoorAreValues", tag{"area:libxlings"}, clause{"LIBXLINGS-WORKER"}, [] {
    static_assert(libxlings::has_feature("worker"));
    static_assert(libxlings::has_feature("home_door"));
    std::string program = "consumer", word = "__xpkg-worker", other = "install";
    char* worker[] = {program.data(), word.data(), nullptr};
    char* command[] = {program.data(), other.data(), nullptr};
    char* bare[] = {program.data(), nullptr};
    expect(libxlings::worker::claims(2, worker));
    expect(!libxlings::worker::claims(2, command));
    expect(!libxlings::worker::claims(1, bare));

    // A door that is no file is refused before anything is claimed: the process holds no home after.
    auto home = tk::Home::isolated("libxlings-door");
    auto opened = libxlings::Home::open(home.root(), {.door = home.root() / "no-door"});
    expect(fatal(!static_cast<bool>(opened)));
    expect(eq(opened.error().code, std::string("libxlings.invalid_input")));
}};

E2E Libxlings__AConsumerInstallsListsSwitchesAndRemoves{"Libxlings.AConsumerInstallsListsSwitchesAndRemoves", tag{"area:libxlings"}, clause{"LIBXLINGS-FLOW"}, clause{"LIBXLINGS-HOME"}, clause{"LIBXLINGS-ONE-VOCABULARY"}, cap::xlings_bin, [] {
    auto fixture = tk::Home::isolated("libxlings-flow");
    const auto root = seeded_home("libxlings-flow", fixture);

    std::size_t events = 0;
    libxlings::Call call;
    call.observer = [&](const libxlings::Event&) { ++events; };

    // The program's environment stays as it is (design 2026-12-18 D7): what it starts inherits it,
    // and an XLINGS_HOME written into it would point the programs it runs at the home it opened.
    // Read live (std::getenv): the names the core states for the programs it starts.
    constexpr std::array<const char*, 26> kStated{
        "XLINGS_HOME", "XLINGS_ACTIVE_SUBOS", "PATH", "XLINGS_SHIM_DEPTH", "XLINGS_INDEX_PIN", "XLINGS_BIN",
        "XLINGS_AGENT_MODE", "XLINGS_UPGRADE_DEFERRED", "XLINGS_SYSTEM_LAYER", "XLINGS_SUBOS_LIB",
        "XLINGS_ROOT_LOGIN", "XLINGS_ROOT_INSTANCE", "XLINGS_PROJECT_SUBOS", "XLINGS_PROJECT_DIR",
        "XLINGS_COMPACT_INSTALL_TARGET", "XLINGS_COMPACT_GIT_BOOTSTRAP", "XLINGS_NON_INTERACTIVE",
        "XLINGS_NET_UNREACHABLE", "XLINGS_HANDOFF", "XLINGS_ENTERED_DIR", "XLINGS_ENTERED", "XLINGS_CLOSED",
        "GIT_TERMINAL_PROMPT", "GIT_SSL_CAINFO", "GIT_HTTP_LOW_SPEED_TIME", "GIT_HTTP_LOW_SPEED_LIMIT"};
    const auto snapshot = [&] {
        std::map<std::string, std::string> out;
        for (const auto* name : kStated)
            if (const char* v = std::getenv(name)) out[name] = v;
        return out;
    };
    const auto environment = snapshot();
    const auto unchanged = [&](std::string_view after) {
        const auto now = snapshot();
        std::string changed;
        for (const auto* name : kStated)
            if (now.contains(name) != environment.contains(name)
                || (now.contains(name) && now.at(name) != environment.at(name)))
                changed += std::string(" ") + name;
        expect(changed.empty()) << "after " << after << " the process's environment changed:" << changed;
    };

    // Nothing an operation does is written to the terminal (design 2026-12-18 V5): what it says is
    // the observer's. Everything from opening the home to the last operation is captured.
    tk::capture_stdout();
    tk::capture_stderr();
    auto home = libxlings::Home::open(root);
    unchanged("Home::open");
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error().summary);
    expect(eq(home->root().generic_string(), root.lexically_normal().generic_string()));
    // The same home again is the same home; another is refused and nothing is mixed.
    expect(static_cast<bool>(libxlings::Home::open(root)));
    {
        auto other = tk::Home::isolated("libxlings-other");
        tk::write_file(other.dir() / ".xlings.json", "{}");
        auto busy = libxlings::Home::open(other.dir());
        expect(fatal(!static_cast<bool>(busy)));
        expect(eq(busy.error().code, std::string("libxlings.home_busy")));
    }

    auto names = home->environments();
    expect(fatal(static_cast<bool>(names)));
    expect(eq(std::ranges::count(*names, std::string("default")), 1));
    expect(!static_cast<bool>(home->scope("no-such-environment")));
    auto scope = home->scope();
    expect(fatal(static_cast<bool>(scope)));

    // What the index knows.
    auto found = libxlings::index::find(*scope, "demo", {}, call);
    expect(fatal(static_cast<bool>(found))) << (found ? "" : found.error().summary);
    expect(fatal(!found->empty()));
    auto described = libxlings::index::describe(*scope, libxlings::PackageRef{.ns = "fixture", .name = "demo"}, {}, call);
    expect(fatal(static_cast<bool>(described))) << (described ? "" : described.error().summary);
    expect(eq(described->ref.name, std::string("demo")));
    expect(!described->versions.empty());
    expect(!static_cast<bool>(libxlings::index::describe(*scope, libxlings::PackageRef{.ns = "fixture", .name = "absent"}, {}, call)));

    // The indexes are brought up to date as `xlings update` does, and each says what happened.
    auto synced = libxlings::index::sync(*scope, call);
    unchanged("index::sync");
    expect(fatal(static_cast<bool>(synced))) << (synced ? "" : synced.error().summary);
    expect(!synced->indexes.empty());
    expect(synced->ok());
    expect(synced->complete);
    // One that could not be refreshed is in the report, which says that not all of them are up to date.
    const auto served = root.parent_path() / "index" / "pkgs", aside = root.parent_path() / "index" / "away";
    fs::rename(served, aside);
    auto partly = libxlings::index::sync(*scope, call);
    fs::rename(aside, served);
    expect(fatal(static_cast<bool>(partly))) << (partly ? "" : partly.error().summary);
    expect(!partly->ok() && !partly->complete);
    expect(std::ranges::any_of(partly->indexes, [](const auto& i) { return i.name == "fixture" && !i.reason.empty(); }));
    auto whole = libxlings::index::sync(*scope, call);
    expect(whole && whole->complete);

    // One index fetched into a directory of the caller's, the home's own copy left alone.
    const auto staged_to = root.parent_path() / "staged-index";
    auto staged = libxlings::index::stage(*scope, "fixture", staged_to, call);
    expect(fatal(static_cast<bool>(staged))) << (staged ? "" : staged.error().summary);
    expect(static_cast<bool>(fs::exists(*staged / "pkgs" / "d" / "demo.lua"))) << staged->string();

    // The connectivity check's two reads: a local index is reached at no endpoint; a closed port is a
    // probe that says so; a socket timeout out of bounds asks nothing.
    auto endpoints = libxlings::network::endpoints(*scope, call);
    expect(fatal(static_cast<bool>(endpoints))) << (endpoints ? "" : endpoints.error().summary);
    expect(endpoints->empty());
    auto closed = libxlings::network::probe(*scope, "http://127.0.0.1:1/", std::chrono::milliseconds(500), call);
    expect(fatal(static_cast<bool>(closed))) << (closed ? "" : closed.error().summary);
    expect(!closed->reachable);
    expect(!closed->status.empty());
    auto bounds = libxlings::network::probe(*scope, "http://127.0.0.1:1/", std::chrono::milliseconds(0), call);
    expect(fatal(!static_cast<bool>(bounds)));
    expect(eq(bounds.error().code, std::string("libxlings.invalid_input")));
    // A probe reads nothing of the home and runs beside another operation: one asked while a call's
    // observer is being told of its record ends, and so does the call.
    bool probedInside = false;
    libxlings::Call nested{.observer = [&](const libxlings::Event&) {
        if (probedInside) return;
        probedInside = true;
        auto inner = libxlings::network::probe(*scope, "http://127.0.0.1:1/", std::chrono::milliseconds(200));
        expect(static_cast<bool>(inner)) << (inner ? "" : inner.error().summary);
    }};
    expect(static_cast<bool>(libxlings::index::status(*scope, std::chrono::hours(1), nested)));
    expect(probedInside);

    // The configured indexes as a list, edited: an index added is listed, removed is gone, and one
    // the home does not have is not found. The home's binding state reads.
    {
        auto listed_repos = libxlings::index::repos(*scope, call);
        expect(fatal(static_cast<bool>(listed_repos))) << (listed_repos ? "" : listed_repos.error().summary);
        expect(std::ranges::any_of(*listed_repos, [](const auto& r) { return r.name == "fixture"; }));
        const auto extra = root.parent_path() / "extra-index";
        fs::create_directories(extra / "pkgs");
        auto added = libxlings::index::add_repo(*scope, "extra", extra.generic_string(), call);
        expect(fatal(static_cast<bool>(added))) << (added ? "" : added.error().summary);
        expect(eq(*added, false));
        expect(std::ranges::any_of(*libxlings::index::repos(*scope, call), [](const auto& r) { return r.name == "extra"; }));
        expect(static_cast<bool>(libxlings::index::remove_repo(*scope, "extra", call)));
        auto missing = libxlings::index::remove_repo(*scope, "extra", call);
        expect(fatal(!static_cast<bool>(missing)));
        expect(eq(missing.error().code, std::string("libxlings.not_found")));
        auto findings = home->status(*scope, call);
        expect(fatal(static_cast<bool>(findings))) << (findings ? "" : findings.error().summary);
    }

    // The index group besides a sync: the freshness the sync left, the mirror read and set, and a
    // snapshot taken as an index's copy -- kept where the copy is not one the home placed.
    auto indexes = libxlings::index::status(*scope, std::chrono::hours(1), call);
    expect(fatal(static_cast<bool>(indexes))) << (indexes ? "" : indexes.error().summary);
    expect(fatal(!indexes->indexes.empty()));
    expect(eq(indexes->indexes.front().present, true));
    expect(fatal(indexes->checked_seconds_ago.has_value()));
    expect(eq(indexes->fresh, true));
    auto changed = libxlings::index::set_mirror(*scope, "CN", call);
    expect(fatal(static_cast<bool>(changed))) << (changed ? "" : changed.error().summary);
    expect(eq(*changed, true));
    expect(eq(*libxlings::index::mirror(*scope, call), std::string("CN")));
    expect(eq(*libxlings::index::set_mirror(*scope, "CN", call), false));
    expect(eq(*libxlings::index::set_mirror(*scope, "GLOBAL", call), true));
    auto absent = libxlings::index::adopt(*scope, "no-such-index", *staged, call);
    expect(fatal(!static_cast<bool>(absent)));
    expect(eq(absent.error().code, std::string("libxlings.not_found")));
    auto adopted = libxlings::index::adopt(*scope, "fixture", *staged, call);
    expect(fatal(static_cast<bool>(adopted))) << (adopted ? "" : adopted.error().summary);
    expect(eq(adopted->name, std::string("fixture")));
    expect(!adopted->placed) << "a local index is the person's directory, never replaced";
    expect(!adopted->reason.empty());

    const libxlings::PackageRef first{.ns = "fixture", .name = "demo", .version = "1.0.0"};
    const libxlings::PackageRef second{.ns = "fixture", .name = "demo", .version = "2.0.0"};
    const std::vector<libxlings::PackageRef> both{first, second};

    // Not there yet, and the plan says what it would do without doing it.
    auto before = libxlings::resolve::payloads(*scope, both, call);
    expect(fatal(static_cast<bool>(before)));
    expect(eq(before->size(), std::size_t{2}));
    expect(eq(before->front().origin == libxlings::resolve::Origin::absent, true));
    auto plan = libxlings::install::plan(*scope, std::span(both).first(1), {}, call);
    expect(fatal(static_cast<bool>(plan))) << (plan ? "" : plan.error().summary);
    expect(eq(plan->steps.size(), std::size_t{1}));
    expect(!static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, first))));

    auto applied = libxlings::install::apply(*scope, *plan, call);
    unchanged("install::apply");
    expect(fatal(static_cast<bool>(applied))) << (applied ? "" : applied.error().summary);
    expect(eq(applied->satisfied, true));
    expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, first))));

    auto after = libxlings::resolve::payloads(*scope, std::span(both).first(1), call);
    expect(fatal(static_cast<bool>(after)));
    expect(eq(after->front().complete, true));
    expect(eq(after->front().current, true));
    expect(eq(after->front().dir.generic_string(),
              libxlings::layout::payload_dir(home->layout().store, first).generic_string()));
    // Everything asked is in place: the plan is empty.
    auto again = libxlings::install::plan(*scope, std::span(both).first(1), {}, call);
    expect(fatal(static_cast<bool>(again)));
    expect(again->empty());
    // A version the index does not have is the core's refusal, its code the problem's, and the
    // observer hears its record as the machine interface writes it (`diagnostic`, §6.3.3).
    {
        std::vector<std::string> records;
        const libxlings::Call listening{.observer = [&](const libxlings::Event& e) {
            if (const auto* d = std::get_if<libxlings::DataEvent>(&e); d && d->kind == "diagnostic") records.push_back(d->json);
        }};
        const libxlings::PackageRef later{.ns = "fixture", .name = "demo", .version = "9.0.0"};
        auto refused = libxlings::install::plan(*scope, std::span(&later, 1), {}, listening);
        expect(fatal(!static_cast<bool>(refused)));
        expect(eq(refused.error().code, std::string("xvm.constraint_unsatisfied"))) << refused.error().summary;
        expect(fatal(!records.empty())) << "the observer heard no diagnostic record";
        expect(records.back().contains(R"("code":"xvm.constraint_unsatisfied")")) << records.back();
    }


    // A second version, and which one serves.
    auto second_plan = libxlings::install::plan(*scope, std::span(both).subspan(1), {}, call);
    expect(fatal(static_cast<bool>(second_plan)));
    expect(static_cast<bool>(libxlings::install::apply(*scope, *second_plan, call)));
    auto list = libxlings::versions::list(*scope, "demo", call);
    expect(fatal(static_cast<bool>(list))) << (list ? "" : list.error().summary);
    expect(eq(list->versions.size(), std::size_t{2}));
    auto switched = libxlings::versions::activate(*scope, "demo", "2.0.0", {}, call);
    unchanged("versions::activate");
    expect(fatal(static_cast<bool>(switched))) << (switched ? "" : switched.error().summary);
    expect(eq(switched->satisfied, true));
    list = libxlings::versions::list(*scope, "demo", call);
    expect(fatal(static_cast<bool>(list)));
    for (const auto& v : list->versions) expect(eq(v.active, v.version == "2.0.0")) << v.version;
    auto listed = libxlings::installed::list(*scope, "demo", call);
    expect(fatal(static_cast<bool>(listed)));
    expect(!listed->packages.empty());

    // The store group: an upstream home holds the same payload (same name, version and revision), so
    // this home's copy is a duplicate; linking puts the upstream's in its place. A collection's dry
    // run is its plan; the store then holds nothing that nothing holds.
    {
        auto upstream = tk::Home::isolated("libxlings-upstream");
        const auto local_copy = libxlings::layout::payload_dir(home->layout().store, first);
        const auto upstream_copy = libxlings::layout::payload_dir(upstream.dir() / "data" / "xpkgs", first);
        fs::create_directories(upstream_copy.parent_path());
        fs::copy(local_copy, upstream_copy, fs::copy_options::recursive);
        auto none_yet = libxlings::store::upstreams(*scope, call);
        expect(fatal(static_cast<bool>(none_yet))) << (none_yet ? "" : none_yet.error().summary);
        expect(none_yet->empty());
        const std::vector<libxlings::store::Upstream> ups{{.home = upstream.dir()}};
        auto set = libxlings::store::set_upstreams(*scope, ups, call);
        expect(fatal(static_cast<bool>(set))) << (set ? "" : set.error().summary);
        expect(eq(*set, true));
        expect(eq(libxlings::store::upstreams(*scope, call)->size(), std::size_t{1}));
        auto dups = libxlings::store::duplicates(*scope, call);
        expect(fatal(static_cast<bool>(dups))) << (dups ? "" : dups.error().summary);
        expect(fatal(eq(dups->size(), std::size_t{1})));
        expect(eq(dups->front().local.generic_string(), local_copy.generic_string()));
        const libxlings::store::Duplicate stranger{.local = local_copy, .upstream = upstream.dir() / "elsewhere"};
        auto refused = libxlings::store::link_to_upstream(*scope, stranger, call);
        expect(fatal(!static_cast<bool>(refused)));
        expect(eq(refused.error().code, std::string("libxlings.invalid_input")));
        auto linked = libxlings::store::link_to_upstream(*scope, dups->front(), call);
        expect(fatal(static_cast<bool>(linked))) << (linked ? "" : linked.error().summary);
        expect(static_cast<bool>(fs::is_symlink(local_copy)));
        expect(libxlings::store::duplicates(*scope, call)->empty()) << "a link is no copy";
        auto cleared = libxlings::store::set_upstreams(*scope, {}, call);
        expect(fatal(static_cast<bool>(cleared)));
        expect(eq(*cleared, true));
        // The link goes; the version is installed again from the index for the rest of the flow.
        fs::remove(local_copy);
        fs::copy(upstream_copy, local_copy, fs::copy_options::recursive);
        auto planned = libxlings::store::collect(*scope, /*dry_run=*/true, call);
        expect(fatal(static_cast<bool>(planned))) << (planned ? "" : planned.error().summary);
        expect(eq(planned->dry_run, true));
        expect(planned->removed.empty()) << "both versions are held by the environment";
    }

    // The environment as the programs run in it see it: its directories and what it states. A runtime
    // that is not installed is refused with the install that brings it.
    auto described_env = libxlings::environment::info(*scope, call);
    expect(fatal(static_cast<bool>(described_env))) << (described_env ? "" : described_env.error().summary);
    expect(eq(described_env->environment, home->current_environment()));
    expect(eq(described_env->bin.generic_string(), (described_env->dir / "bin").generic_string()));
    expect(described_env->note.empty() || described_env->description.empty());
    auto no_runtime = libxlings::environment::pin_runtime(*scope, "glibc@0.0.1", call);
    expect(fatal(!static_cast<bool>(no_runtime)));
    expect(eq(no_runtime.error().code, std::string("libxlings.invalid_input")));
    auto not_a_runtime = libxlings::environment::pin_runtime(*scope, "demo@1.0.0", call);
    expect(fatal(!static_cast<bool>(not_a_runtime)));

    // Callers on several threads: operations are one at a time, each caller gets its own answer.
    {
        std::atomic<int> answered{0};
        {
            std::vector<std::jthread> callers;
            for (int k = 0; k < 4; ++k)
                callers.emplace_back([&] { if (libxlings::installed::list(*scope, "demo")) ++answered; });
        }
        expect(eq(answered.load(), 4));
    }

    // The files of a package for another system, beneath a directory of the caller's: the home registers
    // nothing of it, and reads its index as this machine's again after the call.
    {
        const auto into = root.parent_path() / "fetched";
        const auto recorded = [&] {
            std::string out = tk::read_file(root / ".xlings.json")
                + tk::read_file(environment_config_(root, home->current_environment()));
            std::error_code ec;
            for (fs::directory_iterator it(home->layout().store, ec), end; !ec && it != end; it.increment(ec))
                out += it->path().filename().string() + "\n";
            return out;
        };
        const auto before = recorded();
        const std::array wanted{libxlings::PackageRef{.ns = "fixture", .name = "enclosed"}};
        auto fetched = libxlings::store::fetch(*scope, {.os = "linux", .arch = "aarch64"}, wanted, into, call);
        unchanged("store::fetch");
        expect(fatal(static_cast<bool>(fetched))) << (fetched ? "" : fetched.error().summary);
        expect(fatal(eq(fetched->size(), std::size_t{1})));
        expect(eq(fetched->front().package.name, std::string("enclosed")));
        expect(eq(fetched->front().package.version, std::string("1.0.0")));
        expect(fs::exists(fetched->front().dir / "bin" / "enclosed")) << fetched->front().dir.string();
        expect(eq(fetched->front().dir.parent_path().parent_path().generic_string(), into.generic_string()));
        expect(eq(recorded(), before));
        // Again: what is there is kept.
        auto again = libxlings::store::fetch(*scope, {.os = "linux", .arch = "arm64"}, wanted, into, call);
        expect(fatal(static_cast<bool>(again))) << (again ? "" : again.error().summary);
        expect(eq(again->front().dir.generic_string(), fetched->front().dir.generic_string()));
        auto no_system = libxlings::store::fetch(*scope, {.os = "plan9", .arch = "x86_64"}, wanted, into, call);
        expect(fatal(!static_cast<bool>(no_system)));
        expect(eq(no_system.error().code, std::string("libxlings.invalid_input")));
        expect(static_cast<bool>(libxlings::install::plan(*scope, wanted, {}, call)));

        // For a system this machine is not, a hook that would run a program of the package fails the call.
        const libxlings::store::System elsewhere{.os = tk::is_windows ? "linux" : "windows", .arch = "x86_64"};
        const std::array runs{libxlings::PackageRef{.ns = "fixture", .name = "selfrun"}};
        auto refused = libxlings::store::fetch(*scope, elsewhere, runs, into, call);
        expect(fatal(!static_cast<bool>(refused)));
        expect(refused.error().summary.contains("is a program of a package for")) << refused.error().summary;
        expect(refused.error().summary.contains("selfrun")) << refused.error().summary;
    }

    // Removal: what nothing uses goes, what is in use stays, each with its reason; the plan changes nothing.
    auto removal = libxlings::remove::plan(*scope, {.package = "fixture:demo"}, call);
    expect(fatal(static_cast<bool>(removal))) << (removal ? "" : removal.error().summary);
    expect(eq(removal->removing.size(), std::size_t{1}));
    expect(eq(removal->removing.front().package.version, std::string("1.0.0")));
    expect(eq(removal->keeping.size(), std::size_t{1}));
    expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, first))));
    auto removed = libxlings::remove::apply(*scope, *removal, call);
    unchanged("remove::apply");
    expect(fatal(static_cast<bool>(removed))) << (removed ? "" : removed.error().summary);
    expect(!static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, first))));
    expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, second))));

    // One named version: it goes, and the scope says it is no longer there.
    auto gone = libxlings::remove::exact(*scope, second, {}, call);
    unchanged("remove::exact");
    expect(fatal(static_cast<bool>(gone))) << (gone ? "" : gone.error().summary);
    expect(!static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, second))));
    auto empty = libxlings::installed::list(*scope, "demo", call);
    expect(fatal(static_cast<bool>(empty)));
    expect(empty->packages.empty());
    auto collected = libxlings::store::collect(*scope, /*dry_run=*/false, call);
    expect(fatal(static_cast<bool>(collected))) << (collected ? "" : collected.error().summary);
    expect(eq(collected->dry_run, false));

    // A project's scope with its state where the program keeps it: the install lands in the home's
    // store, the project's records in the state named (never `.xlings` beside the declaration), and the
    // home knows the project by that state -- a removal from the home's scope keeps what it uses.
    {
        const auto project_dir = root.parent_path() / "a-project";
        const auto state_dir = root.parent_path() / "a-project-state";
        tk::write_file(project_dir / "xlings.toml", "[dependencies]\n\"fixture:demo\" = \"1.0.0\"\n");
        auto project = home->project(project_dir / "xlings.toml", state_dir);
        expect(fatal(static_cast<bool>(project))) << (project ? "" : project.error().summary);
        expect(!static_cast<bool>(home->project(project_dir / "absent.toml")));
        auto in_project = libxlings::install::plan(*project, std::span(both).first(1), {}, call);
        expect(fatal(static_cast<bool>(in_project))) << (in_project ? "" : in_project.error().summary);
        auto placed = libxlings::install::apply(*project, *in_project, call);
        unchanged("install::apply in a project");
        expect(fatal(static_cast<bool>(placed))) << (placed ? "" : placed.error().summary);
        const auto listing = [](const fs::path& dir) {
            std::string out;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                out += " " + it->path().lexically_relative(dir).generic_string();
            return out;
        };
        expect(static_cast<bool>(fs::exists(state_dir / ".xlings.json")))
            << "the project's records are in its state; state:" << listing(state_dir) << " project:" << listing(project_dir)
            << " events: " << placed->targets.size();
        expect(!static_cast<bool>(fs::exists(project_dir / ".xlings"))) << "nothing beside the declaration:" << listing(project_dir) << " state:" << listing(state_dir);
        // The home knows the project by the state it was given: what reads a known project's records
        // (a removal's check, the routing rebuild) reads them there.
        // Read and closed: on Windows an open stream keeps the home's configuration from being written
        // by the operations below.
        const auto known = [&] {
            std::ifstream config(home->root() / ".xlings.json");
            return nlohmann::json::parse(config, nullptr, false);
        }();
        std::error_code ec;
        const auto key = fs::weakly_canonical(project_dir, ec).string();
        expect(fatal(static_cast<bool>(known.is_object() && known.contains("knownProjects")
                                       && known["knownProjects"].contains(key))));
        expect(eq(known["knownProjects"][key].value("state", std::string{}),
                  fs::absolute(state_dir).lexically_normal().string()));
        auto kept = libxlings::remove::plan(*scope, {.package = "fixture:demo"}, call);
        expect(fatal(static_cast<bool>(kept))) << (kept ? "" : kept.error().summary);
        expect(kept->removing.empty()) << "the project uses it, by the state it was given";

        // The project's SubOS made what its files declare (install::declared), neither file written: a
        // lock that does not satisfy the declaration is refused before anything is installed; without
        // one, the declared version is installed into the state named and no lock appears.
        const auto declaring = root.parent_path() / "a-declaring-project";
        const auto declaring_state = root.parent_path() / "a-declaring-project-state";
        const std::string declaration = "[dependencies]\n\"fixture:declared\" = \"1.0.0\"\n";
        const std::string stale = "version = 1\n\n[[package]]\nid = \"fixture:declared\"\nversion = \"1.0.0\"\nplatform = \"no-such-platform\"\n";
        tk::write_file(declaring / "xlings.toml", declaration);
        tk::write_file(declaring / "xlings.lock", stale);
        const libxlings::PackageRef declared_ref{.ns = "fixture", .name = "declared", .version = "1.0.0"};
        auto declaring_scope = home->project(declaring / "xlings.toml", declaring_state);
        expect(fatal(static_cast<bool>(declaring_scope))) << (declaring_scope ? "" : declaring_scope.error().summary);
        auto stale_refused = libxlings::install::declared(*declaring_scope, {}, call);
        expect(fatal(!static_cast<bool>(stale_refused)));
        expect(eq(stale_refused.error().code, std::string("scope.lock_stale"))) << stale_refused.error().summary;
        expect(!static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, declared_ref))));
        fs::remove(declaring / "xlings.lock");
        auto made = libxlings::install::declared(*declaring_scope, {}, call);
        unchanged("install::declared");
        expect(fatal(static_cast<bool>(made))) << (made ? "" : made.error().summary);
        expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, declared_ref))));
        expect(eq(tk::read_file(declaring / "xlings.toml"), declaration));
        expect(!static_cast<bool>(fs::exists(declaring / "xlings.lock"))) << "a lock was written";
        expect(static_cast<bool>(fs::exists(declaring_state / ".xlings.json"))) << "the records are not in the state named";
        auto no_project = libxlings::install::declared(*scope, {}, call);
        expect(fatal(!static_cast<bool>(no_project)));
        expect(eq(no_project.error().code, std::string("libxlings.invalid_input")));

        // A declaration with a value that cannot be read is not read as an empty one (XT-24): every
        // operation of the scope fails, naming the file, its line and the reason, with the code the
        // command line has for it; the same declaration corrected is used.
        const auto misdeclared = root.parent_path() / "a-misdeclared-project";
        const auto misdeclared_state = root.parent_path() / "a-misdeclared-project-state";
        tk::write_file(misdeclared / "xlings.toml", "[dependencies]\ndeclared = \"fixture:1.0.0\"\n");
        auto wrong = home->project(misdeclared / "xlings.toml", misdeclared_state);
        expect(fatal(static_cast<bool>(wrong))) << (wrong ? "" : wrong.error().summary);
        auto unread = libxlings::installed::list(*wrong, "", call);
        unchanged("installed::list of a project that cannot be read");
        expect(fatal(!static_cast<bool>(unread)));
        expect(eq(unread.error().code, std::string("scope.declaration_unreadable"))) << unread.error().summary;
        expect(unread.error().summary.starts_with("this project's xlings.toml cannot be used: ")) << unread.error().summary;
        expect(unread.error().source.ends_with("xlings.toml:2")) << unread.error().source;
        const auto reason = std::ranges::find_if(unread.error().facts, [](const auto& f) { return f.label == "why"; });
        expect(fatal(reason != unread.error().facts.end()));
        expect(!reason->value.empty() && unread.error().summary.ends_with(reason->value))
            << unread.error().summary << " / " << reason->value;
        auto not_made = libxlings::install::declared(*wrong, {}, call);
        expect(fatal(!static_cast<bool>(not_made)));
        expect(eq(not_made.error().code, std::string("scope.declaration_unreadable"))) << not_made.error().summary;
        expect(!static_cast<bool>(fs::exists(misdeclared_state / ".xlings.json"))) << "records of a project that was not read";
        tk::write_file(misdeclared / "xlings.toml", declaration);
        auto corrected = libxlings::install::declared(*wrong, {}, call);
        unchanged("install::declared of the corrected project");
        expect(fatal(static_cast<bool>(corrected))) << (corrected ? "" : corrected.error().summary);
        expect(static_cast<bool>(fs::exists(misdeclared_state / ".xlings.json"))) << listing(misdeclared_state);

        // Each call is answered from its own scope's indexes, whichever scope the call before it had
        // (mcpp#1114 A3). `common:shared` is in the home's index and in the project's: the home's
        // scope takes the home's, into the home's store, and nothing lands in the working directory.
        const auto team_index = root.parent_path() / "a-team-index";
        const auto team_dir = root.parent_path() / "a-team-project";
        const auto team_state = root.parent_path() / "a-team-project-state";
        tk::write_file(team_index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        write_pkg(team_index, "teamonly", {"1.0.0"});
        write_pkg(team_index, "shared", {"1.0.0"}, "common");
        tk::write_file(team_dir / "xlings.toml", std::format("[[index]]\nname = \"team\"\nurl = \"{0}\"\ndir = \"{0}\"\n",
                                                             team_index.generic_string()));
        auto team = home->project(team_dir / "xlings.toml", team_state);
        expect(fatal(static_cast<bool>(team))) << (team ? "" : team.error().summary);
        const libxlings::PackageRef team_only{.ns = "team", .name = "teamonly", .version = "1.0.0"};
        const libxlings::PackageRef shared{.ns = "common", .name = "shared", .version = "1.0.0"};
        const auto install_in = [&](const libxlings::Scope& in, const libxlings::PackageRef& what) -> std::string {
            auto planned = libxlings::install::plan(in, std::span(&what, 1), {}, call);
            if (!planned) return planned.error().summary;
            auto applied = libxlings::install::apply(in, *planned, call);
            return applied ? std::string{} : applied.error().summary;
        };
        const auto stands = root.parent_path() / "a-working-directory";
        fs::create_directories(stands);
        const auto stood = fs::current_path();
        fs::current_path(stands);
        const auto project_after_home = install_in(*team, team_only);
        const auto home_after_project = install_in(*scope, shared);
        const auto project_again = install_in(*team, shared);
        fs::current_path(stood);
        unchanged("install::apply in two scopes by turns");
        expect(project_after_home.empty()) << project_after_home;
        expect(home_after_project.empty()) << home_after_project;
        expect(project_again.empty()) << project_again;
        const auto team_store = team_state / "data" / "xpkgs";
        expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(team_store, team_only)))) << listing(team_state);
        expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, shared))));
        expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(team_store, shared)))) << listing(team_state);
        expect(static_cast<bool>(fs::is_empty(stands))) << "in the working directory:" << listing(stands);

        // A home's scope is the home's wherever the program stands (mcpp#1115 W2b): run from beneath
        // a directory that declares a project, an install of the home's scope lands in the home and
        // writes nothing beside that declaration. The working directory is the command line's
        // inference, never a library call's.
        const auto enclosing = root.parent_path() / "an-enclosing-project";
        const auto enclosing_index = root.parent_path() / "an-enclosing-index";
        fs::create_directories(enclosing_index / "pkgs");
        tk::write_file(enclosing_index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
        const std::string enclosing_declaration = std::format(
            "[dependencies]\n\"fixture:demo\" = \"1.0.0\"\n\n[[index]]\nname = \"enclosing-only\"\nurl = \"{}\"\n",
            enclosing_index.generic_string());
        tk::write_file(enclosing / "xlings.toml", enclosing_declaration);
        fs::create_directories(enclosing / "below");
        const libxlings::PackageRef enclosed{.ns = "fixture", .name = "enclosed", .version = "1.0.0"};
        const auto was = fs::current_path();
        fs::current_path(enclosing / "below");
        // A project's call ends by reading the configuration again, as a home opened here begins:
        // the home's scope that follows must not take the project the directories above declare.
        (void)libxlings::installed::list(*project, "demo", call);
        auto seen_repos = libxlings::index::repos(*scope, call);
        std::string why;
        if (auto enclosed_plan = libxlings::install::plan(*scope, std::span(&enclosed, 1), {}, call); !enclosed_plan)
            why = enclosed_plan.error().summary;
        else if (auto placed_there = libxlings::install::apply(*scope, *enclosed_plan, call); !placed_there)
            why = placed_there.error().summary;
        fs::current_path(was);
        unchanged("install::apply beneath a project");
        expect(fatal(why.empty())) << why;
        expect(fatal(static_cast<bool>(seen_repos))) << (seen_repos ? "" : seen_repos.error().summary);
        expect(std::ranges::none_of(*seen_repos, [](const auto& r) { return r.name == "enclosing-only"; }))
            << "the home's scope took the index of the project above the working directory";
        expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, enclosed))));
        std::set<std::string> beside;
        for (const auto& entry : fs::directory_iterator(enclosing)) beside.insert(entry.path().filename().string());
        expect(eq(beside, std::set<std::string>{"below", "xlings.toml"})) << "beside the declaration:" << listing(enclosing);
        expect(eq(tk::read_file(enclosing / "xlings.toml"), enclosing_declaration));
        expect(fs::is_empty(enclosing / "below")) << "beneath it:" << listing(enclosing / "below");
    }


    // One vocabulary (design 2026-12-18 X9): each read the library offers is the machine interface's
    // capability of the same record. Run both ways on this home; the records have the same kind and
    // the same fields. Out of the capture: the interface's own process writes its NDJSON.
    {
        const auto printed_so_far = tk::captured_stdout(), complained_so_far = tk::captured_stderr();
        expect(printed_so_far.empty()) << printed_so_far;
        expect(complained_so_far.empty()) << complained_so_far;
        struct Read {
            std::string capability, args, kind;
            std::function<void(const libxlings::Call&)> library;
        };
        const std::vector<Read> reads{
            {"network_endpoints", "{}", "network_endpoints", [&](const libxlings::Call& c) { (void)libxlings::network::endpoints(*scope, c); }},
            {"index_mirror", "{}", "index_mirror", [&](const libxlings::Call& c) { (void)libxlings::index::mirror(*scope, c); }},
            {"index_status", R"({"ttl_seconds":3600})", "index_status", [&](const libxlings::Call& c) { (void)libxlings::index::status(*scope, std::chrono::hours(1), c); }},
            {"store_upstreams", "{}", "store_upstreams", [&](const libxlings::Call& c) { (void)libxlings::store::upstreams(*scope, c); }},
            {"store_duplicates", "{}", "store_duplicates", [&](const libxlings::Call& c) { (void)libxlings::store::duplicates(*scope, c); }},
            {"environment_info", "{}", "environment_info", [&](const libxlings::Call& c) { (void)libxlings::environment::info(*scope, c); }},
            {"payload_status", R"({"targets":["fixture:demo@1.0.0"]})", "payload_status", [&](const libxlings::Call& c) { (void)libxlings::resolve::payloads(*scope, std::span(both).first(1), c); }},
            {"list_repos", "{}", "repo_list", [&](const libxlings::Call& c) { (void)libxlings::index::repos(*scope, c); }},
            {"system_status", "{}", "binding_state", [&](const libxlings::Call& c) { (void)home->status(*scope, c); }},
        };
        const auto keys = [](const std::string& text) {
            std::set<std::string> out;
            const auto j = nlohmann::json::parse(text, nullptr, false);
            if (j.is_object()) for (auto it = j.begin(); it != j.end(); ++it) out.insert(it.key());
            return out;
        };
        for (const auto& read : reads) {
            std::string heard;
            libxlings::Call c;
            c.observer = [&](const libxlings::Event& e) {
                if (const auto* d = std::get_if<libxlings::DataEvent>(&e); d && d->kind == read.kind && heard.empty()) heard = d->json;
            };
            read.library(c);
            auto r = fixture.xlings({"interface", read.capability, "--args", read.args});
            std::string said;
            for (const auto& line : r.json_lines())
                if (line.value("kind", "") == "data" && line.value("dataKind", "") == read.kind && said.empty())
                    said = line.contains("payload") ? line["payload"].dump() : std::string{};
            expect(!heard.empty()) << read.capability << ": the library reported no " << read.kind;
            expect(!said.empty()) << read.capability << ": the interface reported no " << read.kind << "\n" << r.transcript();
            expect(eq(keys(heard) == keys(said), true)) << read.capability << ": library " << heard << "\ninterface " << said;
        }
        tk::capture_stdout();
        tk::capture_stderr();
    }

    // A call's variables (Call::variables): the recipe's hook reads them and the command it runs
    // receives them; this program's environment does not, before or after. Last: the payload it
    // places is held by nothing, and the flow above counts the demo's alone.
    {
        libxlings::Call stated = call;
        stated.variables = {{"XLINGS_CONSUMER_STATED", "stated-by-the-call"}};
        const std::vector<libxlings::PackageRef> probe{{.ns = "fixture", .name = "envprobe", .version = "1.0.0"}};
        auto probe_plan = libxlings::install::plan(*scope, probe, {}, stated);
        expect(fatal(static_cast<bool>(probe_plan))) << (probe_plan ? "" : probe_plan.error().summary);
        auto placed = libxlings::install::apply(*scope, *probe_plan, stated);
        expect(fatal(static_cast<bool>(placed))) << (placed ? "" : placed.error().summary);
        expect(std::getenv("XLINGS_CONSUMER_STATED") == nullptr);
        const auto dir = libxlings::layout::payload_dir(home->layout().store, probe.front());
        expect(eq(tk::read_file(dir / "getenv.txt"), std::string("stated-by-the-call")));
        auto child = tk::read_file(dir / "child.txt");
        while (!child.empty() && (child.back() == '\n' || child.back() == '\r' || child.back() == ' ')) child.pop_back();
        expect(eq(child, std::string("stated-by-the-call")));

        // Installed with its selection kept (install_keep_selection): the payload and its record, and
        // no version of the program selected, although it is the first; used by its path.
        const std::vector<libxlings::PackageRef> kept{{.ns = "fixture", .name = "kept", .version = "1.0.0"}};
        auto kept_plan = libxlings::install::plan(*scope, kept, {.keep_selection = true}, call);
        expect(fatal(static_cast<bool>(kept_plan))) << (kept_plan ? "" : kept_plan.error().summary);
        auto kept_applied = libxlings::install::apply(*scope, *kept_plan, call);
        expect(fatal(static_cast<bool>(kept_applied))) << (kept_applied ? "" : kept_applied.error().summary);
        expect(static_cast<bool>(fs::exists(libxlings::layout::payload_dir(home->layout().store, kept.front()))));
        auto kept_versions = libxlings::versions::list(*scope, "kept", call);
        expect(fatal(static_cast<bool>(kept_versions))) << (kept_versions ? "" : kept_versions.error().summary);
        for (const auto& v : kept_versions->versions) expect(!v.active) << "selected: " << v.version;
    }

    // A refusal is a problem with a code, not an exit.
    auto none = libxlings::install::plan(*scope, std::span<const libxlings::PackageRef>{}, {}, call);
    expect(!static_cast<bool>(none));
    expect(eq(none.error().code, std::string("libxlings.invalid_input")));
    expect(ne(events, std::size_t{0})) << "the observer heard the operations";
    const auto printed = tk::captured_stdout(), complained = tk::captured_stderr();
    expect(printed.empty()) << "the operations wrote to standard output:\n" << printed;
    expect(complained.empty()) << "the operations wrote to standard error:\n" << complained;
}};
