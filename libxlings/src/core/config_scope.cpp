module xlings.core.config;

// Config, the part that is the scope (design 2026-12-11 §5.2, §5.3): which project a command stands
// in and what it declares, the layers under it and their order, where a scope's selections are
// written, and the projects this home knows. The rest of Config is config.cpp.

import std;
import xlings.core.state.selection;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import xlings.core.utils;
import xlings.core.home;
import xlings.core.home_identity;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.lock;
import xlings.core.home_config;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import luban.subos.situation;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.platform.target;
import mcpplibs.xpkg.platform;
import mcpplibs.xpkg.format;
import xlings.core.system;
import xlings.core.platforms;

namespace xlings {

namespace {

// A stated order of platforms with the machine's own by its name; what is stated and nothing starts is passed over when a
// package is taken, not here.
std::vector<std::string> taken_from_(std::span<const std::string> declared) {
    return mcpplibs::xpkg::platform::effective_order(declared, platforms::own(), [](std::string_view) { return true; });
}

}  // namespace

using detail_::file_stat_;

[[nodiscard]] bool Config::acts_on_project_() const {
    return hasProjectConfig_ && !forceGlobalScope_ && (activeSubosOverride_.empty() || activeSubosOverride_ == projectVariant_);
}

[[nodiscard]] bool Config::names_project_subos(std::string_view name) {
    const auto& self = instance_();
    if (!self.hasProjectConfig_ || self.forceGlobalScope_ || name.empty()) return false;
    if (!self.projectVariant_.empty() && name == self.projectVariant_) return true;
    if (self.projectSubosMode_ == ProjectSubosMode::Named) return name == self.projectSubosName_;
    if (self.projectSubosMode_ == ProjectSubosMode::Anonymous) return name == "_";
    return false;
}

[[nodiscard]] std::optional<std::string> Config::absent_named_subos() {
    const auto& self = instance_();
    if (self.acts_on_project_()) return std::nullopt;
    const auto scope = self.resolve_subos_scope_();
    if (scope.name.empty() || scope.name == "default") return std::nullopt;
    // Inside a Luban system the scope is the system itself, named by the
    // root: not a name somebody typed, and its first install lays it out.
    if (scope.name == self.root_instance_name_()) return std::nullopt;
    std::error_code ec;
    if (std::filesystem::is_directory(scope.root, ec)) return std::nullopt;
    return scope.name;
}

[[nodiscard]] view::Ask Config::scope_ask_() const {
    view::Ask ask{
        .home = paths_.homeDir,
        // An explicit override wins over everything, a project included: a command that must act
        // on a subos it just created (`subos new --runtime` installing what it declared).
        .subos = activeSubosOverride_,
        .global = forceGlobalScope_,
        .active_env = utils::get_env_or_default("XLINGS_ACTIVE_SUBOS"),
        // Inside a Luban system "this subos" is the system itself, in a sandbox and a machine
        // alike (design 2026-10-16 L §9): the root names itself with XLINGS_ROOT_INSTANCE, which a
        // sandbox's session and a machine's init both carry. The home's own activeSubos is its
        // owner's choice on the host -- `default` for a system made in the owner's prefix -- and
        // a shim that read it said "vim is not installed in this subos (default)" in a machine
        // whose generation had just placed vim. A user's own home is not the system's.
        .home_active = globalActiveSubos_,
    };
    // Read only when it is asked (it may read the root's record).
    if (ask.subos.empty() && ask.active_env.empty()) ask.root_instance = root_instance_name_();
    if (hasProjectConfig_)
        ask.project = view::FoundProject{
            .root = projectDir_,
            .declares = projectDeclaration_,
            .base = projectBase_,
            .local = projectSubosName_.empty() ? std::string("_") : projectSubosName_,
            .variant = projectVariant_,
            .state = projectState_,
        };
    return ask;
}

[[nodiscard]] SubosScope Config::resolve_subos_scope_() const {
    const auto ask = scope_ask_();
    const auto scope = view::resolve(ask);
    if (!scope.is_project()) return {scope.name, scope.dir};
    const auto base = scope.base.kind == view::Base::Kind::None ? std::string("none") : view::shell_environment(ask);
    return {scope.name, scope.dir, scope.project, base};
}

std::string Config::told_project_() const {
    return forceGlobalScope_ ? withheldProject_ : utils::get_env_or_default("XLINGS_PROJECT_DIR");
}

void Config::tell_project_(const std::string& dir) {
    withheldProject_ = forceGlobalScope_ ? dir : std::string{};
    if (forceGlobalScope_)  xlings::utils::unset_env("XLINGS_PROJECT_DIR");
    else if (!dir.empty())  xlings::utils::set_env("XLINGS_PROJECT_DIR", dir);
}

void Config::load_project_config_from_dir_(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    // The declaration: xlings.toml when the directory has one (XT-1); a .xlings.json beside it is
    // then not read as one (XT-25). Else the .xlings.json a person wrote (XT-26).
    nlohmann::json json;
    std::error_code tec;
    // A SubOS of the project beside its default, selected by --subos or by the shell that entered it (D123).
    // The shell's choice (XLINGS_PROJECT_SUBOS) is for the project that shell entered, not for another one it walks into.
    std::string variant;
    const auto enteredProject = told_project_();
    const auto entered = !enteredProject.empty() && fs::path(enteredProject).lexically_normal() == dir.lexically_normal()
                             ? utils::get_env_or_default("XLINGS_PROJECT_SUBOS") : std::string{};
    // A named declaration `xlings.<name>.toml` is that SubOS of the project.
    std::string named;
    if (!explicitDeclaration_.empty() && explicitDeclaration_.parent_path().lexically_normal() == dir.lexically_normal()) {
        const auto file = explicitDeclaration_.filename().string();
        if (file.starts_with("xlings.") && file.ends_with(".toml") && file != "xlings.toml")
            named = file.substr(7, file.size() - 7 - 5);
    }
    if (const auto wanted = !named.empty() ? named : !activeSubosOverride_.empty() ? activeSubosOverride_ : entered;
        view::valid_variant_name(wanted) && fs::is_regular_file(view::declaration_file(dir, wanted), tec))
        variant = wanted;
    projectVariant_ = variant;
    if (const auto toml = view::declaration_file(dir, variant); fs::is_regular_file(toml, tec)) {
        log::debug("config: loading project declaration from {}", toml.string());
        auto declared = view::compose(toml);
        if (!declared) {
            // Never read as empty (XT-24): the project is this directory, and what acts on it
            // stops with why.
            projectDir_ = dir;
            hasProjectConfig_ = true;
            projectDeclaration_ = toml;
            projectFailure_ = declared.error();
            projectSubosMode_ = ProjectSubosMode::Anonymous;
            tell_project_(dir.string());
            return;
        }
        json = std::move(declared->settings);
        projectFiles_ = std::move(declared->files);
        // A program the declaration does not name resolves from the shell's environment, marked ambient;
        // a declared policy or XLINGS_CLOSED=1 closes that (D121).
        projectBase_ = json.contains("policy") || utils::get_env_or_default("XLINGS_CLOSED") == "1"
                           ? view::Base{.kind = view::Base::Kind::None} : view::Base{};
        projectName_ = declared->declaration.subos ? declared->declaration.subos->name : std::string{};
        // A variant that names no SubOS of its own is `<project>-<variant>` (D123: app-ci), the project named as its file says.
        if (!variant.empty() && projectName_.empty()) {
            auto project = dir.filename().string();
            if (const auto stated = view::read(view::declaration_file(dir)); stated && stated->subos && !stated->subos->name.empty()) project = stated->subos->name;
            projectName_ = project + "-" + variant;
        }
        projectDeclaredEnvs_ = json.value("envs", nlohmann::json::object());
        projectDeclaredRunners_.clear();
        if (const auto r = json.find("runners"); r != json.end() && r->is_object())
            for (auto it = r->begin(); it != r->end(); ++it)
                if (it.value().is_string()) projectDeclaredRunners_[it.key()] = it.value().get<std::string>();
        projectDeclaredPlatforms_ = json.value("platforms", std::vector<std::string>{});
        projectDeclaredBindings_.clear();
        if (const auto r = json.find("bindings"); r != json.end() && r->is_object())
            for (auto it = r->begin(); it != r->end(); ++it)
                if (it.value().is_string()) projectDeclaredBindings_[it.key()] = it.value().get<std::string>();
        projectDeclaration_ = toml;
    } else {
        auto cfg = view::ProjectPlace{dir}.legacy_declaration();
        log::debug("config: loading project config from {}", cfg.string());
        try {
            json = nlohmann::json::parse(luban::platform::read_file_to_string(cfg.string()), nullptr, false);
        } catch (...) {
            return;
        }
        if (json.is_discarded() || !json.is_object()) return;
        projectDeclaration_ = cfg;
    }
    try {
        {
            projectDir_ = dir;
            hasProjectConfig_ = true;
            // Export project dir so child processes (shims, os.execute)
            // can find project workspace even when CWD changes.
            tell_project_(dir.string());
            // Project-level mirror/lang override global
            if (json.contains("mirror") && json["mirror"].is_string()) {
                mirror_ = json["mirror"].get<std::string>();
                mirrorDeclaredAbove_ = true;
            }
            if (json.contains("lang") && json["lang"].is_string())
                lang_ = json["lang"].get<std::string>();
            // Project overrides global, same as mirror/lang: a repo may ship
            // its own colours, and `theme` is a path reference so it can point
            // at a file inside the checkout.
            load_ui_prefs_from_json_(json);
            if (json.contains("workspace") && json["workspace"].is_object()) {
                const auto order = taken_from_(json.value("platforms", std::vector<std::string>{}));
                projectWorkspace_ = xvm::workspace_from_json(json["workspace"], order);
                projectDeclares_ = xvm::declared_packages(json["workspace"], order);
            }
            projectIndexRepos_ = parse_index_repos_json(json, mirror_);
            load_resource_servers_from_json_(json, projectResourceServers_);
            if (auto v = resolve_index_base_(json, mirror_); !v.empty())
                projectIndexBases_ = std::move(v);   // project overrides global
            // A local environment of its own is the person's .xlings.json's `subos` (XT-26): it resolves
            // nothing from the shell's environment, as XLINGS_CLOSED=1 asks of every project (D121).
            if (projectDeclaration_.filename() == ".xlings.json") projectSubosName_ = load_project_subos_name_(json);
            if (!projectSubosName_.empty() || utils::get_env_or_default("XLINGS_CLOSED") == "1")
                projectBase_ = {.kind = view::Base::Kind::None};

            auto projectStatePath = project_state_path_();
            nlohmann::json projectStateJson;
            bool hasProjectStateJson = false;
            if (!projectStatePath.empty() && fs::exists(projectStatePath)) {
                try {
                    auto stateContent = luban::platform::read_file_to_string(projectStatePath.string());
                    projectStateJson = nlohmann::json::parse(stateContent, nullptr, false);
                    hasProjectStateJson = !projectStateJson.is_discarded() && projectStateJson.is_object();
                } catch (...) {
                    hasProjectStateJson = false;
                }
            }

            if (hasProjectStateJson && projectStateJson.contains("versions") &&
                projectStateJson["versions"].is_object()) {
                projectVersions_ = xvm::versions_from_record(projectStateJson["versions"], paths_.homeDir.string());
            } else if (json.contains("versions") && json["versions"].is_object()) {
                projectVersions_ = xvm::versions_from_record(json["versions"], paths_.homeDir.string());
            }

            if (!projectSubosName_.empty()) {
                projectSubosMode_ = ProjectSubosMode::Named;
                auto sws = load_workspace_from_file_(project_subos_dir_() / ".xlings.json");
                projectSubosWorkspace_ = std::move(sws.active);
                projectSubosInstalled_ = std::move(sws.installed);
                projectSubosConfigured_ = std::move(sws.configured);
                projectSubosHostFacts_ = std::move(sws.hostFacts);
                projectSubosAliases_ = std::move(sws.aliases);
            } else {
                projectSubosMode_ = ProjectSubosMode::Anonymous;
                if (hasProjectStateJson && projectStateJson.contains("workspace") &&
                    projectStateJson["workspace"].is_object()) {
                    auto sws = xvm::subos_workspace_from_json(projectStateJson["workspace"]);
                    projectSubosWorkspace_ = std::move(sws.active);
                    projectSubosInstalled_ = std::move(sws.installed);
                    projectSubosConfigured_ = xvm::configured_from_json(projectStateJson);
                    projectSubosHostFacts_ = xvm::subos_host_facts_from_json(projectStateJson);
                    projectSubosAliases_ = xvm::subos_aliases_from_json(projectStateJson);
                } else {
                    auto sws = load_workspace_from_file_(project_subos_dir_() / ".xlings.json");
                    projectSubosWorkspace_ = std::move(sws.active);
                    projectSubosInstalled_ = std::move(sws.installed);
                    projectSubosConfigured_ = std::move(sws.configured);
                    projectSubosHostFacts_ = std::move(sws.hostFacts);
                    projectSubosAliases_ = std::move(sws.aliases);
                }
            }
        }
    } catch (...) {}
}

std::filesystem::path Config::project_to_act_on_() const {
    namespace fs = std::filesystem;
    // A project scope a program named: its declaration and its state, never the walk below.
    if (!explicitDeclaration_.empty()) return explicitDeclaration_.parent_path();
    // A program that holds the home as a library names a project's scope (libxlings::Home::project)
    // or the home's (Home::scope), and the home's is the home's wherever the program stands: the
    // working directory and XLINGS_PROJECT_DIR are the command line's inference, never a library
    // call's (mcpp#1115 W2b: mcpp, building a project beneath a checkout that declares one, installed
    // into the checkout's project and took its indexes).
    if (utils::environment_embedded()) return {};

    std::error_code ec;
    const fs::path startDir = fs::current_path(ec);
    if (ec) return {};

    // Walk cwd → root, looking for an `xlings.toml` (or a `.xlings.json`) that activates project
    // mode. A file with `projectScope: false` is "deps-manifest only" — it
    // declares deps for `xlings install` but does NOT mean its directory is
    // a project root (e.g. xlings's own repo uses this to install build
    // deps without making the repo look like a user project to nested
    // commands). It is passed over, never the end of the walk: that would hide the real project from
    // any subprocess whose cwd traversal happens to hit such a file before reaching it. With no real
    // project in the rest of the walk, the env-var fallback below picks it up (the parent xlings
    // exports XLINGS_PROJECT_DIR whenever it loads a real project, so subprocesses can recover the
    // intended project context even when their cwd is outside the project tree).
    // 0.4.20+: xlings-home boundary detection.
    //
    // A directory that contains BOTH `.xlings.json` and a `subos/`
    // sibling directory is an xlings home (ours or some other one) —
    // never a user project. Project layouts have their state under
    // `.xlings/subos/`, NOT a bare `subos/` at the same level as
    // the manifest. Stop walking at any such boundary.
    //
    // Without this, a nested xlings home (e.g. mcpp packaged under
    // ~/.xlings/data/xpkgs/<repo>-x-mcpp/<ver>/registry/, where the
    // inner xlings sets XLINGS_HOME to the registry dir) would see
    // its CWD walk skip the inner home (homeNorm match), continue
    // upward through the package layers, and ultimately mis-load the
    // OUTER ~/.xlings/.xlings.json as if it were a user project root.
    // That polluted projectDir_ with the outer home and routed every
    // subsequent install/shim/workspace path into a phantom
    // ~/.xlings/.xlings/{subos,data,...} tree disjoint from where
    // mcpp's recipe actually puts its files.
    //
    // The boundary check subsumes the previous `curNorm != homeNorm`
    // gate: our own home also matches the signature, so the break
    // covers it. Any directory that "looks like" an xlings home
    // (regardless of whose) terminates the project walk.
    // An environment of a home (<home>/subos/<n>) is inside one: its xlings.toml is the
    // environment's (XT-3), never a project's.
    const auto looks_like_xlings_home = [](const fs::path& dir) {
        std::error_code lec;
        return fs::is_directory(luban::subos::HomeView{dir}.subos_root(), lec) || home_identity::is_subos_of_a_home(dir);
    };
    // A project is a directory with xlings.toml, or (XT-26) a person's .xlings.json (XT-1).
    const auto declares = [&](const fs::path& dir) {
        const view::ProjectPlace place{dir};
        return fs::is_regular_file(place.declaration(), ec) || fs::is_regular_file(place.legacy_declaration(), ec);
    };
    const auto only_dependencies = [&](const fs::path& dir) {
        const view::ProjectPlace place{dir};
        if (fs::is_regular_file(place.declaration(), ec)) return false;
        const auto cfg = place.legacy_declaration();
        nlohmann::json json;
        try {
            json = nlohmann::json::parse(luban::platform::read_file_to_string(cfg.string()), nullptr, false);
        } catch (...) {
            return true;   // it declares nothing that can be read
        }
        if (!json.is_object()) return true;
        const auto scope = json.find("projectScope");
        const bool none = scope != json.end() && scope->is_boolean() && !scope->get<bool>();
        if (none) log::debug("config: skipping {} (projectScope=false)", cfg.string());
        return none;
    };
    for (auto cur = startDir; !cur.empty();) {
        if (declares(cur)) {
            if (looks_like_xlings_home(cur)) break;   // hit an xlings home — never project
            if (!only_dependencies(cur)) return cur;
        }
        const auto parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }

    // XLINGS_PROJECT_DIR as a last resort, with the same boundary: a variable that names any xlings home
    // (ours or a different one) is refused, since project mode would derive paths that do not match the
    // home's actual layout.
    const fs::path told = told_project_();
    if (!told.empty() && declares(told) && !looks_like_xlings_home(told) && !only_dependencies(told)) return told;
    return {};
}

void Config::load_project_config_() {
    // Found afresh each time (reload_state after a project was brought forward reads it again).
    hasProjectConfig_ = false;
    projectDir_.clear();
    projectDeclaration_.clear();
    projectFailure_ = {};
    projectBase_ = {};
    projectName_.clear();
    projectVariant_.clear();
    projectFiles_.clear();
    projectDeclaredEnvs_ = nlohmann::json::object();
    projectSubosName_.clear();
    projectSubosMode_ = ProjectSubosMode::None;
    environmentDeclarations_.clear();
    projectWorkspace_.clear();
    projectDeclares_.clear();
    projectVersions_.clear();
    projectSubosWorkspace_.clear();
    projectSubosInstalled_.clear();
    projectSubosConfigured_.clear();
    projectSubosHostFacts_.clear();
    projectSubosAliases_.clear();
    projectIndexRepos_.clear();
    projectResourceServers_.clear();
    projectState_.clear();

    if (!explicitDeclaration_.empty()) projectState_ = explicitState_;
    if (const auto dir = project_to_act_on_(); !dir.empty()) load_project_config_from_dir_(dir);
}

[[nodiscard]] const std::filesystem::path& Config::project_dir() {
    return instance_().projectDir_;
}

bool Config::select_project_variant(std::string_view name) {
    auto& self = instance_();
    if (!self.hasProjectConfig_ || self.forceGlobalScope_ || !view::valid_variant_name(name)) return false;
    if (self.projectVariant_ == name) return true;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(view::declaration_file(self.projectDir_, name), ec)) return false;
    // Children (a recipe that runs xlings) act on the same SubOS of the project.
    xlings::utils::set_env("XLINGS_PROJECT_SUBOS", std::string(name));
    (void)set_active_subos_override(std::string(name));
    return self.projectVariant_ == name;
}

