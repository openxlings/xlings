// The binding view (design 2026-12-14, E4): which dependencies of a record are in it.
import std;
import nlohmann.json;
import xlings.core.xvm.bound_view;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

json dep(const fs::path& payloads, std::string name, std::string bind, bool libs) {
    const auto dir = payloads / name;
    fs::create_directories(dir / "bin");
    json out = {{"name", "xim:" + name}, {"install_dir", dir.string()}, {"bind", bind}, {"version", "1.0.0"}};
    out["libdirs"] = libs ? json::array({(dir / "lib").string()}) : json::array();
    return out;
}

}  // namespace

UTest XvmBoundView__OnlyTheProgramsItBindsAreInIt{"XvmBoundView.OnlyTheProgramsItBindsAreInIt", tag{"area:xvm"}, clause{"XVGRAPH-VIEW"}, [] {
    auto home = tk::Home::isolated("bound-view-dirs");
    const auto payloads = home.root() / "xpkgs";
    const json record = {{"package", "xim:app@1.0.0"},
                         {"deps", json::array({dep(payloads, "tool", "bound", false),     // a program: in
                                               dep(payloads, "lib", "bound", true),        // libraries: linked, out
                                               dep(payloads, "editor", "follow", false),   // follows the scope: out
                                               dep(payloads, "shell", "bound", false)})}};
    const auto dirs = xlings::xvm::bound_bin_dirs(record, {});
    expect(fatal(eq(dirs.size(), 2u)));
    expect(eq(dirs[0], payloads / "tool" / "bin"));
    expect(eq(dirs[1], payloads / "shell" / "bin"));
    // The scope's table over the record: `app.editor` bound brings it in, `app.shell` follow takes it out.
    const auto flipped = xlings::xvm::bound_bin_dirs(record, {{"app.editor", "bound"}, {"app.shell", "follow"}});
    expect(fatal(eq(flipped.size(), 2u)));
    expect(eq(flipped[0], payloads / "tool" / "bin"));
    expect(eq(flipped[1], payloads / "editor" / "bin"));
}};

UTest XvmBoundView__TheDirectoryHoldsTheNamesAndIsMadeOnce{"XvmBoundView.TheDirectoryHoldsTheNamesAndIsMadeOnce", tag{"area:xvm"}, clause{"XVGRAPH-VIEW"}, [] {
    auto home = tk::Home::isolated("bound-view-made");
    const auto payload = home.root() / "data" / "xpkgs" / "xim-x-app" / "1.0.0";
    fs::create_directories(payload);
    const auto payloads = home.root() / "data" / "xpkgs";
    const auto tool = dep(payloads, "tool", "bound", false);
    tk::write_file(payloads / "tool" / "bin" / "tool", "#!/bin/sh\necho tool\n");
    fs::permissions(payloads / "tool" / "bin" / "tool", fs::perms::owner_all);
    tk::write_file(payloads / "tool" / "bin" / "notes.txt", "not a program\n");
    tk::write_file(payload / ".xlings-resolution.json", json{{"package", "xim:app@1.0.0"}, {"deps", json::array({tool})}}.dump());

    const auto view = xlings::xvm::bound_path(home.root(), payload, {});
    expect(fatal(eq(view.size(), 1u)));
    expect(static_cast<bool>(fs::exists(view.front() / "tool")));
    // Started from there, a program knows where it is: on Windows it is its own directory, for its libraries are beside it.
    if constexpr (tk::is_windows) expect(eq(view.front(), payloads / "tool" / "bin"));
    else expect(!static_cast<bool>(fs::exists(view.front() / "notes.txt"))) << "a file that is no program is in the view";
    expect(eq(fs::canonical(view.front() / "tool"), fs::canonical(payloads / "tool" / "bin" / "tool")));
    // Asked again, the same directory.
    expect(eq(xlings::xvm::bound_path(home.root(), payload, {}), view));
    // A version that binds nothing has none.
    fs::create_directories(home.root() / "data" / "xpkgs" / "xim-x-plain" / "1.0.0");
    tk::write_file(home.root() / "data" / "xpkgs" / "xim-x-plain" / "1.0.0" / ".xlings-resolution.json", R"({"package":"xim:plain@1.0.0","deps":[]})");
    expect(xlings::xvm::bound_path(home.root(), home.root() / "data" / "xpkgs" / "xim-x-plain" / "1.0.0", {}).empty());
}};
