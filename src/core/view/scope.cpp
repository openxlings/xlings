module xlings.core.view.scope;

import std;
import xlings.core.view.declaration;
import xlings.subos.home_view;

namespace xlings::view {

std::filesystem::path environment_declaration(const std::filesystem::path& environment) {
    return environment / "xlings.toml";
}

std::filesystem::path home_declaration(const std::filesystem::path& home) { return home / "xlings.toml"; }

bool is_home_environment(const std::filesystem::path& dir) {
    const auto parent = dir.parent_path();
    if (parent.filename() != "subos") return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(parent.parent_path() / ".xlings.json", ec);
}

std::string Scope::id() const {
    return is_project() ? "project:" + project.string() : "home:" + name;
}

std::string shell_environment(const Ask& ask) {
    if (!ask.subos.empty()) return ask.subos;
    if (!ask.active_env.empty()) return ask.active_env;
    // Inside a Luban system "this environment" is the system itself, in a sandbox and a machine
    // alike: the home's activeSubos is its owner's choice on the host.
    if (!ask.root_instance.empty()) return ask.root_instance;
    return ask.home_active;
}

Scope resolve(const Ask& ask) {
    // --subos wins over everything, a project included: a command that must act on an environment
    // it just made (`subos new --runtime`) says it this way.
    if (ask.subos.empty() && !ask.global && ask.project) {
        const ProjectPlace place{ask.project->root};
        return {
            .kind = Scope::Kind::Project,
            .name = ask.project->local,
            .dir = place.environment(ask.project->local),
            .project = ask.project->root,
            .declares = ask.project->declares,
            .base = ask.project->base,
        };
    }
    const auto name = shell_environment(ask);
    const auto dir = subos::HomeView{ask.home}.instance(name);
    return {.kind = Scope::Kind::Home, .name = name, .dir = dir, .declares = environment_declaration(dir)};
}

std::vector<Layer> chain(const Scope& scope, const Ask& ask) {
    const subos::HomeView home{ask.home};
    if (!scope.is_project())
        return {{.role = Layer::Role::Environment, .name = scope.name, .dir = scope.dir, .declares = scope.declares, .written = true}};
    std::vector<Layer> layers{{.role = Layer::Role::Project, .name = scope.name, .dir = scope.dir, .declares = scope.declares, .written = true}};
    const auto base = [&](const std::string& name) {
        const auto dir = home.instance(name);
        layers.push_back({.role = Layer::Role::Base, .name = name, .dir = dir, .declares = environment_declaration(dir)});
    };
    switch (scope.base.kind) {
    case Base::Kind::None:
        break;
    case Base::Kind::Named:
        base(scope.base.name);
        break;
    case Base::Kind::Shell: {
        auto shell = ask;
        shell.project.reset();
        base(shell_environment(shell));
        break;
    }
    }
    return layers;
}

}  // namespace xlings::view
