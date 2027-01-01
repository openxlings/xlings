module xlings.core.xself.upgrade;

import std;
import xlings.core.log;
import xlings.core.utils;
import nlohmann.json;
import xlings.core.config;
import xlings.core.semver;
import xlings.core.home_health;
import xlings.core.xvm.db;
import xlings.core.xvm.lock;
import xlings.core.xself.init;
import xlings.core.xself.doctor;
import xlings.core.xself.theme_resources;
import luban.journal;
import luban.platform;
import xlings.compat.companions;
import xlings.compat.self_registration;
import xlings.compat.data_tree;
import xlings.home.format;
import xlings.core.home;
import xlings.core.platforms;
import xlings.core.home_identity;
import luban.subos.manifest;
import luban.subos.home_view;

namespace xlings::xself::upgrade {

namespace fs = std::filesystem;

namespace {

std::string now_utc() {
    return std::format("{:%Y-%m-%dT%H:%M:%SZ}",
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

bool installed_(std::string_view version) {
    const auto db = Config::versions();
    const auto* info = xvm::get_vinfo(db, "xlings");
    if (!info) return false;
    for (const auto& [key, _] : info->versions)
        if (platforms::bare(xvm::strip_namespace(key)) == version) return true;
    return false;
}

// A subos whose declared runtime is a version the store does not hold while
// its view serves another (design 2026-11-27 §7.2): what `subos runtime` with
// a version line used to leave (#607 item 1). Its directory, and the binding
// the view serves. A declared version that IS installed is left alone: that
// disagreement is a decision (doctor's runtime drift), not an older format.
std::vector<std::pair<fs::path, std::string>> runtime_declarations_to_bring_(const fs::path& home) {
    namespace mf = luban::subos::manifest;
    std::vector<std::pair<fs::path, std::string>> out;
    std::error_code ec;
    if (!fs::is_directory(luban::subos::HomeView{home}.subos_root(), ec)) return out;
    const auto db = Config::versions();
    const auto installed = [&](std::string_view binding) {
        const auto* vi = xvm::get_vinfo(db, std::string(mf::binding_name(binding)));
        if (!vi) return false;
        for (const auto& [version, data] : vi->versions) {
            if (!mf::version_is_active(mf::binding_version(binding), version) || data.path.empty()) continue;
            std::error_code e;
            if (fs::exists(xvm::expand_path(data.path, home.string()), e)) return true;
        }
        return false;
    };
    for (const auto& entry : fs::directory_iterator(luban::subos::HomeView{home}.subos_root(), ec)) {
        if (!entry.is_directory(ec)) continue;
        const auto doc = mf::read_document(entry.path());
        if (!doc) continue;
        const auto declared = mf::parse(*doc).runtime;
        if (!mf::is_binding(declared) || mf::runtime_is_hosted(declared)) continue;
        const auto served = mf::sysroot_runtime(entry.path());
        if (served.empty() || served == declared || mf::binding_name(served) != mf::binding_name(declared))
            continue;
        if (installed(declared) || !installed(served)) continue;
        out.emplace_back(entry.path(), served);
    }
    return out;
}

bool program_index_stale_(const nlohmann::json& doc, const fs::path& home) {
    if (!doc.is_object() || !doc.contains("versions") || !doc.contains("dbIndex")) return false;
    return doc["dbIndex"] != xvm::program_index_to_json(xvm::versions_from_record(doc["versions"], home.string()));
}

}  // namespace

std::span<const home::format::Step> format_steps() {
    static const std::array<home::format::Step, 9> value{{
        // The layout before SubOSes (up to 0.4.7): first, before the layout makes subos/default/bin.
        {"data-tree",
         [](const fs::path& h) { return compat::data_tree::v0_4::stale(h); },
         [](const fs::path& h) { return compat::data_tree::v0_4::bring(h); },
         [](const fs::path& h) { return compat::data_tree::v0_4::writes(h); }},
        // The directories and the marker every home of this layout has
        // (ensure_home_layout, idempotent): a home an older client made lacks
        // the newer ones.
        {"home-layout",
         [](const fs::path& h) {
             if (!home_identity::has_marker(h)) return true;
             if (home::describe(h, home::Source::Default).layout < home::format::kLayout) return true;
             std::error_code ec;
             for (const auto& d : {"bin", "config/shell", "data/xpkgs", "subos/default/bin", "subos/default/generations"})
                 if (!fs::is_directory(h / d, ec)) return true;
             return false;
         },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             if (!ensure_home_layout(h)) return std::unexpected("the home's directories could not be made");
             return std::string("the home's directories and marker are this layout's");
         }},
        // The shipped example themes xlings owns: an okb payload carries no config tree, so the
        // image refreshes them on the upgrade (design 2026-12-16 D136/§5.5). Per file: a person's
        // own theme is untouched.
        {"shipped-themes",
         [](const fs::path& h) { return theme_resources::stale(h); },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             if (!theme_resources::sync(h))
                 return std::unexpected("the shipped themes could not be written");
             return std::string("the shipped example themes are this build's");
         }},
        // Stage-0 is the program `luban-init` (it was xlings itself under the name xlings-init): a
        // machine booting `init=<home>/boot/xlings-init` boots the stage-0 beside it from now on.
        // xlings still hands the old name over, so this is the fast path, not the only one.
        // The names and the date this step ends are libxlings/src/compat/companions'.
        {"boot-stage0",
         [](const fs::path& h) { return compat::companions::v2026_12::boot_link_stale(h); },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             return compat::companions::v2026_12::repoint_boot_link(h);
         }},
        // A declaration names the version installed and active (§7.2); one
        // that names a version the store lacks while the view serves another
        // becomes what is served, the old text kept as the request. Not a
        // layout change: an older client reads it and does not undo it.
        {"runtime-declaration",
         [](const fs::path& h) { return !runtime_declarations_to_bring_(h).empty(); },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             namespace mf = luban::subos::manifest;
             std::string said;
             for (const auto& [dir, served] : runtime_declarations_to_bring_(h)) {
                 auto doc = mf::read_document(dir);
                 if (!doc) return std::unexpected(dir.string() + ": the manifest could not be read");
                 auto& block = (*doc)[std::string(mf::BLOCK)];
                 const auto was = block.value("runtime", std::string{});
                 block["runtime"] = served;
                 if (!block.contains("runtime_request")) block["runtime_request"] = was;
                 try {
                     luban::platform::write_file_atomic(mf::config_path(dir).string(), doc->dump(2));
                 } catch (const std::exception& e) {
                     return std::unexpected(mf::config_path(dir).string() + ": " + e.what());
                 }
                 said += std::format("{}subos '{}' declares {} (was {}, not installed)", said.empty() ? "" : "; ",
                                     dir.filename().string(), served, was);
             }
             return said;
         },
         [](const fs::path& h) {
             std::vector<fs::path> out;
             for (const auto& [dir, served] : runtime_declarations_to_bring_(h))
                 out.push_back(luban::subos::manifest::config_path(dir));
             return out;
         }},
        // A registration names its payload by identity (design 2026-12-11 §5.5): the home's
        // records written by a path in its store are brought forward once; a project's are at
        // its first write. Not a layout change: `path` stays beside it in `${XLINGS_HOME}` form,
        // which every released client reads (V9, V16).
        {"record-identity",
         [](const fs::path& h) {
             auto doc = home::read_json_for_update(h / ".xlings.json");
             return doc && doc->contains("versions") && xvm::record_names_paths((*doc)["versions"], h.string());
         },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             const auto path = h / ".xlings.json";
             auto doc = home::read_json_for_update(path);
             if (!doc) return std::unexpected(doc.error());
             if (!doc->contains("versions")) return std::string("no registrations");
             const auto db = xvm::versions_from_record((*doc)["versions"], h.string());
             (*doc)["versions"] = xvm::versions_to_record(db, h.string());
             try {
                 luban::platform::write_file_atomic(path.string(), doc->dump(2));
             } catch (const std::exception& e) {
                 return std::unexpected(path.string() + ": " + e.what());
             }
             return std::string("the home's registrations name their payload by identity");
         },
         [](const fs::path& h) { return std::vector<fs::path>{h / ".xlings.json"}; }},
        // The cached program index (`dbIndex`) is derived from `versions`. A release up to
        // 2026.12.25.1 wrote `ld` for a program named `ld.mold`; the next write of `versions`
        // corrects it, and this corrects it before there is one.
        {"program-index",
         [](const fs::path& h) {
             auto doc = home::read_json_for_update(h / ".xlings.json");
             return doc && program_index_stale_(*doc, h);
         },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             const auto path = h / ".xlings.json";
             auto doc = home::read_json_for_update(path);
             if (!doc) return std::unexpected(doc.error());
             if (!program_index_stale_(*doc, h)) return std::string("the program index is current");
             (*doc)["dbIndex"] = xvm::program_index_to_json(xvm::versions_from_record((*doc)["versions"], h.string()));
             try {
                 luban::platform::write_file_atomic(path.string(), doc->dump(2));
             } catch (const std::exception& e) {
                 return std::unexpected(path.string() + ": " + e.what());
             }
             return std::string("the home's program index names programs by their whole names");
         },
         [](const fs::path& h) { return std::vector<fs::path>{h / ".xlings.json"}; }},
        // What a person was told lives in state/notices.json, not in the home config, which every
        // shim record's basis names (design 2026-12-17 D151): the older keys move there once.
        {"notice-state",
         [](const fs::path& h) {
             auto doc = home::read_json_for_update(h / ".xlings.json");
             return doc && doc->is_object() && (doc->contains("hintsSeen") || doc->contains("updateNoticeSaid"));
         },
         [](const fs::path& h) -> std::expected<std::string, std::string> {
             const auto path = h / ".xlings.json";
             auto doc = home::read_json_for_update(path);
             if (!doc) return std::unexpected(doc.error());
             const auto file = h / "state" / "notices.json";
             nlohmann::json notices = nlohmann::json::object();
             if (std::error_code ec; fs::exists(file, ec)) {
                 auto read = home::read_json_for_update(file);
                 if (read && read->is_object()) notices = std::move(*read);
             }
             if (auto it = doc->find("hintsSeen"); it != doc->end() && it->is_array()) {
                 auto& hints = notices["hints"];
                 if (!hints.is_array()) hints = nlohmann::json::array();
                 for (const auto& h2 : *it)
                     if (std::ranges::find(hints, h2) == hints.end()) hints.push_back(h2);
             }
             doc->erase("hintsSeen");
             doc->erase("updateNoticeSaid");
             try {
                 std::error_code ec;
                 fs::create_directories(file.parent_path(), ec);
                 luban::platform::write_file_atomic(file.string(), notices.dump(2));
                 luban::platform::write_file_atomic(path.string(), doc->dump(2));
             } catch (const std::exception& e) {
                 return std::unexpected(std::string(e.what()));
             }
             return std::string("what this home was told is kept in state/notices.json");
         },
         [](const fs::path& h) { return std::vector<fs::path>{h / ".xlings.json", h / "state" / "notices.json"}; }},
        // The xlings an older client registered through the okb entry: its payload root as a native
        // bindir, its selection in whichever SubOS was active. Brought to the ok form and the home's
        // selection once (design 2026-12-17 D147; libxlings/src/compat).
        {"self-registration",
         [](const fs::path& h) { return compat::self_registration::v2026_12::stale(h); },
         [](const fs::path& h) { return compat::self_registration::v2026_12::bring(h); },
         [](const fs::path& h) { return compat::self_registration::v2026_12::writes(h); }},
    }};
    return value;
}

