// Where a command acts (design 2026-12-11 §5.2): one resolution from the command line, the
// environment and the project search, and the layers under it, top down.
import xlings.test.support;
import std;
import xlings.core.view.declaration;
import xlings.core.view.scope;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;
namespace view = xlings::view;

namespace {

view::Ask ask_() {
    return {.home = "/h", .active_env = "", .root_instance = "", .home_active = "default"};
}

view::FoundProject project_(view::Base base = {}) {
    return {.root = "/p", .declares = "/p/xlings.toml", .base = std::move(base)};
}

int role_(const view::Layer& l) { return static_cast<int>(l.role); }

}  // namespace

UTest ViewScope__OneOrderNamesWhereACommandActs{"ViewScope.OneOrderNamesWhereACommandActs", tag{"area:scope"}, clause{"SCOPE-ONE-ANSWER"}, [] {
    // Outside a project: XLINGS_ACTIVE_SUBOS, then the Luban system it runs in, then activeSubos.
    auto ask = ask_();
    auto s = view::resolve(ask);
    expect(!s.is_project());
    expect(eq(s.name, std::string("default")));
    expect(eq(s.dir, fs::path("/h/subos/default")));
    expect(eq(s.id(), std::string("home:default")));
    ask.root_instance = "h25";
    expect(eq(view::resolve(ask).name, std::string("h25")));
    ask.active_env = "work";
    expect(eq(view::resolve(ask).name, std::string("work")));

    // In a project: the project, its own environment under <p>/.xlings/.
    ask.project = project_();
    s = view::resolve(ask);
    expect(s.is_project());
    expect(eq(s.name, std::string("_")));
    expect(eq(s.dir, fs::path("/p/.xlings/subos/_")));
    expect(eq(s.id(), std::string("project:/p")));
    expect(eq(s.declares, fs::path("/p/xlings.toml")));
    expect(eq(s.presenter, std::string("overlay")));

    // -g: the shell's environment; --subos: that one, over everything.
    ask.global = true;
    expect(eq(view::resolve(ask).id(), std::string("home:work")));
    ask.global = false;
    ask.subos = "made";
    expect(eq(view::resolve(ask).id(), std::string("home:made")));
    expect(eq(view::resolve(ask).dir, fs::path("/h/subos/made")));
}};

UTest ViewScope__AProjectStacksOnWhatItsBaseSays{"ViewScope.AProjectStacksOnWhatItsBaseSays", tag{"area:scope"}, clause{"SCOPE-BASE"}, [] {
    auto ask = ask_();
    ask.active_env = "work";
    const auto layers = [&](view::Base base) {
        ask.project = project_(std::move(base));
        return view::chain(view::resolve(ask), ask);
    };

    // Not written: the project's layer on the shell's environment.
    auto c = layers({});
    expect(fatal(eq(c.size(), std::size_t{2})));
    expect(eq(role_(c[0]), static_cast<int>(view::Layer::Role::Project)));
    expect(c[0].written);
    expect(eq(role_(c[1]), static_cast<int>(view::Layer::Role::Base)));
    expect(eq(c[1].name, std::string("work")));
    expect(eq(c[1].dir, fs::path("/h/subos/work")));
    expect(!c[1].written);   // a base is read (XT-12)

    // "none": the project alone.
    c = layers({.kind = view::Base::Kind::None});
    expect(fatal(eq(c.size(), std::size_t{1})));
    expect(eq(role_(c[0]), static_cast<int>(view::Layer::Role::Project)));

    // "<n>": that home environment, whichever the shell is in.
    c = layers({.kind = view::Base::Kind::Named, .name = "develop"});
    expect(fatal(eq(c.size(), std::size_t{2})));
    expect(eq(c[1].name, std::string("develop")));
    expect(eq(c[1].dir, fs::path("/h/subos/develop")));
    expect(!c[1].written);

    // A home environment is one layer, written.
    ask.project.reset();
    c = view::chain(view::resolve(ask), ask);
    expect(fatal(eq(c.size(), std::size_t{1})));
    expect(eq(role_(c[0]), static_cast<int>(view::Layer::Role::Environment)));
    expect(c[0].written);
}};

UTest ViewScope__AProjectsPlacesAreSaidOnce{"ViewScope.AProjectsPlacesAreSaidOnce", tag{"area:scope"}, clause{"SCOPE-ONE-ANSWER"}, [] {
    const view::ProjectPlace p{"/p"};
    expect(eq(p.declaration(), fs::path("/p/xlings.toml")));
    expect(eq(p.legacy_declaration(), fs::path("/p/.xlings.json")));
    expect(eq(p.state(), fs::path("/p/.xlings")));
    expect(eq(p.state_file(), fs::path("/p/.xlings/.xlings.json")));
    expect(eq(p.environment("_"), fs::path("/p/.xlings/subos/_")));
    expect(eq(p.data(), fs::path("/p/.xlings/data")));
    // A person's .xlings.json may name the local environment: its directory is still the project's.
    auto ask = ask_();
    ask.project = project_({.kind = view::Base::Kind::None});
    ask.project->local = "mine";
    expect(eq(view::resolve(ask).dir, fs::path("/p/.xlings/subos/mine")));
}};