[[nodiscard]] const std::string& Config::project_variant() {
    return instance_().projectVariant_;
}

[[nodiscard]] const std::vector<std::filesystem::path>& Config::project_files() {
    return instance_().projectFiles_;
}

[[nodiscard]] ProjectSubosMode Config::project_subos_mode() {
    return instance_().projectSubosMode_;
}

[[nodiscard]] const std::string& Config::project_subos_name() {
    return instance_().projectSubosName_;
}

namespace {

// A declaration's value names the version it selects: `^16` is the highest installed version that meets it,
// `1.0.0` is the record kept as `fixture:1.0.0` (design 2026-12-15 D116). What nothing installed meets stays as
// written, so a declared version that is not installed is told as that.
// Where a program is here of several platforms, a version that names none is the one selected (`selections`, the last one
// over the others), or else the first of the scope's order: a declaration says which version, and a `use` which platform.
xvm::Workspace selecting_(xvm::Workspace ws, std::initializer_list<const xvm::Workspace*> selections) {
    const auto& db = Config::versions_view();
    for (auto& [program, value] : ws) {
        if (value.empty()) continue;
        const auto* info = xvm::get_vinfo(db, program);
        if (!info) continue;
        const auto platform_of = [](const std::string& key) { return platforms::split(xvm::strip_namespace(key)).platform; };
        const bool several = std::ranges::any_of(info->versions, [&](const auto& one) { return platforms::foreign(platform_of(one.first)); });
        std::string selected;
        if (several)
            for (const auto* under : selections)
                if (const auto it = under->find(program); it != under->end() && info->versions.contains(it->second)) selected = it->second;
        if (info->versions.contains(value) && (!several || value == selected || !platform_of(value).empty())) continue;
        std::vector<std::string> order;
        if (several) order = selected.empty() ? Config::platforms() : Config::platforms_for(platform_of(selected));
        if (const auto chosen = xvm::match_version(db, program, value, order); !chosen.empty()) value = chosen;
    }
    return ws;
}

}  // namespace

