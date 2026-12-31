// Every way out of every diagnostic runs (design 2026-12-11 §6.4.1, DIAG-ACTIONS-RUNNABLE): each
// scenario raises its codes in an isolated home, takes the record the diagnostic carries
// (`XLINGS_TRACE=diag`), checks it against its row of the code table, and runs every way as written
// -- a way whose label puts it elsewhere is checked against the command tree instead. At its end a
// scenario has taken every way of every row that names it as its proof.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.diag.codes;
import luban.diag;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace dc = xlings::diag::codes;
using Json = nlohmann::json;

namespace {

// The records a run's diagnostics carried, in order (the trace is stderr; on a pty, the terminal).
std::vector<Json> records_(const tk::RunResult& r) {
    std::vector<Json> out;
    for (const auto* stream : {&r.err, &r.out}) {
        std::istringstream in(*stream);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto at = line.find("[trace:diag] ");
            if (at == std::string::npos) continue;
            auto j = Json::parse(line.substr(at + 13), nullptr, false);
            if (j.is_object()) out.push_back(std::move(j));
        }
    }
    return out;
}

luban::diag::Diagnostic diagnostic_(const Json& j) {
    luban::diag::Diagnostic d;
    const auto level = j.value("level", "");
    d.level = level == "note" ? luban::diag::Level::Note : level == "warn" ? luban::diag::Level::Warn : luban::diag::Level::Error;
    d.code = j.value("code", "");
    d.summary = j.value("summary", "");
    for (const auto& a : j.value("actions", Json::array()))
        d.actions.push_back({a.value("label", ""), a.value("command", "")});
    return d;
}

