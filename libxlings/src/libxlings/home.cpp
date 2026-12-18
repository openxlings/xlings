module libxlings.home;

import std;
import libxlings.events;
import xlings.libapi;
import xlings.core.config;
import luban.subos.home_view;
import luban.subos.door;

namespace libxlings {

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

Result<Scope> Home::scope(std::string environment) const {
    if (auto problem = xlings::libapi::check_environment(environment)) return std::unexpected(*problem);
    return Scope{.home = layout_.root, .environment = std::move(environment)};
}

}  // namespace libxlings