[[nodiscard]] xvm::Workspace Config::effective_workspace() {
    auto& self = instance_();
    self.ensure_global_workspace_();
    // `-g` means "act on the home, not on this project" -- and that has to
    // include which workspace is authoritative, not only which directory
    // the artifacts land in. Honoring it for paths alone is how
    // `install -g` wrote a shim into the home's subos while `remove -g`
    // asked the project's workspace whether the package was there, got
    // "no", and stopped: the same package, present and absent at once,
    // depending on which half of the scope you read.
    if (!self.acts_on_project_()) {
        // The environment's selections, its declaration over them (XT-3, XT-5).
        const auto env = self.environment_layer_();
        if (!env) return self.globalWorkspace_;
        return selecting_(merged_workspace(self.globalWorkspace_, self.environment_choices_(env->dir), {},
                                           ProjectSubosMode::Anonymous), {&self.globalWorkspace_});
    }
    const auto& base = self.project_base_layer_();
    return selecting_(merged_workspace(base,
                                       self.projectWorkspace_,
                                       self.projectSubosWorkspace_,
                                       self.projectSubosMode_), {&base, &self.projectSubosWorkspace_});
}

[[nodiscard]] xvm::Workspace Config::own_workspace() {
    auto& self = instance_();
    self.ensure_global_workspace_();
    if (!self.acts_on_project_()) return effective_workspace();
    return selecting_(merged_workspace({}, self.projectWorkspace_, self.projectSubosWorkspace_, self.projectSubosMode_), {&self.projectSubosWorkspace_});
}

