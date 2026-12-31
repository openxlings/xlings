module xlings.core.view.present;

import std;
import nlohmann.json;
import mcpplibs.xpkg;
import luban.platform;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.instance;
import luban.subos.service.generation;
import xlings.core.xim.payload;
import xlings.core.xim.index;
import xlings.core.semver;
import xlings.core.subos.root;
import xlings.core.state.release;
import xlings.core.state.selection;
import xlings.core.state.store;
import xlings.compat.companions;

namespace xlings::view::present {

namespace {

fs::path content_dir_(const fs::path& scope_dir) { return scope_dir / "content"; }

// A payload's program: <payload>/bin/<name>, else <payload>/<name> (with the system's suffix).
std::optional<fs::path> program_in_(const fs::path& payload, std::string_view name) {
    std::error_code ec;
    for (const auto& dir : {payload / "bin", payload}) {
        for (const auto& file : {std::string(name), std::string(name) + std::string(luban::platform::exe_suffix())}) {
            const auto p = dir / file;
            if (fs::is_regular_file(p, ec)) return p;
        }
    }
    return std::nullopt;
}

}  // namespace

std::expected<std::string, std::string> presenter_of(const fs::path& home, std::string_view instance) {
    const luban::subos::HomeView view{home};
    const auto file = view.instance_file(instance);
    // The owner's file, of a schema this xlings reads (SHARED-FORMAT-SCHEMA).
    auto j = luban::subos::instance::read(view, instance, "xlings", "xlings self update");
    if (!j) return std::unexpected(j.error());
    const auto it = j->find("presenter");
    if (it == j->end()) return std::string(kOverlay);
    if (!it->is_string() || it->get<std::string>().empty())
        return std::unexpected(std::format("{}: `presenter` is not a presenter's name", file.string()));
    // A root an older luban made: its presenter was the subsystem's own (design 2026-12-14 D99).
    if (compat::companions::v2026_12::is_older_presenter(it->get<std::string>())) return std::string(kOverlay);
    return it->get<std::string>();
}

std::expected<Command, std::string> command_of(const fs::path& home, std::string_view presenter,
                                               const fs::path& scope_dir) {
    // The installed packages' kept recipes, the newest version of each first: the first that
    // declares the presenter answers.
    const auto store = home / "data" / "xpkgs";
    std::error_code ec;
    std::vector<std::string> unreadable;
    for (fs::directory_iterator pkgs(store, ec), end; !ec && pkgs != end; pkgs.increment(ec)) {
        if (!pkgs->is_directory(ec)) continue;
        std::vector<fs::path> versions;
        for (fs::directory_iterator v(pkgs->path(), ec), vend; !ec && v != vend; v.increment(ec))
            if (v->is_directory(ec)) versions.push_back(v->path());
        ec.clear();
        std::ranges::sort(versions, [](const fs::path& a, const fs::path& b) {
            return xlings::semver::compare(a.filename().string(), b.filename().string()) > 0;
        });
        for (const auto& payload : versions) {
            auto kept = xlings::xim::kept_recipe(payload);
            if (!kept) { unreadable.push_back(kept.error()); continue; }
            if (!*kept) continue;
            auto pkg = xlings::xim::load_native_recipe(**kept, {});
            if (!pkg) { unreadable.push_back(pkg.error()); continue; }
            const auto it = pkg->presents.find(std::string(presenter));
            if (it == pkg->presents.end()) continue;
            const auto program = program_in_(payload, it->second.program);
            if (!program)
                return std::unexpected(std::format("{} declares the presenter '{}', and its program '{}' is not in {}",
                                                   pkgs->path().filename().string(), presenter, it->second.program,
                                                   payload.string()));
            Command c;
            c.package = std::format("{}@{}", pkgs->path().filename().string(), payload.filename().string());
            for (auto word : it->second.command) {
                for (auto [key, value] : {std::pair<std::string_view, std::string>{"${program}", program->string()},
                                          {"${scope}", scope_dir.string()}}) {
                    for (auto at = word.find(key); at != std::string::npos; at = word.find(key, at + value.size()))
                        word.replace(at, key.size(), value);
                }
                c.argv.push_back(std::move(word));
            }
            return c;
        }
    }
    std::string why = std::format("no installed package presents '{}'", presenter);
    if (!unreadable.empty()) why += std::format(" ({} recipe(s) could not be read: {})", unreadable.size(), unreadable.front());
    return std::unexpected(why);
}

int current(const fs::path& scope_dir) {
    const auto text = luban::platform::read_file(content_dir_(scope_dir) / "current");
    if (!text) return 0;
    try { return std::stoi(*text); } catch (...) { return 0; }
}

bool shows_the_same(const fs::path& scope_dir, const nlohmann::json& table, bool by_payload) {
    const auto number = current(scope_dir);
    if (number == 0) return false;
    const auto text = luban::platform::read_file(content_dir_(scope_dir) / std::format("{}.json", number));
    if (!text) return false;
    const auto shown = nlohmann::json::parse(*text, nullptr, false);
    if (!shown.is_object()) return false;
    const auto same = [&](const char* part) { return shown.value(part, nlohmann::json()) == table.value(part, nlohmann::json()); };
    return same("programs") && same("links") && (!by_payload || same("view"));
}

namespace {

// The number of the next generation: after every one that is kept, not after the one in effect. A
// rollback makes an earlier one current, and those after it stay what a return to them restores.
int next_number_(const fs::path& scope_dir) {
    int highest = current(scope_dir);
    std::error_code ec;
    for (fs::directory_iterator it(content_dir_(scope_dir), ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".json") continue;
        const auto stem = it->path().stem().string();
        int number = 0;
        const auto [at, error] = std::from_chars(stem.data(), stem.data() + stem.size(), number);
        if (error == std::errc{} && at == stem.data() + stem.size()) highest = std::max(highest, number);
    }
    return highest + 1;
}

// One generation: numbered, written, made what the scope is by `realize`, then kept and current.
// `who` names the presenter in the failure.
std::expected<int, std::string> commit_(const fs::path& scope_dir, const nlohmann::json& table,
                                        const std::string& who,
                                        const std::function<std::expected<void, std::string>(const nlohmann::json&)>& realize) {
    const auto dir = content_dir_(scope_dir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return std::unexpected(std::format("{}: {}", dir.string(), ec.message()));
    const int number = next_number_(scope_dir), before = current(scope_dir);
    auto generation = table;
    generation["schema"] = 1;
    generation["generation"] = number;
    const auto next = dir / "next.json";
    try {
        luban::platform::write_file_atomic(next.string(), generation.dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(std::format("generation {} could not be written: {}", number, e.what()));
    }
    if (auto realized = realize(generation); !realized) {
        fs::remove(next, ec);
        return std::unexpected(std::format("the presenter of {} ({}) failed ({}); generation {} stays in effect",
                                           scope_dir.string(), who, realized.error(), before));
    }
    fs::rename(next, dir / std::format("{}.json", number), ec);
    if (ec) return std::unexpected(std::format("generation {} could not be kept: {}", number, ec.message()));
    try {
        luban::platform::write_file_atomic((dir / "current").string(), std::format("{}\n", number));
    } catch (const std::exception& e) {
        return std::unexpected(std::format("generation {} could not be made current: {}", number, e.what()));
    }
    return number;
}

}  // namespace

std::expected<int, std::string> present(const fs::path& scope_dir, const nlohmann::json& table,
                                        const Command& command) {
    return commit_(scope_dir, table, command.package, [&](const nlohmann::json&) -> std::expected<void, std::string> {
        const int rc = luban::platform::run_argv(command.argv);
        if (rc != 0) return std::unexpected(std::format("exit {}", rc));
        return {};
    });
}

namespace {
Asked& asked_() {
    static Asked how;
    return how;
}
std::optional<Shown>& shown_() {
    static std::optional<Shown> last;
    return last;
}
}  // namespace

void asked(Asked how) {
    asked_() = std::move(how);
    shown_().reset();   // that one is another command's
}
const Asked& asked() { return asked_(); }
const std::optional<Shown>& shown() { return shown_(); }

std::expected<Shown, std::string> present_root(const fs::path& scope_dir, const nlohmann::json& table) {
    namespace sv = luban::subos::service;
    const auto& how = asked_();
    nlohmann::json origin{{"reason", how.reason.empty() ? std::string("workspace change") : how.reason}};
    if (!how.by.empty()) origin["asked_by"] = how.by;
    origin["of"] = subos_root::edition_of(scope_dir.parent_path().parent_path(), scope_dir);
    auto facts = table;
    facts["schema"] = 1;
    // The records of its releases go with it: a package that is removed later is there again when this one is.
    auto selection = state::selection_document(scope_dir);
    const auto place = state::place_of_home(scope_dir.parent_path().parent_path());
    auto releases = nlohmann::json::object();
    for (const auto& id : state::releases_in(selection))
        if (auto record = state::record(place, state::file_name(id))) releases[state::file_name(id)] = std::move(*record);
    auto made = sv::prepare(scope_dir, {.content = std::move(facts), .selection = std::move(selection), .origin = std::move(origin),
                                        .beside = {{"releases.json", std::move(releases)}}});
    if (!made)
        return std::unexpected(std::format("the next generation of {} cannot be made: {}; generation {} stays in effect", scope_dir.string(), made.error(),
                                           luban::subos::rootfs::current(scope_dir).value_or(0)));
    Shown out{.number = made->number, .base = made->base, .changed = made->changed, .usr = made->usr};
    if (!how.prepare_alone) {
        if (auto taken = sv::take(scope_dir, made->number, made->base); !taken) {
            if (made->changed) (void)sv::drop(scope_dir, made->number);
            return std::unexpected(std::format("generation {} of {} cannot be put in effect: {}; generation {} stays in effect", made->number, scope_dir.string(),
                                               taken.error().text, made->base));
        }
        state::changing(scope_dir, false);
    }
    shown_() = out;
    return out;
}

}  // namespace xlings::view::present