std::vector<std::string> words_(std::string_view command) {
    std::vector<std::string> out;
    std::istringstream in{std::string(command)};
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

class Scenario {
public:
    Scenario(std::string name, tk::Home& home) : name_(std::move(name)), home_(&home) {}

    // Goes on in another home (a scenario whose codes need homes of different histories).
    void use(tk::Home& home) { home_ = &home; }

    std::map<std::string, std::string> env;   // added to every run, the trace among it
    fs::path cwd;                             // where commands run; empty = the home's root

    tk::RunResult run(std::vector<std::string> args, std::map<std::string, std::string> extra = {},
                      bool pty = false, std::chrono::milliseconds timeout = std::chrono::seconds(120)) const {
        tk::RunOptions o;
        o.argv = std::move(args);
        o.env = env;
        o.env["XLINGS_TRACE"] = "diag";
        for (auto& [k, v] : extra) o.env[k] = v;
        o.cwd = cwd;
        o.pty = pty;
        o.timeout = timeout;
        return home_->xlings(std::move(o));
    }

    // A program of the home run by its path (a shim), in `dir`; `words`: what starts it, and itself.
    tk::RunResult program(const fs::path& path, const fs::path& dir) const { return started({path.string()}, dir); }
    tk::RunResult started(std::vector<std::string> words, const fs::path& dir) const {
        tk::RunOptions o;
        o.argv = std::move(words);
        o.env = home_->env();
        for (auto& [k, v] : env) o.env[k] = v;
        o.env["XLINGS_TRACE"] = "diag";
        o.cwd = dir;
        return tk::run(o);
    }

    // The record of `code` that `r` carried; the case fails when it has none, or when it does not
    // fit its row of the table.
    Json raised(const tk::RunResult& r, std::string_view code) const {
        for (const auto& j : records_(r)) {
            if (j.value("code", "") != code) continue;
            const auto why = luban::diag::check(dc::table(), diagnostic_(j));
            expect(!static_cast<bool>(why)) << (why ? *why : "") << "\n" << j.dump();
            return j;
        }
        expect(false) << name_ << ": " << code << " was not raised\n" << r.transcript();
        return Json();
    }

    // Runs the ways from `dir` (a project's), then from where it was.
    void take_in(const fs::path& dir, const Json& record,
                 std::function<void(std::string_view, const tk::RunResult&)> judge = {}) {
        const auto was = cwd;
        cwd = dir;
        take(record, std::move(judge));
        cwd = was;
    }

    // Takes every way of `record`: a way that runs here is run as written and reaches its label
    // (`judge` says how, for a label it knows; else exit 0); one elsewhere is a command of its
    // program's tree.
    void take(const Json& record, std::function<void(std::string_view, const tk::RunResult&)> judge = {}) {
        if (!record.is_object()) return;   // raised() said why
        const auto* row = dc::find(record.value("code", ""));
        if (!row) return;   // raised() said so
        for (const auto& a : record.value("actions", Json::array())) {
            const luban::diag::Action action{a.value("label", ""), a.value("command", "")};
            const auto* way = luban::diag::way_of(*row, action);
            if (!way) continue;   // raised() said so
            taken_.insert({std::string(row->code), std::string(way->label), std::string(way->shape)});
            if (way->reach == luban::diag::Reach::Elsewhere) {
                elsewhere_(row->code, action.command);
                continue;
            }
            auto words = words_(action.command);
            expect(fatal(eq(words.front(), std::string("xlings")))) << action.command;
            words.erase(words.begin());
            const auto r = run(words);
            // A way that stops at a question nobody here can answer is answered as its own
            // diagnostic says: the command with -y (cli.needs_confirmation's way).
            if (r.exit_code == 2) {
                bool answered = false;
                for (const auto& j : records_(r))
                    if (j.value("code", "") == "cli.needs_confirmation") {
                        take(raised(r, "cli.needs_confirmation"));
                        answered = true;
                    }
                if (answered) continue;
            }
            if (judge) judge(action.label, r);
            else expect(eq(r.exit_code, 0)) << row->code << ": '" << action.label << "' -> " << action.command << "\n" << r.transcript();
        }
    }

    // Every way of every row whose proof is this scenario was taken; `unreachable` names a code
    // this host cannot raise, with why (a file root can always read).
    void done(std::map<std::string, std::string> unreachable = {}) const {
        for (const auto& row : dc::table()) {
            if (row.proof != name_ || unreachable.contains(std::string(row.code))) continue;
            for (const auto& w : row.ways)
                expect(static_cast<bool>(taken_.contains({std::string(row.code), std::string(w.label), std::string(w.shape)})))
                    << name_ << " did not take " << row.code << ": '" << w.label << "' -> " << w.shape;
        }
    }

private:
    // A command run elsewhere: its path and options are in its program's command tree (`sudo`
    // aside); `cd` names a directory there is.
    void elsewhere_(std::string_view code, std::string_view command) {
        auto words = words_(command);
        if (!words.empty() && words.front() == "sudo") words.erase(words.begin());
        expect(fatal(!words.empty())) << code;
        if (words.front() == "cd") {
            expect(eq(words.size(), std::size_t{2})) << command;
            expect(static_cast<bool>(fs::is_directory(words.back()))) << code << ": " << command;
            return;
        }
        if (words.front() == "luban") return;   // a literal shape, matched by raised(); checked against luban's tree by the reference's check
        expect(fatal(eq(words.front(), std::string("xlings")))) << command;
        if (tree_.is_null()) tree_ = Json::parse(home_->xlings({"--command-reference-json"}).out, nullptr, false);
        expect(fatal(static_cast<bool>(tree_.is_object())));
        const auto options = [](const Json& node) {
            std::set<std::string> names;
            for (const auto& o : node["options"])
                for (const auto& w : words_(o.value("syntax", "")))
                    if (w.starts_with("-")) names.insert(w.back() == ',' ? w.substr(0, w.size() - 1) : w);
            return names;
        };
        const Json* node = &tree_;
        auto known = options(*node);
        std::size_t i = 1;
        for (; i < words.size() && !words[i].starts_with("-"); ++i) {
            const Json* child = nullptr;
            for (const auto& c : (*node)["subcommands"])
                if (c.value("name", "") == words[i]) child = &c;
            if (!child) break;
            node = child;
            const auto more = options(*node);
            known.insert(more.begin(), more.end());
        }
        expect(ne(node, &tree_)) << code << ": '" << command << "' names no command";
        for (; i < words.size() && words[i] != "--"; ++i)
            if (words[i].starts_with("-"))
                expect(static_cast<bool>(known.contains(words[i].substr(0, words[i].find('=')))))
                    << code << ": " << words[i] << " is not an option of '" << command << "'";
    }

    std::string name_;
    tk::Home* home_;
    std::set<std::tuple<std::string, std::string, std::string>> taken_;
    Json tree_;
};

// A home whose index is `index` (a directory of recipes) beside the fixture's.
void with_index_(const tk::Home& home, const fs::path& index) {
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"), nullptr, false);
    if (!config.is_object()) config = Json::object();
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
}

// A package of versions `versions` that installs a program of its name, printing its version (a
// shell script: the scenarios that run it are Linux's).
std::string program_recipe_(std::string_view name, std::vector<std::string_view> versions, std::string_view ns = "") {
    std::string list;
    for (const auto v : versions) list += std::format("['{}'] = {{}}, ", v);
    return std::format(R"LUA(
package = {{ spec = '1', name = '{0}', {2}description = '{0}', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ {1} }}, macosx = {{ {1} }}, windows = {{ {1} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  io.writefile(path.join(bin, '{0}'), '#!/bin/sh\necho {0} ' .. pkginfo.version() .. '\n')
  os.exec('chmod +x ' .. path.join(bin, '{0}'))
  return true
end
function config()
  xvm.add('{0}', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", name, list, ns.empty() ? std::string{} : std::format("namespace = '{}', ", ns));
}

// A program of version 1.0.0 that follows `dependency` within `range` (spec §4.8: a dependency written
// as a table is bound; `follow` keeps it on the scope's active version).
std::string follower_recipe_(std::string_view name, std::string_view dependency, std::string_view range) {
    const auto deps = std::format("deps = {{ runtime = {{ {{ '{}@{}', bind = 'follow' }} }} }},", dependency, range);
    auto recipe = program_recipe_(name, {"1.0.0"});
    const auto at = recipe.find("linux = { ");
    recipe.insert(at + 10, deps + " ");
    return recipe;
}

}  // namespace

// ─── The record ────────────────────────────────────────────

E2E DiagActions__TheRecordIsTracedAndJournaled{"DiagActions.TheRecordIsTracedAndJournaled", tag{"area:cli"}, clause{"DIAG-RECORD-TRACE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-record");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    // Before the command is parsed: a global flag's value.
    const auto early = home.xlings({"--ui-mode", "nonsense", "list"}, {{"XLINGS_TRACE", "diag"}});
    expect(eq(early.exit_code, 2)) << early.transcript();
    const auto records = records_(early);
    expect(fatal(eq(records.size(), std::size_t{1}))) << early.transcript();
    expect(eq(records.front().value("code", ""), std::string("cli.bad_ui_mode")));
    expect(eq(records.front().value("level", ""), std::string("error")));
    expect(static_cast<bool>(records.front().at("actions").is_array()));
    // Without the trace, nothing of it on stderr but the text.
    const auto quiet = home.xlings({"--ui-mode", "nonsense", "list"});
    expect(eq(quiet.transcript().find("[trace:diag]"), std::string::npos)) << quiet.transcript();
    // An operation's journal has the record as its `diagnostic` line.
    const auto absent = home.xlings({"remove", "fixture-data", "-y"});
    expect(eq(absent.exit_code, 0)) << absent.transcript();
    bool journaled = false;
    for (const auto& e : fs::recursive_directory_iterator(home.dir() / "logs" / "ops")) {
        if (e.path().extension() != ".ndjson") continue;
        std::istringstream in(tk::read_file(e.path()));
        for (std::string line; std::getline(in, line);) {
            const auto j = Json::parse(line, nullptr, false);
            if (j.is_object() && j.value("line", "") == "diagnostic" && j.value("code", "") == "xim.remove_absent")
                journaled = !j.at("actions").empty();
        }
    }
    expect(journaled) << "no diagnostic line in the journal";
}};

// ─── Settings ──────────────────────────────────────────────

E2E DiagActions__Settings{"DiagActions.Settings", tag{"area:cli"}, clause{"DIAG-ACTIONS-RUNNABLE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-settings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.Settings", home);
    const auto setting = [&](std::vector<std::string> args, std::string_view code) {
        const auto r = s.run(std::move(args));
        expect(eq(r.exit_code, 2)) << r.transcript();
        s.take(s.raised(r, code));
    };
    setting({"config", "--interactive", "maybe"}, "cli.bad_interactive");
    setting({"config", "--update-notice", "maybe"}, "cli.bad_update_notice");
    setting({"config", "--index-ttl", "soon"}, "cli.bad_index_ttl");
    setting({"config", "--ui-mode", "nonsense"}, "cli.bad_ui_mode");
    setting({"config", "--theme", "no-such-theme"}, "cli.bad_theme");
    setting({"config", "--icons", "no-such-set"}, "cli.bad_icons");
    setting({"config", "--hook-boundary", "sometimes"}, "cli.bad_hook_boundary");
    setting({"config", "--lang"}, "cli.setting_needs_value");
    // What the ways set is what the home has now.
    const auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"), nullptr, false);
    expect(eq(config.value("uiMode", ""), std::string("tui"))) << config.dump();
    expect(eq(config.value("lang", ""), std::string("auto"))) << config.dump();
    // A setting the home's xlings.toml declares (XT-3): config refuses, and shows the file.
    tk::write_file(home.dir() / "xlings.toml", "[xlings]\nmirror = \"CN\"\n");
    const auto declared = s.run({"config", "--mirror", "GLOBAL"});
    expect(eq(declared.exit_code, 1)) << declared.transcript();
    s.take(s.raised(declared, "cli.setting_declared"));
    const auto shown = s.run({"config"});
    expect(ne(shown.out.find("xlings.toml"), std::string::npos)) << shown.transcript();
    expect(ne(shown.out.find("CN"), std::string::npos)) << shown.transcript();
    s.done();
}};

// ─── The theme ─────────────────────────────────────────────

E2E DiagActions__Theme{"DiagActions.Theme", tag{"area:cli"}, clause{"DIAG-ACTIONS-RUNNABLE"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-theme");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.Theme", home);
    const auto file = home.root() / "mine.json";
    // Each problem with the configured file, said on the next command, taken, and gone after.
    const auto problem = [&](std::string_view content, std::string_view code, std::function<void()> spoil = {}) {
        tk::write_file(file, content.empty() ? std::string_view{"{}"} : content);
        const auto set = s.run({"config", "--theme", file.string()});
        expect(fatal(eq(set.exit_code, 0))) << set.transcript();
        if (spoil) spoil();
        const auto r = s.run({"list"});
        s.take(s.raised(r, code));
        const auto after = s.run({"list"});
        for (const auto& j : records_(after))
            expect(!static_cast<bool>(j.value("code", "").starts_with("theme."))) << j.dump();
    };
    problem("{", "theme.bad_json");
    problem(R"({"dark": {"acent": "#000000"}})", "theme.unknown_slot");
    problem(R"({"dark": {"accent": "blue"}})", "theme.bad_color");
    problem("", "theme.not_found", [&] { fs::remove(file); });
    std::map<std::string, std::string> unreachable;
    if constexpr (tk::is_windows) {
        unreachable["theme.unreadable"] = "a file this user cannot read is a POSIX permission";
    } else if (tk::current_user() == "root") {
        unreachable["theme.unreadable"] = "root reads every file";
    } else {
        problem("{}", "theme.unreadable", [&] { fs::permissions(file, fs::perms::none); });
    }
    s.done(unreachable);
}};

// ─── A session where nobody answers ────────────────────────

E2E DiagActions__AgentSession{"DiagActions.AgentSession", tag{"area:subos"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, cap::sandbox, resource{"serial:sandbox"}, [] {
    auto home = tk::Home::isolated("diag-agent-session");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(home.seed_sandbox_backend()));
    // The xlings a SubOS runs is the home's.
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    Scenario s("DiagActions.AgentSession", home);
    const auto r = s.run({"--agent", "subos", "use", "box"});
    expect(eq(r.exit_code, 2)) << r.transcript();
    s.take(s.raised(r, "subos.interactive_in_agent_mode"));
    home.xlings({"subos", "stop", "box"});
    s.done();
}};

// ─── Versions ──────────────────────────────────────────────

namespace {

// A home whose xlings is its own (shims are links to it), with an index of `demo` (1.0.0 to 3.0.0),
// `demo2` and `demo3` (1.0.0), each a program of its name.
tk::Home versions_home_(std::string_view name) {
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "pkgs" / "d" / "demo.lua", program_recipe_("demo", {"1.0.0", "2.0.0", "3.0.0"}));
    tk::write_file(index / "pkgs" / "d" / "demo2.lua", program_recipe_("demo2", {"1.0.0"}));
    tk::write_file(index / "pkgs" / "d" / "demo3.lua", program_recipe_("demo3", {"1.0.0"}));
    with_index_(home, index);
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    return home;
}

// The default subos's workspace entry of `target`, edited: what a hand-edit or an interrupted
// command leaves.
void workspace_(const tk::Home& home, std::string_view target, Json entry) {
    const auto file = home.dir() / "subos" / "default" / ".xlings.json";
    auto j = Json::parse(tk::read_file(file), nullptr, false);
    expect(fatal(static_cast<bool>(j.is_object()))) << file;
    if (entry.is_null()) j["workspace"].erase(std::string(target));
    else j["workspace"][std::string(target)] = std::move(entry);
    tk::write_file(file, j.dump());
    // A state edited by hand has no declaration over it: what an earlier install declared is dropped.
    std::error_code ec;
    fs::remove(home.dir() / "subos" / "default" / "xlings.toml", ec);
    fs::remove(home.dir() / "subos" / "default" / "xlings.lock", ec);
}

}  // namespace

E2E DiagActions__Versions{"DiagActions.Versions", tag{"area:xvm"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = versions_home_("diag-versions");
    Scenario s("DiagActions.Versions", home);
    const auto bin = home.dir() / "subos" / "default" / "bin";
    const auto runs = [&](std::string_view program, const fs::path& dir, std::string_view version) {
        const auto r = s.program(bin / program, dir);
        expect(eq(r.exit_code, 0)) << program << " in " << dir << "\n" << r.transcript();
        expect(ne(r.out.find(version), std::string::npos)) << r.transcript();
    };
    const auto shim = [&](std::string_view program) { fs::create_symlink("../../../bin/xlings", bin / program); };

    // A program only a project declares, run outside it: go there, or find its package; once
    // another subos records it, install it for the home.
    const auto declares = home.root() / "declares";
    tk::write_file(declares / ".xlings.json", R"({"workspace": {"demo2": "1.0.0"}})");
    s.cwd = declares;
    expect(fatal(eq(s.run({"install"}).exit_code, 0)));
    s.cwd.clear();
    s.take(s.raised(s.program(bin / "demo2", home.root()), "xvm.not_in_subos"));
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"install", "--no-declare", "demo2@1.0.0", "--subos", "other", "-y"}).exit_code, 0)));
    s.take(s.raised(s.program(bin / "demo2", home.root()), "xvm.not_in_subos"));
    runs("demo2", home.root(), "1.0.0");

    // A name this home has never seen: installed by the way, then it is a program here.
    s.take(s.raised(s.run({"use", "demo"}), "xvm.unknown_target"));
    runs("demo", home.root(), "3.0.0");

    // A version it does not have, of a name no file declares: installed by the way.
    workspace_(home, "demo", Json{{"active", "3.0.0"}, {"installed", Json::array({"3.0.0"})}});
    s.take(s.raised(s.run({"use", "demo", "2.0.0"}), "xvm.version_not_installed"));
    runs("demo", home.root(), "2.0.0");

    // Installed here, nothing active.
    workspace_(home, "demo", Json{{"installed", Json::array({"3.0.0"})}});
    s.take(s.raised(s.program(bin / "demo", home.root()), "xvm.no_active_version"));
    runs("demo", home.root(), "3.0.0");

    // A version selected here that is not installed: its package is recorded.
    workspace_(home, "demo", Json{{"active", "1.0.0"}, {"installed", Json::array({"3.0.0"})}});
    s.take(s.raised(s.program(bin / "demo", home.root()), "xvm.pinned_version_missing"));
    runs("demo", home.root(), "1.0.0");

    // ... and of a name nothing records: its search, and the install of the same name.
    workspace_(home, "demo3", Json{{"active", "1.0.0"}});
    shim("demo3");
    s.take(s.raised(s.program(bin / "demo3", home.root()), "xvm.pinned_version_missing"));
    runs("demo3", home.root(), "1.0.0");

    // A project's version, not installed yet: set the project up, from the project.
    const auto project = home.root() / "project";
    tk::write_file(project / ".xlings.json", R"({"workspace": {"demo": "2.0.0"}})");
    s.take_in(project, s.raised(s.program(bin / "demo", project), "xvm.pinned_version_missing"));
    runs("demo", project, "2.0.0");
    const auto fresh = home.root() / "fresh";
    tk::write_file(fresh / ".xlings.json", R"({"workspace": {"demo": "1.0.0"}})");
    s.cwd = fresh;
    const auto asked = s.run({"use", "demo", "1.0.0"});
    s.cwd.clear();
    s.take_in(fresh, s.raised(asked, "xvm.not_in_subos"));
    runs("demo", fresh, "1.0.0");

    // Not in this subos, recorded in another: install it here, or see every subos.
    s.env["XLINGS_ACTIVE_SUBOS"] = "other";
    s.take(s.raised(s.run({"use", "demo"}), "xvm.not_in_subos"));
    s.env.erase("XLINGS_ACTIVE_SUBOS");

    // A use the project's declaration would override: change the declaration and install, or
    // switch in the shell's SubOS.
    const auto pinned = home.root() / "pinned";
    tk::write_file(pinned / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    s.cwd = pinned;
    expect(fatal(eq(s.run({"install"}).exit_code, 0)));
    const auto refused = s.run({"use", "demo", "3.0.0"});
    tk::write_file(pinned / "xlings.toml", "[dependencies]\ndemo = \"3.0.0\"\n");   // the change the label asks for
    s.take(s.raised(refused, "xvm.pinned_by_declaration"));
    s.cwd.clear();
    runs("demo", pinned, "3.0.0");

    // An environment's own declaration (<home>/subos/<n>/xlings.toml, XT-3): a bare install sets
    // it up; a use it would override names the file, and the way is the declaration.
    expect(fatal(eq(home.xlings({"subos", "new", "envd"}).exit_code, 0)));
    const auto envd = home.dir() / "subos" / "envd";
    const auto runs_in_envd = [&](std::string_view version) {
        const auto r = s.program(envd / "bin" / "demo", home.root());
        expect(eq(r.exit_code, 0)) << r.transcript();
        expect(ne(r.out.find(version), std::string::npos)) << r.transcript();
    };
    tk::write_file(envd / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    s.env["XLINGS_ACTIVE_SUBOS"] = "envd";
    s.take(s.raised(s.run({"use", "demo", "1.0.0"}), "xvm.not_in_subos"));
    runs_in_envd("1.0.0");
    tk::write_file(envd / "xlings.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    s.take(s.raised(s.program(envd / "bin" / "demo", home.root()), "xvm.pinned_version_missing"));
    runs_in_envd("2.0.0");
    const auto overridden = s.run({"use", "demo", "1.0.0"});
    tk::write_file(envd / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");   // the change the label asks for
    s.take(s.raised(overridden, "xvm.pinned_by_declaration"));
    runs_in_envd("1.0.0");
    s.env.erase("XLINGS_ACTIVE_SUBOS");

    // A name on PATH that nothing declares or records: find its package.
    shim("demo4");
    s.take(s.raised(s.program(bin / "demo4", home.root()), "xvm.not_in_subos"));

    // A version that follows a program, and a switch that would leave the range it requires: a
    // version it allows, the same switch forced, or an environment made from this one.
    auto graph = versions_home_("diag-graph");
    tk::write_file(graph.root() / "index" / "pkgs" / "f" / "follower.lua", follower_recipe_("follower", "demo", ">=1 <3"));
    s.use(graph);
    for (const auto* spec : {"demo@3.0.0", "follower@1.0.0"}) {
        const auto installed = graph.xlings({"install", "--no-declare", spec, "-y"});
        expect(fatal(eq(installed.exit_code, 0))) << installed.transcript();
    }
    expect(fatal(eq(graph.xlings({"use", "demo", "2.0.0"}).exit_code, 0)));
    s.take(s.raised(s.run({"use", "demo", "3.0.0"}), "xvm.use_breaks_dependent"));
    s.done();
}};

// ─── Removing ──────────────────────────────────────────────

E2E DiagActions__Remove{"DiagActions.Remove", tag{"area:xim"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = versions_home_("diag-remove");
    tk::write_file(home.root() / "index" / "pkgs" / "h" / "hookfail.lua",
                   program_recipe_("hookfail", {"1.0.0"}) + "function uninstall() error('the uninstall hook fails') end\n");
    Scenario s("DiagActions.Remove", home);
    const auto installed = [&](std::string_view subos, std::string_view target) {
        const auto j = Json::parse(tk::read_file(home.dir() / "subos" / std::string(subos) / ".xlings.json"), nullptr, false);
        return j.is_object() && j.contains("workspace") && j["workspace"].contains(std::string(target))
            && !j["workspace"][std::string(target)].value("installed", Json::array()).empty();
    };
    const auto install = [&](std::vector<std::string> args) {
        args.insert(args.begin(), {"install", "--no-declare"});
        args.push_back("-y");
        const auto r = home.xlings(args);
        expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    };

    // A removal nobody confirms: the command again, with -y (and --force, when it had it).
    install({"demo@1.0.0"});
    s.take(s.raised(s.run({"remove", "demo"}), "cli.needs_confirmation"));
    expect(!installed("default", "demo"));
    install({"demo@1.0.0"});
    s.take(s.raised(s.run({"remove", "demo", "--force"}), "cli.needs_confirmation"));
    expect(!installed("default", "demo"));
    install({"demo@1.0.0", "demo@2.0.0"});
    s.take(s.raised(s.run({"remove", "demo", "--older-than", "2.0.0"}), "cli.needs_confirmation"));
    expect(installed("default", "demo"));   // 2.0.0 stays
    install({"demo@1.0.0"});
    s.take(s.raised(s.run({"remove", "demo", "--unused"}), "cli.needs_confirmation"));
    expect(installed("default", "demo"));   // the active one stays

    // Not here, there: see what is here, remove it there, everywhere.
    expect(fatal(eq(home.xlings({"remove", "demo", "--all", "-y"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"subos", "new", "other"}).exit_code, 0)));
    install({"demo@1.0.0", "--subos", "other"});
    s.take(s.raised(s.run({"remove", "demo"}), "xim.remove_absent"));
    expect(!installed("other", "demo"));

    // A hook that fails: finish anyway.
    install({"hookfail@1.0.0"});
    s.take(s.raised(s.run({"remove", "hookfail", "-y"}), "xim.uninstall_hook_failed"));
    expect(!installed("default", "hookfail"));

    // A subos the command is in that does not exist: see them, make it, and the install goes.
    s.env["XLINGS_ACTIVE_SUBOS"] = "nope";
    s.take(s.raised(s.run({"install", "demo", "-y"}), "xim.subos_absent"));
    expect(eq(s.run({"install", "demo", "-y"}).exit_code, 0));
    s.env.erase("XLINGS_ACTIVE_SUBOS");
    s.done();
}};

// ─── The index ─────────────────────────────────────────────

E2E DiagActions__Index{"DiagActions.Index", tag{"area:xim"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-index");
    const auto index = home.root() / "index";
    // Eleven packages one name matches, more than a refusal lists.
    for (int i = 1; i <= 11; ++i)
        tk::write_file(index / "pkgs" / "a" / std::format("ambig{}.lua", i), program_recipe_(std::format("ambig{}", i), {"1.0.0"}));
    tk::write_file(index / "pkgs" / "d" / "dup.lua", program_recipe_("dup", {"1.0.0"}));
    tk::write_file(index / "pkgs" / "d" / "demo.lua", program_recipe_("demo", {"1.0.0"}));
    tk::write_file(index / "index-compat.json", R"({"namespaces": {"reserved": ["xim"]}})");
    with_index_(home, index);
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.Index", home);

    // A name several packages match, installed and shown: name one, or see the rest.
    s.take(s.raised(s.run({"install", "ambig"}), "xim.ambiguous_target"));
    s.take(s.raised(s.run({"info", "ambig"}), "xim.ambiguous_target"));

    // A name the index and a local recipe (another version) provide: the index's, and the way to
    // the local one.
    tk::write_file(home.root() / "local" / "dup.lua", program_recipe_("dup", {"2.0.0"}));
    expect(fatal(eq(home.xlings({"config", "--add-xpkg", (home.root() / "local" / "dup.lua").string()}).exit_code, 0)));
    s.take(s.raised(s.run({"install", "dup", "-y"}), "xim.namespace_priority"));

    // Local recipes: one the same as the index's, one in a namespace an index reserves.
    tk::write_file(home.root() / "local" / "demo.lua", tk::read_file(index / "pkgs" / "d" / "demo.lua"));
    s.take(s.raised(s.run({"config", "--add-xpkg", (home.root() / "local" / "demo.lua").string()}), "xim.overlay_identical"));
    tk::write_file(home.root() / "local" / "ambig1.lua", program_recipe_("ambig1", {"9.0.0"}, "xim"));
    s.take(s.raised(s.run({"config", "--add-xpkg", (home.root() / "local" / "ambig1.lua").string()}), "xim.overlay_refused"));

    // A subos that cannot be read, left out of a listing: see why.
    expect(fatal(eq(home.xlings({"subos", "new", "broken"}).exit_code, 0)));
    tk::write_file(home.dir() / "subos" / "broken" / ".xlings.json", "{not json");
    s.take(s.raised(s.run({"list", "--all"}), "xim.subos_unreadable"), [&](std::string_view, const tk::RunResult& r) {
        expect(ne(r.transcript().find("broken"), std::string::npos)) << "the doctor names it\n" << r.transcript();
    });
    s.done();
}};

// ─── Bundles ───────────────────────────────────────────────

E2E DiagActions__Bundle{"DiagActions.Bundle", tag{"area:xim"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-bundle");
    // Beside the fixture's index (whose packages have archives), one whose packages a bundle cannot
    // carry or a host cannot use: a git source, a recipe of a spec newer than this xlings.
    const auto extra = home.root() / "extra";
    tk::write_file(extra / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(extra / "pkgs" / "g" / "gitsrc.lua", R"LUA(
package = { spec = '1', name = 'gitsrc', description = 'gitsrc', type = 'package', archs = {'x86_64', 'aarch64'},
  xpm = { linux = { ['1.0.0'] = { url = 'https://example.invalid/gitsrc.git' } } } }
)LUA");
    tk::write_file(extra / "pkgs" / "f" / "future.lua", R"LUA(
package = { spec = '99', name = 'future', description = 'future', type = 'package', archs = {'x86_64', 'aarch64'},
  xpm = { linux = { ['1.0.0'] = {} } } }
)LUA");
    {
        auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
        config["index_repos"].push_back({{"name", "extra"}, {"url", extra.generic_string()}, {"source", "git"}});
        tk::write_file(home.dir() / ".xlings.json", config.dump());
    }
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.Bundle", home);

    // Archives no source has, and no network: write them where one is, install from them, keep them.
    s.env["XLINGS_NET_UNREACHABLE"] = "the scenario is offline";
    const auto missing = s.run({"install", "fixture-data", "-y"});
    const auto record = s.raised(missing, "xim.archives_unavailable");
    for (const auto& a : record.value("actions", Json::array()))
        if (a.value("label", "") == "write them on a machine with a network") {
            auto words = words_(a.value("command", ""));
            words.erase(words.begin());
            const auto wrote = home.xlings(words);   // with the network
            expect(fatal(eq(wrote.exit_code, 0))) << wrote.transcript();
        }
    s.take(record);
    s.env.erase("XLINGS_NET_UNREACHABLE");

    // What a bundle cannot carry, and what cannot be downloaded at all.
    s.take(s.raised(s.run({"download", "gitsrc", "--to", (home.root() / "b1").string()}), "xim.download_not_carried"));
    s.take(s.raised(s.run({"download", "future", "--to", (home.root() / "b2").string()}), "xim.download_refused"),
           [&](std::string_view, const tk::RunResult& r) {
               expect(ne(r.transcript().find("future"), std::string::npos)) << r.transcript();
           });
    s.done();
}};

// ─── Where the command runs ────────────────────────────────

// A session's sandbox whose store is read-only (another's), with no broker, and a user of a system:
// what only the owner, the host or the administrator does is refused with where to do it.
E2E DiagActions__Situation{"DiagActions.Situation", tag{"area:subos"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (tk::current_user() == "root") skip("root writes a read-only home; the refusals are a user's");
    auto home = tk::Home::isolated("diag-situation");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.Situation", home);
    // No broker: the variable names one there is not (a sandbox the test runs in may have its own).
    s.env["XLINGS_BROKER_SOCKET"] = (home.root() / "no-broker.sock").string();
    s.env["XLINGS_SUBOS_MODE"] = "sandbox";
    tk::write_file(home.dir() / ".xlings.lock", "");
    struct ReadOnly {
        std::vector<fs::path> paths;
        explicit ReadOnly(std::vector<fs::path> p) : paths(std::move(p)) {
            for (const auto& f : paths) fs::permissions(f, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
        }
        ~ReadOnly() {
            for (const auto& f : paths) fs::permissions(f, fs::perms::owner_write, fs::perm_options::add);
        }
    };
    {
        ReadOnly guard({home.dir(), home.dir() / ".xlings.lock"});
        const auto owner = s.run({"self", "update"});
        expect(eq(owner.exit_code, 13)) << owner.transcript();
        s.take(s.raised(owner, "subos.owner_only"));
        const auto store = s.run({"remove", "fixture-data"});
        expect(eq(store.exit_code, 13)) << store.transcript();
        s.take(s.raised(store, "subos.no_broker"));
    }
    s.env.erase("XLINGS_SUBOS_MODE");
    s.env["XLINGS_ROOT_INSTANCE"] = "default";
    const auto index = s.run({"update"});
    expect(eq(index.exit_code, 77)) << index.transcript();
    s.take(s.raised(index, "subos.needs_admin"));
    s.done();
}};

// A user's view of a system: what the system provides is the administrator's to remove.
E2E DiagActions__SystemView{"DiagActions.SystemView", tag{"area:subos"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, cap::xlings_bin, [] {
    if (tk::current_user() == "root") skip("root writes every home");
    auto home = tk::Home::isolated("diag-system-view");
    struct Away {
        fs::path dir = fs::path("/var/tmp") / std::format("xtest-diag-view-{}", std::chrono::steady_clock::now().time_since_epoch().count());
        ~Away() {
            std::error_code ec;
            for (auto& e : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
                fs::permissions(e.path(), fs::perms::owner_all, fs::perm_options::add, ec);
            fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
            fs::remove_all(dir, ec);
        }
    } away;
    const auto system = away.dir / "system";
    fs::create_directories(system);
    fs::copy_file(home.dir() / ".xlings.json", system / ".xlings.json");
    const std::map<std::string, std::string> asSystem{{"XLINGS_HOME", system.string()}};
    expect(fatal(eq(home.xlings({"self", "init"}, asSystem).exit_code, 0)));
    expect(fatal(eq(home.xlings({"install", "fixture-tool", "-y"}, asSystem).exit_code, 0)));
    {
        const auto index = system / "data/xim-pkgindex";
        const auto source = fs::canonical(index);
        fs::remove(index);
        fs::copy(source, index, fs::copy_options::recursive);
    }
    auto marker = Json::parse(tk::read_file(system / ".xlings-home"));
    marker["mode"] = "root";
    marker["layout"] = "multi";
    marker["root_layout"] = "multi";
    tk::write_file(system / ".xlings-home", marker.dump());
    fs::remove_all(home.dir());
    // A policy around the system, as a desktop has: a recipe is read without another confinement.
    tk::write_file(system / "config/subos/default/policy.json", R"({"extends":"private","isolation":{"net":"none"}})");
    fs::permissions(system, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    Scenario s("DiagActions.SystemView", home);
    s.env = asSystem;
    s.env["XLINGS_ROOT_INSTANCE"] = "default";
    const auto r = s.run({"remove", "fixture-tool"});
    s.take(s.raised(r, "xim.remove_system"));
    // A project there that names an index of its own.
    const auto project = home.root() / "project";
    tk::write_file(project / "xlings.toml", "[dependencies]\n\"own:mine\" = \"1.0.0\"\n\n[[index]]\nname = \"own\"\nurl = \"index\"\n");
    s.cwd = project;
    s.take_in(project, s.raised(s.run({"install", "-y"}), "xim.project_index_in_view"));
    fs::permissions(system, fs::perms::owner_write, fs::perm_options::add);
    s.done();
}};

// ─── After an upgrade ──────────────────────────────────────

namespace {

void upgraded_to_(const tk::Home& home, std::string_view version) {
    auto doc = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    doc["upgrade"] = {{"to", version}};
    tk::write_file(home.dir() / ".xlings.json", doc.dump());
}

// An xlings of `version` installed in the home (the binary under test, under that version).
void another_xlings_(const tk::Home& home, std::string_view version) {
    const auto index = home.root() / "index";
    tk::write_file(index / "pkgs" / "x" / "xlings.lua", std::format(R"LUA(
package = {{ spec = '1', name = 'xlings', description = 'xlings', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['{0}'] = {{}} }} }} }}
import('xim.libxpkg.pkginfo')
import('xim.libxpkg.xvm')
function install()
  local bin = path.join(pkginfo.install_dir(), 'bin')
  os.mkdir(bin)
  os.cp('{1}', path.join(bin, 'xlings'))
  return true
end
function config()
  xvm.add('xlings', {{ bindir = path.join(pkginfo.install_dir(), 'bin') }})
  return true
end
)LUA", version, tk::xlings_binary().string()));
    with_index_(home, index);
    // The entry an installed xlings replaces: the home's own.
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    const auto r = home.xlings({"install", std::format("xlings@{}", version), "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
}

}  // namespace

E2E DiagActions__Upgrade{"DiagActions.Upgrade", tag{"area:self"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    // A newer client upgraded this home, and is not here: the newest.
    auto newest = tk::Home::isolated("diag-downgraded");
    expect(fatal(eq(newest.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.Upgrade", newest);
    upgraded_to_(newest, "2099.1.1.1");
    // Said by the first command that would change the home.
    s.take(s.raised(s.run({"subos", "new", "probe"}), "self.downgraded"));

    // ... and is installed here: back to it.
    auto back = tk::Home::isolated("diag-downgraded-back");
    expect(fatal(eq(back.xlings({"self", "init"}).exit_code, 0)));
    another_xlings_(back, "2099.1.1.1");
    upgraded_to_(back, "2099.1.1.1");
    s.use(back);
    s.take(s.raised(s.run({"subos", "new", "probe"}), "self.downgraded"));

    // An upgrade that left what it could not fix (a subos whose file is not JSON): fix it, see the
    // details, or go back to the version before (installed here).
    auto pending = tk::Home::isolated("diag-upgrade-pending");
    expect(fatal(eq(pending.xlings({"self", "init"}).exit_code, 0)));
    another_xlings_(pending, "2026.1.1.1");
    expect(fatal(eq(pending.xlings({"subos", "new", "other"}).exit_code, 0)));
    tk::write_file(pending.dir() / "subos" / "other" / ".xlings.json", "{not json");
    upgraded_to_(pending, "2026.1.1.1");
    s.use(pending);
    s.take(s.raised(s.run({"subos", "new", "probe"}), "self.upgrade_pending"));
    expect(static_cast<bool>(Json::parse(tk::read_file(pending.dir() / "subos" / "other" / ".xlings.json"), nullptr, false).is_object()))
        << "fixed";
    s.done();
}};

// ─── The first question asked inline ───────────────────────

E2E DiagActions__FirstRun{"DiagActions.FirstRun", tag{"area:cli"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::pty, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-first-run");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    expect(fatal(eq(home.xlings({"config", "--interactive", "true"}).exit_code, 0)));
    Scenario s("DiagActions.FirstRun", home);
    // On a terminal nobody types at, the picker waits; the note came before it.
    const auto asked = s.run({"config", "--lang"}, {{"TERM", "xterm"}}, true, std::chrono::seconds(10));
    s.take(s.raised(asked, "ui.interactive_first_run"));
    const auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"), nullptr, false);
    expect(!config.value("tui", Json::object()).value("interactive", true)) << config.dump();
    s.done();
}};

// ─── self install where nobody answers ─────────────────────

E2E DiagActions__SelfInstall{"DiagActions.SelfInstall", tag{"area:self"}, tag{"medium"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("diag-self-install");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    Scenario s("DiagActions.SelfInstall", home);
    // A release package beside the home: its xlings, its version.
    const auto package = [&](std::string_view version) {
        const auto dir = home.root() / std::format("xlings-{}", version);
        fs::create_directories(dir / "bin");
        tk::place_entry(dir / "bin" / "xlings");
        tk::write_file(dir / ".xlings.json", Json{{"version", version}}.dump());
        return dir / "bin" / "xlings";
    };
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["version"] = "2026.6.1.1";
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    // The same version again, over data and subos: they are kept.
    tk::RunOptions same;
    same.argv = {package("2026.6.1.1").string(), "self", "install"};
    same.env = home.env();
    same.env["XLINGS_TRACE"] = "diag";
    s.take(s.raised(tk::run(same), "xself.kept_existing"));
    // An older version: going back needs somebody to say so.
    tk::RunOptions older = same;
    older.argv[0] = package("2026.1.1.1").string();
    s.take(s.raised(tk::run(older), "xself.needs_confirmation"));
    // A program by itself, as a package's payload has it.
    const auto bare = home.root() / "payload" / "bin" / "xlings";
    fs::create_directories(bare.parent_path());
    tk::place_entry(bare);
    tk::RunOptions alone = same;
    alone.argv[0] = bare.string();
    alone.cwd = home.root();
    s.take(s.raised(tk::run(alone), "xself.no_release_here"));
    s.done();
}};

// ─── A project's declaration ───────────────────────────────

E2E DiagActions__Scope{"DiagActions.Scope", tag{"area:scope"}, clause{"DIAG-ACTIONS-RUNNABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    auto home = versions_home_("diag-scope");
    Scenario s("DiagActions.Scope", home);
    const auto project = home.root() / "project";
    s.cwd = project;
    // An xlings.toml this xlings cannot use: act on the home's environment, or leave the project.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n\n[machine]\ncpus = 2\n");
    s.take(s.raised(s.run({"install", "demo@1.0.0"}), "scope.declaration_unreadable"), [&](std::string_view label, const tk::RunResult& r) {
        expect(eq(r.exit_code, 0)) << label << "\n" << r.transcript();
    });
    expect(ne(tk::read_file(home.dir() / "subos" / "default" / ".xlings.json").find("demo"), std::string::npos))
        << "installed in the home's environment";
    // A project's [envs] changed after its install: its program runs with the install's, said once;
    // the way takes the declaration.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n\n[envs]\nGREETING = \"one\"\n");
    expect(fatal(eq(s.run({"install"}).exit_code, 0)));
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n\n[envs]\nGREETING = \"two\"\n");
    s.take(s.raised(s.program(home.dir() / "subos" / "default" / "bin" / "demo", project), "scope.declaration_pending"));
    // An install into the project from a shell that is in another SubOS, one of the project's own name
    // among them (#764): it says where the package went. A shell of the home's SubOS is told nothing.
    expect(fatal(eq(home.xlings({"subos", "new", "develop"}).exit_code, 0)));
    tk::write_file(project / "xlings.toml", "[subos]\nname = \"develop\"\n\n[dependencies]\ndemo = \"1.0.0\"\n");
    const auto plain = s.run({"install", "demo@1.0.0"});
    expect(eq(plain.exit_code, 0) && !plain.transcript().contains("scope.shell_elsewhere")) << plain.transcript();
    s.env["XLINGS_ACTIVE_SUBOS"] = "develop";
    s.take(s.raised(s.run({"install", "demo@1.0.0"}), "scope.shell_elsewhere"), [&](std::string_view label, const tk::RunResult& r) {
        expect(eq(r.exit_code, 0) && !r.transcript().contains("scope.shell_elsewhere")) << label << "\n" << r.transcript();
    });
    expect(fs::exists(home.dir() / "subos" / "develop" / "bin" / "demo")) << "`-g` installs into the shell's SubOS";
    s.env.erase("XLINGS_ACTIVE_SUBOS");
    expect(fatal(eq(home.xlings({"subos", "new", "sys"}).exit_code, 0)));
    tk::write_file(home.dir() / "config" / "subos" / "sys" / "instance.json", R"({"kind": "rootfs"})");
    // A root's operation is its owner's: the luban command, and luban to install where the home has
    // none (this home's index has no luban: the install says so).
    s.take(s.raised(s.run({"subos", "rollback", "sys"}), "subos.luban_tier"), [&](std::string_view label, const tk::RunResult& r) {
        expect(ne(r.transcript().find("luban"), std::string::npos)) << label << "\n" << r.transcript();
    });
    // A grant over the preset's limit: the file is refused with the policy's exit code, both lines named.
    tk::write_file(project / "xlings.toml", "[policy]\nextends = \"locked\"\ngrants = [\"gpu\"]\n");
    const auto overreach = s.run({"install"});
    expect(eq(overreach.exit_code, 13)) << overreach.transcript();
    expect(ne(overreach.transcript().find("(extends, line 2)"), std::string::npos)) << overreach.transcript();
    s.take(s.raised(overreach, "env.grant_not_allowed"));
    // Two files of a project that cannot both hold (a SubOS beside the default, built on it): the one stops, both files named.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    tk::write_file(project / "xlings.ci.toml", "[dependencies]\ndemo = \"2.0.0\"\n");
    const auto conflict = s.run({"install", "--subos", "ci"});
    expect(ne(conflict.exit_code, 0)) << conflict.transcript();
    expect(ne(conflict.transcript().find("xlings.toml:2"), std::string::npos)) << conflict.transcript();
    s.take(s.raised(conflict, "env.dependency_conflict"));
    fs::remove(project / "xlings.ci.toml");
    // A declared isolation nothing here can hold (no user namespace can be made where it is started): the
    // program does not start; the way says what this machine can enforce.
    tk::write_file(project / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n\n[policy]\nnet = \"none\"\n");
    s.env["XLINGS_TOOLS_SEARCH"] = "home";
    expect(fatal(eq(s.run({"install"}).exit_code, 0)));
    const auto unheld = s.started(child_command("nothing-holds", std::vector<std::string>{(home.dir() / "subos" / "default" / "bin" / "demo").string()}), project);
    s.take(s.raised(unheld, "env.isolation_unavailable"),
           [&](std::string_view label, const tk::RunResult& r) {
               expect(ne(r.transcript().find("openkal"), std::string::npos)) << label << "\n" << r.transcript();
           });

    // What an install writes (design 2026-12-15): the lock made once; a constraint nothing meets; a file that
    // cannot be written; a lock the declaration has outgrown; an archive that is not the locked one.
    const auto declared = home.root() / "declared";
    s.cwd = declared;
    s.env.erase("XLINGS_TOOLS_SEARCH");
    tk::write_file(declared / "xlings.toml", "[dependencies]\ndemo = \"1.0.0\"\n");
    s.take(s.raised(s.run({"install"}), "scope.lock_created"));
    s.take(s.raised(s.run({"install", "demo@^9"}), "xvm.constraint_unsatisfied"));
    fs::permissions(declared / "xlings.toml", fs::perms::owner_read, fs::perm_options::replace);
    s.take(s.raised(s.run({"install", "demo@2.0.0"}), "scope.declaration_not_writable"));
    fs::permissions(declared / "xlings.toml", fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    tk::write_file(declared / "xlings.toml", "[dependencies]\ndemo = \"2\"\n");
    s.take(s.raised(s.run({"install", "--locked"}), "scope.lock_stale"));
    // The lock now says 2.0.0 with a checksum the payload's record does not carry.
    for (auto it = fs::recursive_directory_iterator(home.dir() / "data"); it != fs::recursive_directory_iterator(); ++it)
        if (it->path().filename() == ".xlings-resolution.json" && tk::read_file(it->path()).find("demo@2.0.0") != std::string::npos) {
            auto record = Json::parse(tk::read_file(it->path()));
            record["sha256"] = std::string(64, 'a');
            tk::write_file(it->path(), record.dump(2));
        }
    auto lock = tk::read_file(declared / "xlings.lock");
    const auto row = lock.find("version = \"2.0.0\"");
    expect(fatal(row != std::string::npos)) << lock;
    lock.insert(lock.find('\n', lock.find("platform", row)) + 1, "sha256 = \"" + std::string(64, 'b') + "\"\n");
    tk::write_file(declared / "xlings.lock", lock);
    s.take(s.raised(s.run({"install", "--locked"}), "scope.lock_unreproducible"));

    // A closed environment takes nothing from the shell's: a program the home has and it does not declare.
    const auto closed = home.root() / "closed";
    tk::write_file(closed / "xlings.toml", "[dependencies]\n");
    s.env["XLINGS_CLOSED"] = "1";
    s.take(s.raised(s.program(home.dir() / "subos" / "default" / "bin" / "demo", closed), "scope.not_in_subos"));
    s.env.erase("XLINGS_CLOSED");
    s.done();
}};