[[nodiscard]] xvm::Workspace Config::selected_workspace() {
    auto& self = instance_();
    self.ensure_global_workspace_();
    if (self.acts_on_project_()) return effective_workspace();
    return self.globalWorkspace_;
}

[[nodiscard]] Config::VersionOrigin Config::version_origin(const std::string& target) {
    auto& self = instance_();
    self.ensure_global_workspace_();

    const auto claims = [&](const xvm::Workspace& ws) {
        auto it = ws.find(target);
        return it != ws.end() && !it->second.empty();
    };

    const auto project = [&] {
        return "project " + (project_name().empty() ? project_dir().filename().string() : project_name());
    };
    const auto environment = [&] { return "subos " + self.environment_layer_()->name; };

    // Walk the layers in the order `merged_workspace` resolves them, LAST
    // writer first: whoever the merge would let win is the one to name. Asking
    // in the other order names a layer that is being overridden, which is
    // worse than saying nothing -- it sends the user to edit a file that is
    // not in control.
    if (self.acts_on_project_()) {
        if (claims(self.projectWorkspace_)) {
            // The project manifest is the layer users actually hand-edit, so
            // name the field too -- "which file" is half an answer when the
            // file has a dozen keys.
            //
            // Rendered relative to the project root, not absolutely: the
            // absolute form of a scratch checkout runs past 100 columns on its
            // own, and the reader is standing in that directory. `display_path`
            // is the wrong tool here -- it abbreviates against XLINGS_HOME,
            // which a project directory is not under.
            return { self.projectDeclaration_.filename() == "xlings.toml"
                         ? "./xlings.toml  ->  [dependencies] " + target
                         : "./.xlings.json  ->  workspace." + target,
                     true, "this project", false, project() };
        }
        if (claims(self.projectSubosWorkspace_)) {
            // NOT `fromDeclaration`: a bare `xlings install` does not read
            // this file, so offering it as the fix would exit 0 and change
            // nothing here.
            return { display_path(self.project_subos_dir_() / ".xlings.json"),
                     false, {}, false, project() };
        }
        // What a program the project does not declare resolves from (D121): closed, nothing; else the shell's environment, ambient.
        if (self.projectBase_.kind == view::Base::Kind::None) return {};
        // The base's declaration, then its selections. Not `fromDeclaration`: a bare `xlings
        // install` here installs the project's, not the base's.
        if (const auto env = self.environment_layer_()) {
            if (claims(self.environment_choices_(env->dir)))
                return { display_path(self.environment_declaration_(env->dir).file) + "  ->  [dependencies] " + target, false, {}, true, environment() };
        }
        if (claims(self.project_base_layer_()))
            return { display_path(self.environment_layer_()->dir / ".xlings.json"), false, {}, true, environment() };
        return {};
    } else if (const auto env = self.environment_layer_()) {
        // The environment's declaration: a bare `xlings install` outside a project installs it.
        if (claims(self.environment_choices_(env->dir)))
            return { display_path(self.environment_declaration_(env->dir).file) + "  ->  [dependencies] " + target, true, "this SubOS", false, environment() };
    }
    if (claims(self.globalWorkspace_)) {
        // The global workspace lives in the ACTIVE SUBOS's file, not in
        // `~/.xlings.json` -- naming the latter would send the user to a file
        // that does not contain the pin.
        //
        // Reachable WITH a project config present: the project may declare
        // other packages and say nothing about this one. That is why the flag
        // below cannot be `hasProjectConfig_`.
        return { display_path(self.paths_.subosDir / ".xlings.json"), false, {}, self.acts_on_project_(),
                 "subos " + self.paths_.subosDir.filename().string() };
    }
    return {};
}

