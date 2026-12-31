// A system's generations, asked for by whoever tries one before it is in effect (design 2026-12-31 §3.2): a change of
// its packages prepared as one generation, taken, dropped or kept. `xlings install` makes and takes one the same way
// (xlings.core.view.present); here the two are apart, and what the change says of the system beside the generation --
// its declaration, its lock, its policy -- waits with it until it is taken.
module xlings.core.subos;

import std;
import nlohmann.json;
import luban.platform;
import luban.sha.sha256;
import luban.subos.edition;
import luban.subos.home_view;
import luban.subos.roles;
import luban.subos.rootfs;
import luban.subos.service.generation;
import xlings.core.config;
import xlings.core.home;
import xlings.core.log;
import xlings.core.state.selection;
import xlings.core.subos.environment;
import xlings.core.subos.root;
import xlings.core.version_order;
import xlings.core.view.present;
import xlings.core.view.declaration;
import xlings.core.view.scope;
import xlings.core.view.late;
import xlings.core.xim.catalog;
import xlings.core.xim.commands;
import xlings.core.xim.retention;
import xlings.core.xself;
import xlings.core.xself.scope_change;
import xlings.core.xvm.lock;
import xlings.runtime;
import :root_shared;

namespace xlings::subos {

using namespace rootcmd_;
namespace sv = luban::subos::service;
using json = nlohmann::json;

namespace {

// ── what a change says of the system beside its generation ─────────────

// The files that say it, below the home: the SubOS's declaration and lock, what its template declares, and its settings.
std::vector<fs::path> stated_files_(const fs::path& home, const std::string& name) {
    const luban::subos::HomeView view{home};
    const auto dir = view.instance(name).lexically_relative(home);
    const auto declaration = view::environment_declaration(dir);
    std::vector<fs::path> out{declaration, view::lock_file(declaration), dir / ".xlings-resolution.json"};
    std::error_code ec;
    const auto settings = view.instance_file(name).parent_path();
    for (fs::directory_iterator it(settings, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) out.push_back(it->path().lexically_relative(home));
    return out;
}

using Texts = std::map<fs::path, std::optional<std::string>>;

Texts texts_(const fs::path& home, const std::string& name, const Texts& also = {}) {
    Texts out;
    const auto read = [&](const fs::path& file) {
        auto text = luban::platform::read_file(home / file);
        out.insert_or_assign(file, text ? std::optional{std::move(*text)} : std::nullopt);
    };
    for (const auto& file : stated_files_(home, name)) read(file);
    for (const auto& [file, was] : also) if (!out.contains(file)) read(file);
    return out;
}

void put_text_(const fs::path& file, const std::optional<std::string>& text) {
    std::error_code ec;
    if (text) luban::platform::write_file_atomic(file.string(), *text);
    else fs::remove(file, ec);
}

fs::path waiting_(const fs::path& dir, int number) { return sv::facts_dir(dir, number) / "stated.json"; }

// What the change wrote is put beside its generation, and the files are again what they were.
void set_aside_(const fs::path& home, const fs::path& dir, int number, const Texts& before, const Texts& after) {
    auto waiting = json::array();
    for (const auto& [file, text] : after) {
        const auto it = before.find(file);
        const auto& was = it == before.end() ? std::nullopt : it->second;
        if (text == was) continue;
        json one{{"file", file.generic_string()}, {"was", was ? luban::sha256::hex(*was) : ""}};
        if (text) one["text"] = *text;
        waiting.push_back(std::move(one));
        put_text_(home / file, was);
    }
    if (!waiting.empty()) luban::platform::write_file_atomic(waiting_(dir, number).string(), waiting.dump(1) + "\n");
}

// The first time it is taken they are written. A file someone changed meanwhile is theirs and stays.
void write_stated_(const fs::path& home, const fs::path& dir, int number) {
    const auto file = waiting_(dir, number);
    const auto waiting = read_json_(file);
    if (!waiting.is_array()) return;
    for (const auto& one : waiting) {
        const auto at = home / fs::path(one.value("file", std::string{}));
        const auto now = luban::platform::read_file(at);
        if ((now ? luban::sha256::hex(*now) : std::string{}) != one.value("was", std::string{})) {
            log::warn("{} was changed since generation {} was made; it stays as it is", Config::display_path(at), number);
            continue;
        }
        put_text_(at, one.contains("text") ? std::optional{one["text"].get<std::string>()} : std::nullopt);
    }
    std::error_code ec;
    fs::remove(file, ec);
}

// ── answers ────────────────────────────────────────────────────────────

int refused_(const sv::Refusal& refusal, const std::string& name, int number, EventStream& stream) {
    using Why = sv::Refusal::Why;
    const auto why = refusal.why == Why::Moved ? "moved" : refusal.why == Why::Absent ? "absent" : refusal.why == Why::InEffect ? "in_effect"
                   : refusal.why == Why::Kept ? "kept" : "broken";
    json record{{"name", name}, {"number", number}, {"why", why}, {"current", refusal.current}};
    if (refusal.why == Why::Moved) record["expected"] = refusal.expected;
    stream.emit(DataEvent{"generation_refused", record.dump()});
    stream.emit(ErrorEvent{.code = refusal.why == Why::Absent ? ErrorCode::NotFound : refusal.why == Why::Broken ? ErrorCode::Internal : ErrorCode::InvalidInput,
                           .message = std::format("'{}': {}", name, refusal.text), .recoverable = refusal.why == Why::Moved,
                           .hint = refusal.why == Why::Moved ? "prepare the change again, from the generation in effect" : ""});
    return 1;
}

// The packages of a selection, and the version of each it uses.
std::map<std::string, std::string> versions_(const json& selection) {
    std::map<std::string, std::string> out;
    const auto packages = selection.is_object() ? selection.value("packages", json::object()) : json::object();
    for (auto it = packages.begin(); it != packages.end(); ++it) {
        auto version = it->value("active", std::string{});
        if (version.empty())
            if (const auto has = it->value("installed", json::array()); !has.empty() && has.back().is_string()) version = has.back();
        out.emplace(it.key(), std::move(version));
    }
    // One that provides nothing by name -- a package of data -- is known by its configuration: the newest it has.
    const auto configured = selection.is_object() ? selection.value("configured", json::object()) : json::object();
    std::map<std::string, std::string> data;
    for (auto it = configured.begin(); it != configured.end(); ++it) {
        const auto [package, version] = luban::subos::edition::split(it.key());
        auto& newest = data[package];
        if (newest.empty() || version_order::compare(version, newest) > 0) newest = version;
    }
    out.merge(data);
    return out;
}

json differences_(const json& from, const json& to) {
    const auto was = versions_(from), is = versions_(to);
    auto out = json::array();
    const auto row = [&](const std::string& package, const std::string& a, const std::string& b) {
        json one{{"package", package}, {"action", a.empty() ? "add" : b.empty() ? "remove" : "change"}};
        if (!a.empty()) one["from"] = a;
        if (!b.empty()) one["to"] = b;
        if (const auto index = xim::index_repo_of(package)) one["origin"] = {{"index", *index}, {"namespace", package.substr(0, package.find(':'))}};
        out.push_back(std::move(one));
    };
    for (const auto& [package, version] : is)
        if (const auto it = was.find(package); it == was.end() || it->second != version) row(package, it == was.end() ? "" : it->second, version);
    for (const auto& [package, version] : was)
        if (!is.contains(package)) row(package, version, "");
    return out;
}

// The system `name` of this home; what is wrong is said.
std::optional<fs::path> system_(const std::string& name, EventStream& stream) {
    if (!present_(name, stream)) return std::nullopt;
    const auto kind = subos_root::read_kind(home_dir_(), name);
    if (!kind) { error_(stream, kind.error()); return std::nullopt; }
    if (*kind != luban::subos::roles::Kind::Rootfs) {
        error_(stream, std::format("'{}' is not a system: its packages are changed where they are, and it has no generations", name), {}, ErrorCode::InvalidInput);
        return std::nullopt;
    }
    return luban::subos::HomeView{home_dir_()}.instance(name);
}

void act_in_(const std::string& name) {
    luban::platform::set_env_variable("XLINGS_ACTIVE_SUBOS", name);
    (void)Config::set_active_subos_override(name);
}

// What the steps of a change say, said once: they are gone through to fetch, and again to be made.
struct Once {
    EventStream stream;
    std::set<std::pair<std::string, std::string>> said;

    explicit Once(EventStream& to) {
        stream.set_can_confirm(to.can_confirm());
        stream.set_can_select(to.interactive());
        stream.on_event([this, &to](const Event& event) {
            const auto* data = std::get_if<DataEvent>(&event);
            if (!data || data->kind == "download_progress" || said.emplace(data->kind, data->json).second) to.emit(event);
        });
    }
};

struct Aside {
    int rc { 1 };
    int number { 0 };   // 0: the steps change nothing
};

// `steps` made as the next generation of the system, which is prepared alone: what is in effect is what is there again
// when this returns. What they fetch is fetched before the home is locked.
Aside made_aside_(const std::string& name, const fs::path& dir, const std::string& asked_by, const std::string& reason,
                  const std::function<int(EventStream&)>& steps, EventStream& stream) {
    const auto home = home_dir_();
    Once once(stream);
    act_in_(name);
    xim::FetchAhead ahead;
    if (const int rc = ahead.fetch([&] { return steps(once.stream); }); rc != 0) return {.rc = rc};

    const auto lock = Config::begin_change();
    if (!lock) { error_(stream, lock.error()); return {}; }
    const auto before = texts_(home, name);
    view::present::asked({.prepare_alone = true, .reason = reason, .by = asked_by});
    const auto changed = [&]() -> int {
        xself::RoutesTogether together;
        if (const int rc = steps(once.stream); rc != 0) return rc;
        for (const auto& refused : together.finish()) { error_(stream, refused.why); return 1; }
        return 0;
    };
    Aside out;
    try { out.rc = changed(); } catch (const std::exception& e) { error_(stream, e.what(), {}, ErrorCode::Internal); }
    const auto shown = view::present::shown();
    view::present::asked({});

    // Whatever came of it, what is in effect is what is there again.
    const auto after = texts_(home, name, before);
    if (shown && shown->changed && out.rc == 0) {
        out.number = shown->number;
        set_aside_(home, dir, out.number, before, after);
    } else {
        if (shown && shown->changed) (void)sv::drop(dir, shown->number);
        for (const auto& [file, text] : after)
            if (const auto it = before.find(file); it == before.end() || it->second != text) put_text_(home / file, it == before.end() ? std::nullopt : it->second);
    }
    state::changing(dir, false);
    if (auto followed = subos_root::follow_generation(home, dir); !followed) {
        error_(stream, followed.error(), {}, ErrorCode::Internal);
        out.rc = 1;
    }
    Config::reload_state();
    return out;
}

// The packages an update names; `*` is each that no other one was installed with, but for those its edition brought,
// which move with it.
std::vector<std::string> updated_(const std::string& name, const std::vector<std::string>& named) {
    std::vector<std::string> out;
    std::ranges::copy_if(named, std::back_inserter(out), [](const auto& one) { return one != "*"; });
    if (out.size() == named.size()) return out;
    const auto edition = luban::subos::edition::read(read_json_(luban::subos::HomeView{home_dir_()}.instance_file(name))).value_or(luban::subos::edition::Record{});
    const auto earlier = edition.brought.value_or(std::map<std::string, std::vector<std::string>, std::less<>>{});
    const auto brought = [&](const std::string& package, const std::string& version) {
        const auto last = edition.packages.find(package);
        const auto before = earlier.find(package);
        return (last != edition.packages.end() && last->second == version) || (before != earlier.end() && std::ranges::contains(before->second, version));
    };
    for (auto& package : xim::needed_by_none(xim::get_catalog())) {
        const auto version = xim::version_in_use(package).version;
        if (version.empty() || std::ranges::contains(out, package) || brought(package, version)) continue;
        if (xim::index_version_of(package, xim::CatalogAccess::LocalOnly)) out.push_back(std::move(package));
    }
    return out;
}

// The step that moves a system to an edition: to fetch, its packages; to make, all of it.
int edition_step_(const Upgrade& up, EventStream& stream, const UsageError& usage) {
    return xim::FetchAhead::fetching() ? install_edition_(up, stream) : make_upgrade_(up, stream, usage);
}

// The answer of a preparation: the generation that was made, or the one in effect where nothing changes.
json prepared_(const fs::path& home, const fs::path& dir, const std::string& name, int made, const std::string& asked_by) {
    const int now = luban::subos::rootfs::current(dir).value_or(0);
    const int number = made ? made : now;
    const auto selection_of = [&](int k) { const auto facts = sv::facts_of(dir, k); return facts ? facts->selection : state::selection_document(dir); };
    const auto view = luban::subos::rootfs::view_dir(dir, number);
    json record{{"name", name}, {"number", number}, {"base", now}, {"state", made ? "prepared" : "current"}, {"root", view.string()},
                {"usr", (view / "usr").string()}, {"packages", made ? differences_(selection_of(now), selection_of(number)) : json::array()}};
    // What of it a run that goes on cannot start (view/late.cppm).
    auto next_run = json::array();
    if (made)
        for (const auto& late : view::late::programs(home, luban::subos::rootfs::view_dir(dir, now) / "usr", view / "usr"))
            next_run.push_back({{"program", late.name}, {"library", late.library}});
    if (!next_run.empty()) record["next_run"] = std::move(next_run);
    if (!asked_by.empty()) record["asked_by"] = asked_by;
    return record;
}

}  // namespace

int prepare_generation(const std::string& name, const GenerationChange& change, const std::string& asked_by, const std::string& reason,
                       EventStream& stream, luban::runtime::CancellationToken* cancel) {
    const auto dir = system_(name, stream);
    if (!dir || !role_allows_(luban::subos::roles::Op::Packages, name, stream)) return 1;
    if (change.install.empty() && change.remove.empty() && change.update.empty() && change.edition.empty()) {
        error_(stream, "a change installs, removes or updates packages, or moves to an edition", {}, ErrorCode::InvalidInput);
        return 2;
    }
    std::optional<Upgrade> edition;
    if (!change.edition.empty()) {
        auto planned = plan_upgrade_(name, change.edition, /*dry=*/false, stream);
        if (!planned) return planned.error();
        if (!planned->nothing()) edition = std::move(*planned);
    }
    act_in_(name);
    const auto updates = updated_(name, change.update);
    const auto steps = [&](EventStream& said) -> int {
        if (edition)
            if (const int rc = edition_step_(*edition, said, [&](std::string_view why) { error_(said, std::string(why)); }); rc != 0) return rc;
        if (!xim::FetchAhead::fetching())
            for (const auto& target : change.remove)
                if (const int rc = xim::cmd_remove(target, true, said); rc != 0) return rc;
        if (!change.install.empty())
            if (const int rc = xim::cmd_install(change.install, true, false, said, false, cancel); rc != 0) return rc;
        for (const auto& target : updates)
            if (const int rc = xim::cmd_update(target, true, said); rc != 0) return rc;
        return 0;
    };
    const auto made = made_aside_(name, *dir, asked_by, reason, steps, stream);
    if (made.rc != 0) return made.rc;
    stream.emit(DataEvent{"generation", prepared_(home_dir_(), *dir, name, made.number, asked_by).dump()});
    return 0;
}

int upgrade_system_(const Upgrade& up, EventStream& stream, const UsageError& usageError) {
    const auto dir = system_(up.name, stream);
    if (!dir) return 1;
    const int base = luban::subos::rootfs::current(*dir).value_or(0);
    const auto made = made_aside_(up.name, *dir, {}, "edition " + up.ref(), [&](EventStream& said) { return edition_step_(up, said, usageError); }, stream);
    if (made.rc != 0 || made.number == 0) return made.rc;
    const int rc = take_generation(up.name, made.number, base, stream);
    if (rc != 0) (void)sv::drop(*dir, made.number);
    return rc;
}

int take_generation(const std::string& name, int number, int expected, EventStream& stream) {
    const auto dir = system_(name, stream);
    if (!dir) return 1;
    const auto home = home_dir_();
    act_in_(name);
    const auto lock = Config::begin_change();
    if (!lock) { error_(stream, lock.error()); return 1; }
    const auto taken = sv::take(*dir, number, expected);
    if (!taken) return refused_(taken.error(), name, number, stream);
    write_stated_(home, *dir, number);
    if (auto followed = subos_root::follow_generation(home, *dir); !followed) { error_(stream, followed.error(), {}, ErrorCode::Internal); return 1; }
    Config::reload_state();
    view::present::asked({.as_it_is = true});
    const auto sync = xself::sync_shim_tables();
    view::present::asked({});
    if (!sync.root_error.empty()) return 1;
    if (!environment::left_to_owner(home, name).value_or(false)) (void)sv::collect(*dir);
    (void)xim::retention::release();
    stream.emit(DataEvent{"generation", json{{"name", name}, {"number", number}, {"base", sv::generations_of(*dir).previous}, {"state", "current"},
                                             {"previous", taken->previous}, {"root", luban::subos::rootfs::view_dir(*dir, number).string()}}.dump()});
    return 0;
}

int drop_generation(const std::string& name, int number, EventStream& stream) {
    const auto dir = system_(name, stream);
    if (!dir) return 1;
    const auto lock = xvm::acquire_state_lock(home_dir_());
    if (!lock) { error_(stream, lock.error()); return 1; }
    if (auto done = sv::drop(*dir, number); !done) return refused_(done.error(), name, number, stream);
    (void)xim::retention::release();
    stream.emit(DataEvent{"generation", json{{"name", name}, {"number", number}, {"state", "dropped"}}.dump()});
    return 0;
}

int keep_generation(const std::string& name, int number, bool kept, EventStream& stream) {
    const auto dir = system_(name, stream);
    if (!dir) return 1;
    if (auto done = sv::keep(*dir, number, kept); !done) return refused_(done.error(), name, number, stream);
    stream.emit(DataEvent{"generation", json{{"name", name}, {"number", number}, {"kept", kept}}.dump()});
    return 0;
}

}  // namespace xlings::subos
