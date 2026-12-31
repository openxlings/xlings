// A package whose source is a git repository (a `.git` URL): the repository is read by xlings itself, and the
// machine's git is asked only for what xlings does not serve, or where a person states one
// (docs/specs/index-distribution.md §6; design 2026-12-23 D221).
import luban.testkit;
import std;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

struct Place {
    tk::Home home;
    fs::path calls;    // what the machine's git was asked, one line each

    // `args` where the only git on PATH is a script that records what it is asked and, asked for a clone, makes one
    // that says so.
    tk::RunResult operator()(std::vector<std::string> args, std::map<std::string, std::string> more = {}) const {
        tk::RunOptions o;
        o.argv = std::move(args);
        o.env = {{"PATH", (home.root() / "machine").string() + ":/usr/bin:/bin"}, {"GIT_CALLS", calls.string()}};
        o.env.merge(more);
        return home.xlings(std::move(o));
    }
    std::string asked() const { return fs::exists(calls) ? tk::read_file(calls) : std::string(); }
    std::string installed(std::string_view version, std::string_view file) const {
        const auto at = home.dir() / "data/xpkgs/xim-x-hello" / version / file;
        return fs::exists(at) ? tk::read_file(at) : std::string("(absent)");
    }
};

std::string here_(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
}

// The git that makes the repositories of a case; empty where the machine has none.
fs::path git_program_() {
    if constexpr (!tk::is_windows) return fs::exists("/usr/bin/git") ? "/usr/bin/git" : "";
    const auto path = here_("PATH");
    for (const auto dir : std::views::split(path, ';')) {
        const auto git = fs::path(std::string_view(dir)) / "git.exe";
        std::error_code ec;
        if (fs::is_regular_file(git, ec)) return git;
    }
    return {};
}

void git_(const fs::path& in, std::vector<std::string> args) {
    tk::RunOptions o;
    o.argv = {git_program_().string(), "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "protocol.file.allow=always", "-c", "init.defaultBranch=main"};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    if constexpr (tk::is_windows) {
        for (const auto* name : {"PATH", "SystemRoot", "SystemDrive", "TEMP", "TMP", "USERPROFILE"}) o.env[name] = here_(name);
    } else {
        o.env = {{"PATH", "/usr/bin:/bin"}, {"HOME", in.string()}};
    }
    o.cwd = in;
    const auto r = tk::run(o);
    expect(fatal(eq(r.exit_code, 0))) << args.front() << ": " << r.transcript();
}

void commit_(const fs::path& repo, std::string_view file, std::string_view text) {
    tk::write_file(repo / file, text);
    git_(repo, {"add", "-A"});
    git_(repo, {"commit", "-q", "-m", "a commit"});
}

fs::path repository_(const fs::path& at, std::string_view file, std::string_view text) {
    fs::create_directories(at);
    git_(at, {"init", "-q"});
    commit_(at, file, text);
    return at;
}

// A home whose index has `hello` 1.0.0 and 2.0.0, both from the repository at `url`: installed is its tree.
Place place_(std::string_view name, const std::function<std::string(const fs::path& root)>& url) {
    if (git_program_().empty()) skip("no /usr/bin/git to make a repository with");
    auto home = tk::Home::isolated(name);
    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs/h/hello.lua", std::format(R"LUA(
package = {{ spec = '3', name = 'hello', description = 'a package whose source is a repository', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ linux = {{ ['2.0.0'] = {{ url = '{0}' }}, ['1.0.0'] = {{ url = '{0}' }} }} }} }}
)LUA", url(home.root())));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings");
    const auto git = home.root() / "machine/git";
    tk::write_file(git, R"(#!/bin/sh
[ "$1" = --version ] && { echo git version 2.99.0; exit 0; }
echo "$*" >> "$GIT_CALLS"
for last; do :; done
[ "$1" = clone ] && { mkdir -p "$last/.git" && echo "by the machine's git" > "$last/source.txt"; }
exit 0
)");
    fs::permissions(git, fs::perms::owner_all);
    Place place{std::move(home), {}};
    place.calls = place.home.root() / "git-calls";
    expect(fatal(eq(place({"self", "init"}).exit_code, 0)));
    fs::remove(place.calls);
    return place;
}

}  // namespace