[[nodiscard]] const xvm::Workspace& Config::workspace() {
    auto& self = instance_();
    if (!self.acts_on_project_()) {
        self.ensure_global_workspace_();
        return self.globalWorkspace_;
    }
    if (self.projectSubosMode_ == ProjectSubosMode::Named ||
        self.projectSubosMode_ == ProjectSubosMode::Anonymous) return self.projectSubosWorkspace_;
    return self.projectWorkspace_;
}

[[nodiscard]] xvm::Workspace& Config::workspace_mut() {
    auto& self = instance_();
    if (!self.acts_on_project_()) {
        self.ensure_global_workspace_();
        return self.globalWorkspace_;
    }
    if (self.projectSubosMode_ == ProjectSubosMode::Named ||
        self.projectSubosMode_ == ProjectSubosMode::Anonymous) return self.projectSubosWorkspace_;
    return self.projectWorkspace_;
}

[[nodiscard]] const xvm::WorkspaceInstalled& Config::workspace_installed() {
    auto& self = instance_();
    if (!self.acts_on_project_()) {
        self.ensure_global_workspace_();
        return self.globalInstalled_;
    }
    if (self.projectSubosMode_ == ProjectSubosMode::Named ||
        self.projectSubosMode_ == ProjectSubosMode::Anonymous) return self.projectSubosInstalled_;
    self.ensure_global_workspace_();
    return self.globalInstalled_;
}

[[nodiscard]] xvm::WorkspaceInstalled& Config::workspace_installed_mut() {
    auto& self = instance_();
    if (!self.acts_on_project_()) {
        self.ensure_global_workspace_();
        return self.globalInstalled_;
    }
    if (self.projectSubosMode_ == ProjectSubosMode::Named ||
        self.projectSubosMode_ == ProjectSubosMode::Anonymous) return self.projectSubosInstalled_;
    self.ensure_global_workspace_();
    return self.globalInstalled_;
}

[[nodiscard]] bool Config::has_project_config() { return instance_().hasProjectConfig_; }

[[nodiscard]] const std::filesystem::path& Config::project_declaration() { return instance_().projectDeclaration_; }

[[nodiscard]] bool Config::project_declaration_legacy() {
    return instance_().projectDeclaration_.filename() == ".xlings.json";
}

[[nodiscard]] const view::Base& Config::project_base() { return instance_().projectBase_; }

void Config::set_declaring(std::map<std::string, std::string> pending) { instance_().declaring_ = std::move(pending); }

[[nodiscard]] const nlohmann::json& Config::project_declared_envs() { return instance_().projectDeclaredEnvs_; }

[[nodiscard]] const std::string& Config::project_name() { return instance_().projectName_; }

[[nodiscard]] std::optional<std::string> Config::declared_version(std::string_view target) {
    auto& self = instance_();
    const xvm::Workspace* declared = nullptr;
    if (self.acts_on_project_()) {
        declared = &self.projectWorkspace_;
    } else if (const auto env = self.environment_layer_()) {
        declared = &self.environment_declaration_(env->dir).workspace;
    }
    if (const auto pending = self.declaring_.find(std::string(target)); pending != self.declaring_.end())
        return pending->second.empty() ? std::nullopt : std::optional<std::string>(pending->second);
    if (!declared) return std::nullopt;
    const auto it = declared->find(std::string(target));
    if (it == declared->end() || it->second.empty()) return std::nullopt;
    // The version is the one the declaration selects; the platform is its own where it states one, and none otherwise:
    // that of the release in use was chosen by the scope's order or by `use`.
    const auto ns = xvm::get_namespace(it->second);
    const auto version = xvm::strip_namespace(it->second);
    const auto written = declares(ns.empty() ? std::string(target) : ns + ":" + std::string(target)).value_or(it->second);
    const auto stated = platforms::split(xvm::strip_namespace(written)).platform;
    if (stated.empty() && platforms::word(version).empty()) return it->second;
    return xvm::make_ns_version(ns, platforms::with(platforms::bare(version), stated));
}

[[nodiscard]] std::optional<std::string> Config::declares(std::string_view package) {
    auto& self = instance_();
    const std::map<std::string, std::string>* declared = nullptr;
    if (self.acts_on_project_()) declared = &self.projectDeclares_;
    else if (const auto env = self.environment_layer_()) declared = &self.environment_declaration_(env->dir).packages;
    if (!declared) return std::nullopt;
    const auto it = declared->find(xvm::normalized_package(package));
    return it == declared->end() ? std::nullopt : std::optional<std::string>(it->second);
}

[[nodiscard]] std::map<std::string, std::string> Config::runners() {
    auto& self = instance_();
    std::map<std::string, std::string> out;
    if (const auto system = system_environment_(); !system.empty()) out = self.environment_declaration_(system).runners;
    if (const auto r = self.homeDeclared_.find("runners"); r != self.homeDeclared_.end() && r->is_object())
        for (auto it = r->begin(); it != r->end(); ++it)
            if (it.value().is_string()) out[it.key()] = it.value().get<std::string>();
    if (const auto env = self.environment_layer_())
        for (const auto& [format, runner] : self.environment_declaration_(env->dir).runners) out[format] = runner;
    if (self.acts_on_project_())
        for (const auto& [format, runner] : self.projectDeclaredRunners_) out[format] = runner;
    return out;
}

[[nodiscard]] bool Config::starts(std::string_view platform) {
    namespace xp = mcpplibs::xpkg::platform;
    if (!platforms::foreign(platform)) return true;
    const auto system = Config::system();
    const auto format = xp::format_of(platform, system.arch);
    // A home for another machine: what starts a program there is asked there. An image has a loader on every system.
    if (Config::foreign_system() || format == mcpplibs::xpkg::format::kOk) return true;
    for (const auto& [stated, runner] : Config::runners())
        if (mcpplibs::xpkg::format::canonical(stated) == format) return true;
    for (const auto& [target, info] : Config::versions_view())
        for (const auto& [key, data] : info.versions)
            for (const auto& [runs, command] : data.runs)
                if (mcpplibs::xpkg::format::canonical(runs) == format) return true;
    return false;
}

// The environment of the Luban system a person's own home is a view of; empty: there is none below this home.
[[nodiscard]] std::filesystem::path Config::system_environment_() {
    const auto name = system_scope();
    return name.empty() ? std::filesystem::path{} : luban::subos::HomeView{instance_().paths_.systemLayer}.instance(name);
}

