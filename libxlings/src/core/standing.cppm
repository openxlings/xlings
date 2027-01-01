// The order of platforms packages are taken from where a program stands (xpkg §4.10; design 2027-01-01 §4): what a build
// tool asks before it has opened a home, and for a home it will not open. The declarations are read, and nothing else:
// no state, no store, and nothing is written.
export module xlings.core.standing;

import std;

export namespace xlings::standing {

// Where a program stands, in values: what it was started with, and the directory it works in.
struct Place {
    std::filesystem::path home;      // the home its commands act on (`XLINGS_HOME`); empty: none
    std::string active;              // the environment its shell is in (`XLINGS_ACTIVE_SUBOS`); empty: the home's current one
    std::filesystem::path project;   // the directory of a project's `xlings.toml`; empty: none
};

// The nearest declaration that states an order says it: the project's, the home environment's, the Luban system's this
// root is of. `host` is the machine's own platform, and what nothing starts here is left out. None states one: empty.
[[nodiscard]] std::vector<std::string> declared_platforms(const Place& at);

// The same with the Luban system given (its home and its name), for a test.
struct System {
    std::filesystem::path home;
    std::string name;
};
[[nodiscard]] std::vector<std::string> declared_platforms(const Place& at, const std::optional<System>& system);

}  // namespace xlings::standing

module :private;

import luban.subos.home_view;
import luban.subos.situation;
import mcpplibs.xpkg.format;
import mcpplibs.xpkg.platform;
import nlohmann.json;
import xlings.core.platforms;
import xlings.core.system;
import xlings.core.view.declaration;
import xlings.core.view.scope;

namespace xlings::standing {

namespace fs = std::filesystem;
namespace xp = mcpplibs::xpkg::platform;

namespace {
bool same_(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

// The declarations that hold there, the nearest first.
std::vector<std::pair<fs::path, view::Declares>> declarations_(const Place& at, const std::optional<System>& system) {
    std::vector<std::pair<fs::path, view::Declares>> out;
    if (!at.project.empty()) out.emplace_back(view::ProjectPlace{at.project}.declaration(), view::Declares::Project);
    const auto environment = [&](const fs::path& home, std::string_view name) {
        out.emplace_back(view::environment_declaration(luban::subos::HomeView{home}.instance(name)), view::Declares::Environment);
    };
    const bool the_systems = system && !at.home.empty() && same_(at.home, system->home);
    if (!at.home.empty()) environment(at.home, !at.active.empty() ? at.active : the_systems ? system->name : std::string("current"));
    if (system && !(the_systems && at.active.empty())) environment(system->home, system->name);
    return out;
}
}  // namespace

std::vector<std::string> declared_platforms(const Place& at, const std::optional<System>& system) {
    std::vector<std::string> order, runs;
    for (const auto& [file, of] : declarations_(at, system)) {
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) continue;
        const auto read = view::read(file, of);
        if (!read) continue;   // the command that uses it says why it cannot be used
        if (order.empty()) order = read->settings.value("platforms", std::vector<std::string>{});
        if (const auto runners = read->settings.find("runners"); runners != read->settings.end() && runners->is_object())
            for (auto it = runners->begin(); it != runners->end(); ++it) runs.emplace_back(mcpplibs::xpkg::format::canonical(it.key()));
    }
    if (order.empty()) return {};
    return xp::effective_order(order, platforms::own(), [&](std::string_view platform) {
        return !platforms::foreign(platform) || platform == xp::kOpenkal
            || std::ranges::contains(runs, xp::format_of(platform, current_system().arch));
    });
}

std::vector<std::string> declared_platforms(const Place& at) {
    const auto record = luban::subos::situation::root_record();
    return declared_platforms(at, record ? std::optional(System{record->home, record->name}) : std::nullopt);
}

}  // namespace xlings::standing
