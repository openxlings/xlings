module libxlings.home;

import std;
import libxlings.events;
import xlings.libapi;
import xlings.core.config;
import xlings.core.home_health;
import luban.subos.home_view;
import luban.subos.door;
import xlings.runtime;
import xlings.core.xself.home_create;
import xlings.core.xim.bundle;
import xlings.core.status_ops;
import nlohmann.json;

namespace libxlings {

Result<Home> Home::create(const std::filesystem::path& root, const CreateOptions& options, const Call& call) {
    if (options.door) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(*options.door, ec))
            return std::unexpected(xlings::libapi::make_problem(
                "libxlings.invalid_input", "the host door given to Home::create is no file", {},
                {{"path", options.door->string()}}));
    }
    if (!options.runner.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(options.runner, ec))
            return std::unexpected(xlings::libapi::make_problem(
                "libxlings.invalid_input", "the runner given to Home::create is no file", {},
                {{"path", options.runner.string()}}));
    }
    const bool existed = xlings::libapi::holds_home(root);
    std::vector<xlings::xself::IndexSeed> seeds;
    for (const auto& i : options.indexes) seeds.push_back({i.name, i.url, i.dir, i.store, i.source, i.artifact});
    // Stated before the process reads the home: the core reads its configuration once.
    std::expected<bool, std::string> seeded = false;
    xlings::libapi::hear(call, [&] { seeded = xlings::xself::seed_home_config(root, seeds, options.mirror, options.runner); });
    if (!seeded)
        return std::unexpected(xlings::libapi::make_problem(
            seeded.error().starts_with("an index") ? "libxlings.invalid_input" : "libxlings.permission",
            seeded.error(), {}, {{"home", root.string()}}));
    auto claimed = xlings::libapi::claim_home(root, /*create=*/true);
    if (!claimed) return std::unexpected(std::move(claimed.error()));
    // The same home made again in this process: what was stated now is read again.
    if (*seeded) {
        if (!options.mirror.empty()) xlings::Config::note_home_mirror(options.mirror);
        xlings::Config::reload_state();
    }
    auto out = xlings::libapi::run(std::string_view{}, call, [&](xlings::EventStream& s) {
        if (options.bundle.empty()) return xlings::xself::cmd_create_home({}, {}, !existed, s);
        auto rc = xlings::xim::with_bundle(options.bundle, [&] { return xlings::xself::cmd_create_home({}, {}, !existed, s); });
        if (rc) return *rc;
        s.emit(xlings::ErrorEvent{.code = xlings::ErrorCode::InvalidInput, .message = rc.error(), .recoverable = false,
                                  .hint = "a directory written by libxlings::store::download"});
        return 2;
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "making the home"));
    return open(root, OpenOptions{.door = options.door});
}

Result<Home> Home::open(const std::filesystem::path& root, const OpenOptions& options) {
    if (options.door) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(*options.door, ec))
            return std::unexpected(xlings::libapi::make_problem(
                "libxlings.invalid_input", "the host door given to Home::open is no file", {},
                {{"path", options.door->string()}}));
    }
    auto claimed = xlings::libapi::claim_home(root);
    if (!claimed) return std::unexpected(std::move(claimed.error()));
    // A setting lost to a slip in the file is the program's to state again: `create` does, and mends the file.
    if (!xlings::home_health::healthy(*claimed))
        if (const auto config = xlings::home_health::read(*claimed); !config.without.empty())
            return std::unexpected(xlings::libapi::make_problem(
                "libxlings.home_unreadable", "the home's configuration cannot be read in full", {},
                {{"path", (*claimed / ".xlings.json").string()}, {"why", config.found.front().what}, {"read", config.without}}));

    Home home;
    const auto& paths = xlings::Config::paths();
    home.layout_.root = *claimed;
    home.layout_.data = paths.dataDir;
    home.layout_.store = paths.dataDir / "xpkgs";
    home.layout_.stores = xlings::Config::stores();
    if (std::ranges::find(home.layout_.stores, home.layout_.store) == home.layout_.stores.end())
        home.layout_.stores.insert(home.layout_.stores.begin(), home.layout_.store);
    for (const auto& repo : xlings::Config::global_index_repos())
        home.layout_.index_dirs.push_back(xlings::Config::repo_dir_for(repo, /*projectScope=*/false));
    home.layout_.environments = luban::subos::HomeView{*claimed}.subos_root();
    home.current_ = xlings::libapi::current_environment();
    if (options.door) luban::subos::door::use_program(*options.door);
    return home;
}

Result<std::vector<std::string>> Home::environments() const {
    std::vector<std::string> names;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(layout_.environments, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        auto name = it->path().filename().string();
        if (name == "current" || name.starts_with('.')) continue;
        names.push_back(std::move(name));
    }
    if (ec && ec != std::errc::no_such_file_or_directory)
        return std::unexpected(xlings::libapi::make_problem(
            "libxlings.unreadable", "the home's environments could not be read", {},
            {{"path", layout_.environments.string()}, {"why", ec.message()}}));
    std::ranges::sort(names);
    return names;
}

std::string Home::current_environment() const { return current_; }

Result<Scope> Home::project(const std::filesystem::path& declaration, const std::filesystem::path& state) const {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(declaration, ec))
        return std::unexpected(xlings::libapi::make_problem(
            "libxlings.invalid_input", "the project's declaration is no file", {},
            {{"declaration", declaration.string()}}));
    const auto file = declaration.filename().string();
    if (file != "xlings.toml" && !(file.starts_with("xlings.") && file.ends_with(".toml")))
        return std::unexpected(xlings::libapi::make_problem(
            "libxlings.invalid_input", "a project's declaration is xlings.toml or xlings.<name>.toml", {},
            {{"declaration", declaration.string()}}));
    return Scope{.home = layout_.root, .environment = {},
                 .project = std::filesystem::absolute(declaration, ec).lexically_normal(),
                 .state = state.empty() ? std::filesystem::path{} : std::filesystem::absolute(state, ec).lexically_normal()};
}

Result<std::vector<Finding>> Home::status(const Scope& scope, const Call& call) const {
    if (auto problem = xlings::libapi::enter(scope.home, scope.environment)) return std::unexpected(*problem);
    auto out = xlings::libapi::run(scope, call, [](xlings::EventStream& s) {
        return xlings::status_ops::cmd_system_status(s);
    });
    if (out.exit != 0) return std::unexpected(xlings::libapi::problem_of(out, "reading the home's status"));
    std::vector<Finding> findings;
    const auto r = nlohmann::json::parse(out.first("binding_state"), nullptr, false);
    if (r.is_object() && r.contains("findings") && r["findings"].is_array())
        for (const auto& f : r["findings"])
            if (f.is_object())
                findings.push_back({.code = f.value("code", std::string{}), .broken = f.value("severity", std::string{}) == "broken",
                                    .environment = f.value("subos", std::string{}), .target = f.value("target", std::string{}),
                                    .version = f.value("version", std::string{}), .summary = f.value("summary", std::string{}),
                                    .hint = f.value("hint", std::string{})});
    return findings;
}

Result<Scope> Home::scope(std::string environment) const {
    if (auto problem = xlings::libapi::check_environment(environment)) return std::unexpected(*problem);
    return Scope{.home = layout_.root, .environment = std::move(environment)};
}

}  // namespace libxlings