E2E GitSource__ARepositoryIsReadWithoutTheMachinesGit{"GitSource.ARepositoryIsReadWithoutTheMachinesGit", tag{"area:download"}, tag{"medium"}, clause{"GIT-SOURCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    fs::path remote;
    const auto at = place_("git-source", [&](const fs::path& root) {
        remote = repository_(root / "remote/hello.git", "source.txt", "first\n");
        return "file://" + remote.string();
    });
    auto r = at({"install", "hello@1.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(at.installed("1.0.0", "source.txt"), std::string("first\n")));
    // The copy that was downloaded is brought to where the repository is now.
    commit_(remote, "source.txt", "second\n");
    r = at({"install", "hello@2.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(at.installed("2.0.0", "source.txt"), std::string("second\n")));
    expect(eq(at.asked(), std::string())) << "the machine's git was asked";
}};

// A hook changes the tree and takes it by the name it has beside it, as the recipes of the courses do; the copy that was
// downloaded stays as it is for the next package from the same repository.
E2E GitSource__AHookHasATreeOfItsOwn{"GitSource.AHookHasATreeOfItsOwn", tag{"area:download"}, tag{"medium"}, clause{"GIT-SOURCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = place_("git-hook", [](const fs::path& root) {
        const auto url = "file://" + repository_(root / "remote/hello.git", "source.txt", "first\n").string();
        tk::write_file(root / "index/pkgs/c/course.lua", std::format(R"LUA(
package = {{ spec = '1', name = 'course', type = 'package', archs = {{'x86_64', 'aarch64'}}, xpm = {{ linux = {{ ['1.0.0'] = {{ url = '{}' }} }} }} }}
import('xim.libxpkg.fs')
import('xim.libxpkg.pkginfo')
function install()
    fs.write(path.join(pkginfo.install_file(), 'source.txt'), 'changed\n')
    os.cp('hello', pkginfo.install_dir())
    os.tryrm('hello')
    return true
end
)LUA", url));
        return url;
    });
    const auto course = at({"install", "course@1.0.0", "-y"});
    expect(fatal(eq(course.exit_code, 0))) << course.transcript();
    const auto store = at.home.dir() / "data/xpkgs/xim-x-course";
    expect(eq(tk::read_file(store / "1.0.0/hello/source.txt"), std::string("changed\n")));
    expect(!fs::exists(store / ".unpacked-1.0.0")) << "the hook's tree is gone with the install";
    const auto hello = at({"install", "hello@1.0.0", "-y"});
    expect(fatal(eq(hello.exit_code, 0))) << hello.transcript();
    expect(eq(at.installed("1.0.0", "source.txt"), std::string("first\n")));
}};

E2E GitSource__TheSubmodulesOfARepositoryComeWithIt{"GitSource.TheSubmodulesOfARepositoryComeWithIt", tag{"area:download"}, tag{"medium"}, clause{"GIT-SOURCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    fs::path remote, inner;
    const auto at = place_("git-submodules", [&](const fs::path& root) {
        inner = repository_(root / "remote/inner", "inner.txt", "one\n");
        remote = repository_(root / "remote/hello.git", "source.txt", "first\n");
        git_(remote, {"submodule", "add", "-q", "file://" + inner.string(), "third_party/inner"});
        git_(remote, {"commit", "-q", "-m", "with a submodule"});
        return "file://" + remote.string();
    });
    auto r = at({"install", "hello@1.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(at.installed("1.0.0", "third_party/inner/inner.txt"), std::string("one\n")));
    commit_(inner, "inner.txt", "two\n");
    git_(remote / "third_party/inner", {"pull", "-q", "origin", "main"});
    git_(remote, {"commit", "-q", "-am", "the submodule moved"});
    r = at({"install", "hello@2.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(at.installed("2.0.0", "third_party/inner/inner.txt"), std::string("two\n"))) << "a copy with submodules was brought forward without them";
    expect(eq(at.asked(), std::string())) << "the machine's git was asked";
}};

E2E GitSource__TheMachinesGitServesWhatXlingsDoesNot{"GitSource.TheMachinesGitServesWhatXlingsDoesNot", tag{"area:download"}, tag{"medium"}, clause{"GIT-SOURCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = place_("git-ssh", [](const fs::path&) { return std::string("ssh://git@example.invalid/hello.git"); });
    const auto r = at({"install", "hello@1.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(at.installed("1.0.0", "source.txt"), std::string("by the machine's git\n")));
    expect(at.asked().contains("clone") && at.asked().contains("ssh://git@example.invalid/hello.git")) << at.asked();
}};

E2E GitSource__AGitThatIsStatedReadsEveryRepository{"GitSource.AGitThatIsStatedReadsEveryRepository", tag{"area:download"}, tag{"medium"}, clause{"GIT-SOURCE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    const auto at = place_("git-stated", [&](const fs::path& root) {
        return "file://" + repository_(root / "remote/hello.git", "source.txt", "first\n").string();
    });
    const auto r = at({"install", "hello@1.0.0", "-y"}, {{"XLINGS_COMPACT_GIT_BIN", (at.home.root() / "machine/git").string()}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(eq(at.installed("1.0.0", "source.txt"), std::string("by the machine's git\n"))) << at.asked();
}};

// An ok package on Windows reads what Windows writes: a home spelled with `\`, a repository at `file://C:/...`, which git
// takes for a directory, and the person's git configuration, which it never writes.
E2E GitSource__WindowsPathsAndThePersonsGitConfigurationAreRead{"GitSource.WindowsPathsAndThePersonsGitConfigurationAreRead", tag{"area:download"}, tag{"medium"}, clause{"GIT-SOURCE"}, only{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    if (git_program_().empty()) skip("no git.exe on PATH to make a repository with");
    const auto home = tk::Home::isolated("git-windows");
    const auto remote = repository_(home.root() / "remote/hello.git", "source.txt", "first\n");
    const auto configuration = home.root() / ".gitconfig";
    tk::write_file(configuration, std::format("[url \"file:///{}/\"]\n\tinsteadOf = https://mirrored.invalid/\n", remote.parent_path().generic_string()));
    const auto stated = tk::read_file(configuration);

    const auto index = home.root() / "index";
    tk::write_file(index / "xim-indexrepos.lua", "xim_indexrepos = {}\n");
    tk::write_file(index / "pkgs/h/hello.lua", std::format(R"LUA(
package = {{ spec = '3', name = 'hello', description = 'a package whose source is a repository', type = 'package', archs = {{'x86_64', 'aarch64'}},
  xpm = {{ windows = {{ ['3.0.0'] = {{ url = '{1}' }}, ['2.0.0'] = {{ url = 'file://{0}' }}, ['1.0.0'] = {{ url = '{1}' }} }} }} }}
)LUA", remote.generic_string(), "https://mirrored.invalid/hello.git"));
    auto config = Json::parse(tk::read_file(home.dir() / ".xlings.json"));
    config["xim"] = {{"index-repo", index.generic_string()}};
    config["index_repos"] = Json::array({{{"name", "xim"}, {"url", index.generic_string()}, {"source", "git"}}});
    tk::write_file(home.dir() / ".xlings.json", config.dump());
    fs::create_directories(home.dir() / "bin");
    tk::place_entry(home.dir() / "bin" / "xlings.exe");
    const auto init = home.xlings({"self", "init"});
    expect(fatal(eq(init.exit_code, 0))) << init.transcript();

    const auto installed = [&](std::string_view version) {
        const auto at = home.dir() / "data/xpkgs/xim-x-hello" / version / "source.txt";
        return fs::exists(at) ? tk::read_file(at) : std::string("(absent)");
    };
    auto r = home.xlings({"install", "hello@1.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(installed("1.0.0").starts_with("first")) << installed("1.0.0");
    commit_(remote, "source.txt", "second\n");
    r = home.xlings({"install", "hello@2.0.0", "-y"});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(installed("2.0.0").starts_with("second")) << installed("2.0.0");
    // Git Bash, and a bash step of a CI, state HOME too: `C:\Users\me`, which was read as two directories.
    r = home.xlings({"install", "hello@3.0.0", "-y"}, {{"HOME", home.root().string()}});
    expect(fatal(eq(r.exit_code, 0))) << r.transcript();
    expect(installed("3.0.0").starts_with("second")) << installed("3.0.0");
    expect(eq(tk::read_file(configuration), stated)) << "the person's git configuration was written";
}};