// What an environment states, else what the system it is a view of does: a person's own home in a Luban system takes its
// packages in the system's order, which that file says once for everyone.
[[nodiscard]] std::vector<std::string> Config::declared_platforms_of_(const std::filesystem::path& environment) {
    auto& self = instance_();
    if (const auto& own = self.environment_declaration_(environment).platforms; !own.empty()) return own;
    const auto system = system_environment_();
    return system.empty() ? std::vector<std::string>{} : self.environment_declaration_(system).platforms;
}

[[nodiscard]] std::vector<std::string> Config::declared_platforms() {
    auto& self = instance_();
    if (self.acts_on_project_() && !self.projectDeclaredPlatforms_.empty()) return self.projectDeclaredPlatforms_;
    const auto env = self.environment_layer_();
    return env ? declared_platforms_of_(env->dir) : std::vector<std::string>{};
}

[[nodiscard]] std::vector<std::string> Config::platforms() {
    return mcpplibs::xpkg::platform::effective_order(declared_platforms(), platforms::own(), [](std::string_view p) { return Config::starts(p); });
}

[[nodiscard]] std::vector<std::string> Config::platforms_of(const std::filesystem::path& environment) {
    return mcpplibs::xpkg::platform::effective_order(declared_platforms_of_(environment), platforms::own(),
                                                     [](std::string_view p) { return Config::starts(p); });
}

[[nodiscard]] platforms::Here Config::here() {
    const auto order = platforms();
    const bool stated = Config::foreign_system() || platforms::own() == mcpplibs::xpkg::platform::kOpenkal;
    return {stated ? Config::system().str() : luban::platform::host().str(), order};
}

[[nodiscard]] std::vector<std::string> Config::platforms_for(std::string_view platform) {
    std::vector<std::string> out{platforms::named(platform)};
    for (auto& one : Config::platforms())
        if (one != out.front()) out.push_back(std::move(one));
    return out;
}

[[nodiscard]] std::map<std::string, std::string> Config::bindings() {
    auto& self = instance_();
    std::map<std::string, std::string> out;
    const auto take = [&](const nlohmann::json& table) {
        if (table.is_object())
            for (auto it = table.begin(); it != table.end(); ++it)
                if (it.value().is_string()) out[it.key()] = it.value().get<std::string>();
    };
    if (const auto r = self.homeDeclared_.find("bindings"); r != self.homeDeclared_.end()) take(*r);
    if (const auto env = self.environment_layer_())
        for (const auto& [key, how] : self.environment_declaration_(env->dir).bindings) out[key] = how;
    if (self.acts_on_project_())
        for (const auto& [key, how] : self.projectDeclaredBindings_) out[key] = how;
    return out;
}

[[nodiscard]] const std::string& Config::project_declaration_error() { return instance_().projectFailure_.message; }

[[nodiscard]] const view::ReadError& Config::project_declaration_failure() { return instance_().projectFailure_; }

[[nodiscard]] std::optional<Config::DeclarationError> Config::environment_declaration_error(
    const std::optional<std::filesystem::path>& environment) {
    auto& self = instance_();
    std::filesystem::path dir;
    if (environment) {
        dir = *environment;
    } else if (const auto env = self.environment_layer_()) {
        dir = env->dir;
    } else {
        return std::nullopt;
    }
    const auto& d = self.environment_declaration_(dir);
    if (d.failure.message.empty()) return std::nullopt;
    return DeclarationError{d.file, d.failure.message, d.failure};
}

[[nodiscard]] const Config::EnvironmentDeclaration& Config::environment_declaration_(const std::filesystem::path& environment) {
    const auto key = environment.lexically_normal().string();
    if (const auto it = environmentDeclarations_.find(key); it != environmentDeclarations_.end()) return it->second;
    EnvironmentDeclaration out;
    std::error_code ec;
    if (const auto file = view::environment_declaration(environment); std::filesystem::is_regular_file(file, ec)) {
        out.file = file;
        if (auto d = view::read(file, view::Declares::Environment)) {
            out.platforms = d->settings.value("platforms", std::vector<std::string>{});
            const auto order = taken_from_(out.platforms);
            out.workspace = xvm::workspace_from_json(d->settings["workspace"], order);
            out.packages = xvm::declared_packages(d->settings["workspace"], order);
            if (const auto r = d->settings.find("runners"); r != d->settings.end() && r->is_object())
                for (auto it = r->begin(); it != r->end(); ++it)
                    if (it.value().is_string()) out.runners[it.key()] = it.value().get<std::string>();
            if (const auto b = d->settings.find("bindings"); b != d->settings.end() && b->is_object())
                for (auto it = b->begin(); it != b->end(); ++it)
                    if (it.value().is_string()) out.bindings[it.key()] = it.value().get<std::string>();
        }
        else
            out.failure = d.error();
    }
    return environmentDeclarations_.emplace(key, std::move(out)).first->second;
}

[[nodiscard]] std::optional<std::filesystem::path> Config::home_declares(std::string_view key) {
    const auto& self = instance_();
    if (!self.homeDeclared_.contains(std::string(key))) return std::nullopt;
    return self.homeDeclaration_;
}

[[nodiscard]] std::optional<Config::DeclarationError> Config::home_declaration_error() {
    const auto& self = instance_();
    if (self.homeFailure_.message.empty()) return std::nullopt;
    return DeclarationError{self.homeDeclaration_, self.homeFailure_.message, self.homeFailure_};
}

[[nodiscard]] std::vector<std::filesystem::path> Config::scope_files() {
    const auto& self = instance_();
    const auto ask = self.scope_ask_();
    std::vector<std::filesystem::path> files;
    for (const auto& layer : view::chain(view::resolve(ask), ask)) {
        if (!layer.declares.empty()) files.push_back(layer.declares);
        files.push_back(layer.dir / ".xlings.json");
    }
    return files;
}

[[nodiscard]] std::optional<view::Layer> Config::environment_layer_() const {
    const auto ask = scope_ask_();
    for (auto& layer : view::chain(view::resolve(ask), ask))
        if (layer.role != view::Layer::Role::Project) return layer;
    return std::nullopt;
}

// What an environment's declaration chooses where it runs. A system runs the generation in effect and nothing else
// (D342): its declaration says what a change is to bring, so a package that is declared and not in the generation is
// not in effect, and is not taken for one that runs.
[[nodiscard]] const xvm::Workspace& Config::environment_choices_(const std::filesystem::path& environment) {
    static const xvm::Workspace none;
    return luban::subos::rootfs::current(environment) ? none : environment_declaration_(environment).workspace;
}