std::optional<Outcome> on_first_command() {
    try {
        if (const char* mode = xlings::utils::env_cstr("XLINGS_SUBOS_MODE"); mode && *mode) return std::nullopt;
        // A command an xlings runs for itself (a hook's, `self update`'s
        // steps): the outermost one upgrades the home, after it is done,
        // never in the middle of its transaction.
        if (const char* held = xlings::utils::env_cstr("XLINGS_STATE_LOCK_HELD"); held && *held) return std::nullopt;
        // A step of `self update` before its last: the version it switches to upgrades the home in
        // `__upgrade-finish`, once (design 2026-12-17 D149).
        if (const char* deferred = xlings::utils::env_cstr("XLINGS_UPGRADE_DEFERRED"); deferred && *deferred) return std::nullopt;
        const std::string now(Info::VERSION);
        const auto record = Config::recorded_upgrade();
        std::string last = record.value("to", std::string{});
        const bool firstRecord = last.empty();
        if (last.empty()) last = Config::recorded_verified_version();
        if (last.empty()) last = Config::recorded_client_version();
        // `self install` records "v<version>".
        if (last.size() > 1 && last[0] == 'v' && std::isdigit(static_cast<unsigned char>(last[1])))
            last.erase(0, 1);
        if (last == now) return std::nullopt;
        const auto home = Config::paths().homeDir;
        if (last.empty()) {
            // Nothing to upgrade from (a home `self init` just made): this
            // version is where the record starts. The record is in the home
            // config, so the shim records' basis is refreshed after it.
            (void)Config::record_upgrade({{"to", now}, {"at", now_utc()}});
            (void)sync_shim_tables();
            return std::nullopt;
        }
        Outcome out{.from = last, .to = now, .firstRecord = firstRecord};
        if (semver::compare(last, now) > 0) {
            out.downgrade = true;
            out.canGoBack = installed_(last);
            return out;
        }

        fs::path backup;
        luban::journal::Timed timed(std::format("upgrade {} -> {}", last, now),
                             std::format("checking this home after the upgrade to {}", now));
        const auto pend = [&](std::string what, std::string command, std::string group = {}) {
            if (std::ranges::none_of(out.pending, [&](const Pending& p) { return p.what == what; }))
                out.pending.push_back({std::move(what), std::move(command), std::move(group)});
        };

        // Under the home's lock; another xlings holding it means the next command does this, so nothing is recorded.
        // 1. The home config, made whole: everything else reads it.
        // 2. Derived state, rebuilt from the records (routes, a root's generation): idempotent, so redone
        //    rather than migrated.
        bool whole = false;
        if (auto lock = xvm::acquire_state_lock(home, std::chrono::seconds(2)); !lock) {
            return std::nullopt;
        } else if (const auto config = home_health::make_whole(home); !config) {
            pend(config.error(), "xlings self doctor --fix");
        } else {
            whole = true;
            const auto format = xlings::home::format::run(home, format_steps(), {.from = last, .to = now});
            for (const auto& [step, why] : format.failed)
                pend(std::format("bringing the home to layout {} ({}) failed: {}", xlings::home::format::kLayout, step, why),
                     "xlings self doctor --fix");
            backup = format.backup;
            // The shims of every bin directory, the projects' too, start this release's entry. The client
            // that replaced the entry relinks those it knows; this one knows every entry before it (#800).
            if (const auto shims = repoint_stale_shims(home); !shims.failed.empty())
                pend(std::format("{} shim(s) still start the previous entry ({} among them): a program holds the file",
                                 shims.failed.size(), shims.failed.front().first.filename().string()),
                     entry_command(home, "self doctor --fix"));
            Config::reload_state();
        }

        // 3. What it cannot do by itself: the doctor's errors, each with its
        //    command. Read-only.
        if (whole) {
            try {
                for (auto& step : upgrade_check())
                    pend(std::move(step.what), std::move(step.command), std::move(step.group));
            } catch (const std::exception& e) {
                pend(std::format("checking the home failed: {}", e.what()), "xlings self doctor");
            }
        }

        out.canGoBack = installed_(last);
        nlohmann::json pending = nlohmann::json::array();
        for (const auto& p : out.pending)
            pending.push_back({{"what", p.what}, {"command", p.command}, {"group", p.group}});
        nlohmann::json entry{{"from", last}, {"to", now}, {"at", now_utc()}, {"pending", pending}};
        entry["layout"] = xlings::home::format::kLayout;
        if (firstRecord) entry["first_record"] = true;
        if (!backup.empty()) entry["backup"] = backup.string();
        out.backup = backup;
        (void)Config::record_upgrade(entry);
        // Every instance's routes, after the record: the home config is in each record's basis, so
        // a record written before this write would be stale at once (design 2026-12-17 D145, A18).
        if (whole) {
            try {
                for (const auto& [name, why] : rebuild_routes_all()) {
                    auto what = std::format("the command routes of subos '{}' were not rebuilt: {}", name, why);
                    entry["pending"].push_back({{"what", what}, {"command", "xlings self doctor --fix"}, {"group", ""}});
                    pend(std::move(what), "xlings self doctor --fix");
                }
            } catch (const std::exception& e) {
                pend(std::format("rebuilding the command routes failed: {}", e.what()), "xlings self doctor --fix");
            }
        }
        try {
            fs::create_directories(home / "logs");
            std::ofstream(home / "logs" / "upgrade.ndjson", std::ios::app) << entry.dump() << '\n';
        } catch (...) {
        }
        return out;
    } catch (...) {
        // An upgrade step must never be why a command did not run.
        return std::nullopt;
    }
}

int finish() {
    const auto outcome = on_first_command();
    if (!outcome) {
        log::done("home    current");
        return 0;
    }
    if (outcome->downgrade) {
        log::caution("home    last upgraded by xlings {}; this is {}", outcome->from, outcome->to);
        return 0;
    }
    const auto kept = outcome->backup.empty() ? std::string{} : std::string(" · backup kept");
    if (outcome->pending.empty()) {
        log::done("home    brought forward{}", kept);
        return 0;
    }
    log::caution("home    brought forward{} · {} item(s) need you", kept, outcome->pending.size());
    for (const auto& p : outcome->pending) log::next(p.command, p.what);
    return 0;
}

}  // namespace xlings::xself::upgrade