// The layer under a project (D121): the shell's home environment, read and never written; none when closed.
[[nodiscard]] const xvm::Workspace& Config::project_base_layer_() {
    static const xvm::Workspace none;
    const auto base = environment_layer_();
    if (!base) return none;
    // The shell's environment: the one this process has read already.
    ensure_global_workspace_();
    const xvm::Workspace* selected = &globalWorkspace_;
    // Its selections, its declaration over them (XT-5).
    baseEffective_ = merged_workspace(*selected, environment_choices_(base->dir), {},
                                      ProjectSubosMode::Anonymous);
    return baseEffective_;
}

void Config::remember_known_projects_(const nlohmann::json& json,
                                      std::uintmax_t size,
                                      std::filesystem::file_time_type mtime) {
    KnownProjectsSnapshot_ snap;
    snap.valid = true;
    snap.size = size;
    snap.mtime = mtime;
    for (auto& project : known_projects_in(json)) {
        if (!project.state.empty()) snap.state.emplace(project.root, std::move(project.state));
        snap.lastSeen.emplace(std::move(project.root), std::move(project.lastSeen));
    }
    knownProjects_ = std::move(snap);
}

// Re-read the home config's `knownProjects` only when the file is not the one
// the snapshot was taken from. The stat is taken BEFORE the read: a write that
// lands between the two leaves new content under an old stat, and the next
// call re-reads -- the harmless direction. The opposite order would pair old
// content with a new stat and keep it.
void Config::refresh_known_projects_() {
    namespace fs = std::filesystem;
    auto configPath = paths_.homeDir / ".xlings.json";
    const auto before = file_stat_(configPath);
    if (!before) {
        knownProjects_ = {};
        return;
    }
    if (knownProjects_.valid && knownProjects_.size == before->first
        && knownProjects_.mtime == before->second) {
        return;
    }
    knownProjects_ = {};
    if (const auto config = home_config_capture(configPath, HomeCaptureMode::SkipVersions); config && config->ok)
        remember_known_projects_(config->json, before->first, before->second);
}

[[nodiscard]] std::vector<std::filesystem::path> Config::known_projects() {
    auto& self = instance_();
    self.refresh_known_projects_();
    std::vector<std::filesystem::path> out;
    out.reserve(self.knownProjects_.lastSeen.size());
    for (const auto& [key, _] : self.knownProjects_.lastSeen) out.push_back(key);
    std::ranges::sort(out);
    return out;
}

std::vector<view::ProjectPlace> Config::project_places() {
    std::vector<view::ProjectPlace> places;
    for (const auto& root : known_projects()) places.push_back(place_of(root));
    if (has_project_config() && !project_dir().empty()) places.push_back(place_of(project_dir()));
    return places;
}

view::ProjectPlace Config::place_of(const std::filesystem::path& root) {
    auto& self = instance_();
    const auto wanted = root.lexically_normal();
    if (!self.projectDir_.empty() && self.projectDir_.lexically_normal() == wanted)
        return {self.projectDir_, self.projectState_};
    self.refresh_known_projects_();
    if (const auto it = self.knownProjects_.state.find(wanted); it != self.knownProjects_.state.end())
        return {root, it->second};
    return {root};
}

void Config::use_project(const std::filesystem::path& declaration, const std::filesystem::path& state) {
    auto& self = instance_();
    std::error_code ec;
    self.explicitDeclaration_ = std::filesystem::absolute(declaration, ec).lexically_normal();
    self.explicitState_ = state.empty() ? std::filesystem::path{} : std::filesystem::absolute(state, ec).lexically_normal();
    self.load_project_config_();
    self.update_effective_paths_();
}

void Config::stop_project() {
    auto& self = instance_();
    if (self.explicitDeclaration_.empty()) return;
    self.explicitDeclaration_.clear();
    self.explicitState_.clear();
    self.load_project_config_();
    self.update_effective_paths_();
}

void Config::register_known_project(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    if (dir.empty()) return;

    // Absolute and normalised, because this key is what the rebuild reads a
    // state file from. A relative key recorded from one cwd names a different
    // directory read from another.
    std::error_code ec;
    auto key = fs::weakly_canonical(dir, ec);
    if (ec || key.empty()) key = fs::absolute(dir, ec);
    if (ec || key.empty()) return;

    std::string stamp;
    {
        auto now = std::chrono::system_clock::now();
        stamp = std::format("{:%FT%TZ}",
                            std::chrono::floor<std::chrono::seconds>(
                                std::chrono::time_point_cast<
                                    std::chrono::seconds>(now)));
    }

    // Written at most once a day per project. This runs on every routing-table
    // rebuild in project scope -- once per installed package -- and each write
    // is a read, parse and rewrite of the whole home config (3.6 MB on a
    // measured home) to move `lastSeen` forward by a few seconds. Nothing reads
    // `lastSeen`; a day's resolution is all it can carry anyway.
    auto& self = instance_();
    self.refresh_known_projects_();
    if (auto it = self.knownProjects_.lastSeen.find(key);
        it != self.knownProjects_.lastSeen.end()
        && it->second.size() >= 10 && stamp.size() >= 10
        && it->second.compare(0, 10, stamp, 0, 10) == 0) {
        return;
    }

    auto configPath = self.paths_.homeDir / ".xlings.json";
    nlohmann::json json = nlohmann::json::object();
    if (fs::exists(configPath)) {
        try {
            auto content = luban::platform::read_file_to_string(configPath.string());
            json = nlohmann::json::parse(content, nullptr, false);
            // Same refusal as record_client_version / mark_hint_seen: never
            // replace a document we could not parse. Trading an unregistered
            // project for a lost versions DB is not a trade.
            if (json.is_discarded() || !json.is_object()) return;
        } catch (...) { return; }
    }

    auto& projects = json["knownProjects"];
    if (!projects.is_object()) projects = nlohmann::json::object();
    nlohmann::json entry{{"lastSeen", stamp}};
    // A project whose state a program placed elsewhere names it: the rebuild reads its state there.
    if (!self.projectState_.empty() && fs::weakly_canonical(self.projectDir_, ec) == key)
        entry["state"] = fs::absolute(self.projectState_, ec).lexically_normal().string();
    projects[key.string()] = std::move(entry);

    luban::platform::write_string_to_file(configPath.string(), json.dump(2));
    // This runs right after save_versions in a project-scope install; keep
    // the versions DB trusted rather than demoting every reader until the
    // next install (no-op unless the DB mirrors what was just written).
    xlings::restamp_versions_db_if_equal(self.paths_.homeDir, json);
    if (const auto after = file_stat_(configPath)) {
        self.remember_known_projects_(json, after->first, after->second);
    }
}

void Config::forget_known_project(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    auto& self = instance_();
    auto configPath = self.paths_.homeDir / ".xlings.json";
    if (!fs::exists(configPath)) return;
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(luban::platform::read_file_to_string(configPath.string()), nullptr, false);
    } catch (...) { return; }
    // Never replace a document that could not be parsed (as register_known_project).
    if (json.is_discarded() || !json.is_object()) return;
    auto it = json.find("knownProjects");
    if (it == json.end() || !it->is_object() || !it->contains(dir.string())) return;
    it->erase(dir.string());
    luban::platform::write_string_to_file(configPath.string(), json.dump(2));
    xlings::restamp_versions_db_if_equal(self.paths_.homeDir, json);
    if (const auto after = file_stat_(configPath)) {
        self.remember_known_projects_(json, after->first, after->second);
    }
}

std::filesystem::path Config::workspace_config_path(bool createDirs) {
    namespace fs = std::filesystem;
    auto& self = instance_();
    bool useProject = self.acts_on_project_();

    const auto ensure_project_subos_dirs = [&](const fs::path& projSubosDir) {
        if (!createDirs) return;
        std::error_code ec;
        fs::create_directories(projSubosDir, ec);
        for (auto sub : {"bin", "lib", "usr", "generations"}) {
            fs::create_directories(projSubosDir / sub, ec);
        }
    };
    const auto ensure_project_home = [&] {
        if (!createDirs) return;
        auto projectHomeDir = self.project_home_dir_();
        if (projectHomeDir.empty()) return;
        std::error_code ec;
        fs::create_directories(projectHomeDir, ec);
    };

    if (useProject && self.projectSubosMode_ == ProjectSubosMode::Named) {
        auto projSubosDir = self.project_subos_dir_();
        ensure_project_subos_dirs(projSubosDir);
        return projSubosDir / ".xlings.json";
    }
    if (useProject && self.projectSubosMode_ == ProjectSubosMode::Anonymous) {
        ensure_project_home();
        ensure_project_subos_dirs(self.project_subos_dir_());
        return self.project_state_path_();
    }
    if (useProject && !self.projectDir_.empty()) {
        ensure_project_home();
        return self.project_state_path_();
    }
    // useProject=false here — either no project config, or forceGlobalScope_
    // is on (e.g. `xlings install -g`). Both mean "act on global scope".
    //
    // `global_subos_dir_()`, never `paths_.activeSubos`: inside an anonymous
    // project the latter is "_" and stays "_" even after forceGlobalScope_
    // flips useProject to false. Writing to `~/.xlings/subos/_/.xlings.json`
    // then fails the save — observed as `Failed to write file` during `self
    // install`'s patchelf step when run from inside a project tree.
    return self.global_subos_dir_() / ".xlings.json";
}

void Config::save_configured(const std::string& package) {
    auto& self = instance_();
    const auto subos = workspace_config_path(/*createDirs=*/false).parent_path();
    std::error_code ec;
    if (self.acts_on_project_() || !std::filesystem::exists(state::selection_file(subos), ec)) return save_workspace();
    state::write_facts(subos, { .configured = self.globalConfigured_, .hostFacts = self.globalHostFacts_, .aliases = self.globalAliases_ },
                       package);
    self.stateTimes_ = self.state_times_();
}

void Config::save_workspace() {
    namespace fs = std::filesystem;
    auto& self = instance_();
    bool useProject = self.acts_on_project_();
    fs::path subosConfigPath = workspace_config_path(/*createDirs=*/true);

    // XLINGS_HOME is a supported explicit scope, not proof that `self
    // init` has already run. A first package install into a cold home
    // reaches this writer after the payload is complete; create the state
    // directory before persisting installed/active ownership so success
    // is never followed by a spurious write failure (issue #471).
    fs::create_directories(subosConfigPath.parent_path());

    if (!useProject) {
        // Lazily loaded: never write "not loaded yet" back as an empty selection over the SubOS's real one.
        self.ensure_global_workspace_();
        write_subos_selection(self.paths_.homeDir, subosConfigPath.parent_path(),
                              { self.globalWorkspace_, self.globalInstalled_, self.globalConfigured_, self.globalHostFacts_,
                                self.globalAliases_ });
        self.stateTimes_ = self.state_times_();
        // Written is observed (design 2026-11-27 §21.2 item 2): a SubOS the command itself made (a home whose
        // `subos/default` did not exist when it started, #748) was not observed when it was loaded, and the shim table
        // is not rebuilt from a workspace nobody observed.
        self.globalWorkspaceObserved_ = true;
        return;
    }

    const auto observed = home::read_json_for_update(subosConfigPath);
    if (!observed) throw std::runtime_error(observed.error() + "; workspace left untouched");
    nlohmann::json json = *observed;

    // All four destination paths above target subos-side files
    // (named project subos, anonymous project subos / state file, or
    // global subos directory). The user-authored project manifest
    // (`<proj>/.xlings.json`) is read-only from save_workspace's
    // perspective and never reached here. So we always emit the
    // 0.4.19+ C2 form via subos_workspace_to_json — backward-compat
    // for legacy string-form values is in the *read* path
    // (subos_workspace_from_json).
    xvm::SubosWorkspace sws;
    if (useProject &&
        (self.projectSubosMode_ == ProjectSubosMode::Named ||
         self.projectSubosMode_ == ProjectSubosMode::Anonymous)) {
        sws.active = self.projectSubosWorkspace_;
        sws.installed = self.projectSubosInstalled_;
        sws.configured = self.projectSubosConfigured_;
        sws.hostFacts = self.projectSubosHostFacts_;
        sws.aliases = self.projectSubosAliases_;
    } else if (useProject) {
        // Reachable only via the third save-path branch above (project
        // mode without a subos mode, currently unreachable in practice
        // because load_project_config_from_dir_ always forces
        // Anonymous when subos is unset). Write the project manifest
        // workspace through with no installed[] info.
        sws.active = self.projectWorkspace_;
    }
    json["workspace"] = xvm::subos_workspace_to_json(sws);
    if (sws.configured.empty()) {
        json.erase("configured");
    } else {
        json["configured"] = sws.configured;
    }
    if (sws.hostFacts.empty()) {
        json.erase("host_facts");
    } else {
        json["host_facts"] = sws.hostFacts;
    }
    if (sws.aliases.empty()) {
        json.erase("aliases");
    } else {
        json["aliases"] = sws.aliases;
    }
    luban::platform::write_file_atomic(subosConfigPath.string(), json.dump(2));
    self.stateTimes_ = self.state_times_();
}

}  // namespace xlings
