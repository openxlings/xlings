// Removing a SubOS: what it removes (its home only on a confirmed deletion), what it keeps and
// what it says; the active and the default SubOS are refused.
module xlings.core.subos;

import luban.subos.roles;
import xlings.core.subos.root;
import xlings.core.home.prefix_domain;
import std;
import xlings.core.view.envs;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.home_health;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import luban.subos.tools;
import luban.subos.ports;
import xlings.runtime;
import xlings.core.utils;
import xlings.core.xself;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.commands;
import xlings.core.xim.commands;
import xlings.subos.gpu;
import luban.subos.door;
import xlings.subos.graphics;
import xlings.core.subos.sandbox;
import luban.subos.manifest;
import xlings.cli.spec;
import xlings.i18n;
import xlings.core.confirm;
import xlings.core.destructive_log;
import xlings.subos.userdata;
import luban.subos.carrier;
import luban.subos.carrier.wsl2;
import xlings.core.subos.carrier_image;
import luban.subos.caps;
import luban.subos.model;
import xlings.core.subos.ports;
import luban.subos.session;
import luban.subos.policy;
import luban.subos.policy_store;
import luban.subos.broker;
import luban.journal;
import xlings.core.home;
import xlings.core.home.domain_producer;
import xlings.core.home.domain_producer_source;
import luban.sha.sha256;
import xlings.core.version_order;
import luban.subos.home_view;

namespace xlings::subos {

int remove(const std::string& name, EventStream& stream) {
    return remove(name, /*yes=*/false, "-y", stream);
}

int remove(const std::string& name, bool yes, std::string_view yesSpelling,
           EventStream& stream) {
    if (reject_empty_subos_name_("remove a subos", name, stream)) return 1;

    if (name == "default") {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "cannot remove the 'default' subos",
            .recoverable = false,
        });
        return 1;
    }

    auto& p = Config::paths();
    if (p.activeSubos == name) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::InvalidInput,
            .message = "cannot remove the active subos '" + name + "'",
            .recoverable = true,
            .hint = "switch first: xlings subos use default",
        });
        return 1;
    }

    const auto config = home_health::for_change(p.homeDir);
    if (!config) {
        stream.emit(ErrorEvent{.code = ErrorCode::Internal, .message = config.error(), .recoverable = true});
        return 1;
    }
    if (!config->value("subos", nlohmann::json::object()).contains(name)) {
        // Only the record a `subos new` that did not finish left (no root, no
        // home, not registered): derived state, removed without asking (design
        // 2026-10-20 WuXian §11, H1).
        std::error_code ec;
        const auto record = home_view().config_dir(name);
        if (!fs::exists(Config::subos_dir(name), ec) && fs::is_directory(record, ec)) {
            fs::remove_all(record, ec);  // subos-remove-all-ok: a record only -- no root and no home, nothing of a person's
            if (ec) {
                stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                                       .message = std::format("cannot remove {}: {}", record.string(), ec.message()),
                                       .recoverable = true});
                return 1;
            }
            stream.emit(LogEvent{LogLevel::info, std::format("removed the record an unfinished 'subos new {}' left", name)});
            return 0;
        }
        stream.emit(ErrorEvent{
            .code = ErrorCode::NotFound,
            .message = "subos '" + name + "' not found",
            .recoverable = true,
        });
        return 1;
    }

    // Its system is gone and the record of it is not: nothing of a person's is left to ask about, and
    // nothing is started for it.
    auto record = xlings::home::domain_producer::record_without_system(p.homeDir, name);
    if (!record) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = record.error(), .recoverable = false });
        return 1;
    }
    if (*record) {
        if (!role_allows_at_(p.homeDir, luban::subos::roles::Op::Remove, name, stream)) return 1;
        if (auto cleaned = xlings::home::domain_producer::remove_control(**record, name); !cleaned) {
            stream.emit(ErrorEvent{ .code = ErrorCode::Internal, .message = cleaned.error(), .recoverable = true });
            return 1;
        }
        stream.emit(DataEvent{"subos_removed", nlohmann::json{{"name", name}}.dump()});
        return 0;
    }
    auto scope = xlings::home::domain_producer::read_scope(p.homeDir, name);
    if (!scope) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = scope.error(), .recoverable = false });
        return 1;
    }
    if (*scope) {
        const auto& actual = **scope;
        // The machine's boot entries and the root it runs are the owner home's record (the home a machine
        // boots from); a record in the domain's own home counts as well.
        if (!role_allows_at_(p.homeDir, luban::subos::roles::Op::Remove, name, stream)) return 1;
        if (!role_allows_at_(actual.domain.physicalHome, luban::subos::roles::Op::Remove, name, stream)) return 1;
        auto preflight = xlings::home::domain_producer::check_control_removal(actual, name);
        if (!preflight) {
            stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = preflight.error(), .recoverable = false });
            return 1;
        }
        const auto what = userdata::describe(userdata::census(actual.producerInstance));
        auto asked = confirm::ask(stream, "subos_remove",
            std::format("remove subos '{}'? This deletes {} ({}) and cannot be undone", name,
                        actual.producerInstance.string(), what), yes, yesSpelling);
        if (asked.outcome == confirm::Outcome::Declined) return 0;
        if (asked.outcome == confirm::Outcome::NobodyToAsk) {
            stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput,
                .message = "removing '" + name + "' requires confirmation; nothing was removed", .recoverable = true,
                .hint = userdata::needs_confirmation_hint(yesSpelling, "remove_subos") });
            return 2;
        }
        const std::vector<std::string> arguments{"subos", "remove", name, "-y"};
        // The outer stream emits the removal once, after the control record is cleaned: the
        // inner command's report is consumed here rather than printed beside it.
        auto removed = xlings::home::domain_producer::run(actual.domain, arguments, std::nullopt, true,
                                                          [](std::string_view) {});
        if (!removed) {
            stream.emit(ErrorEvent{ .code = ErrorCode::Internal, .message = removed.error(), .recoverable = true });
            return 1;
        }
        if (*removed != 0) return *removed;
        auto cleaned = xlings::home::domain_producer::remove_control(actual, name);
        if (!cleaned) {
            stream.emit(ErrorEvent{ .code = ErrorCode::Internal, .message = cleaned.error(), .recoverable = true });
            return 1;
        }
        stream.emit(DataEvent{"subos_removed", nlohmann::json{{"name", name}}.dump()});
        return 0;
    }

    if (!role_allows_(luban::subos::roles::Op::Remove, name, stream)) return 1;
    auto dir = Config::subos_dir(name);
    if (fs::exists(dir)) {
        // A SubOS's home is where its user works -- an agent's clone, a
        // shell's history, whatever was built there -- and nothing can put it
        // back. So removing one is the user's decision, asked for and said
        // out loud: the size of what goes, and a default of no.
        const auto census = userdata::census(dir);
        const auto what = userdata::describe(census);
        auto asked = confirm::ask(
            stream, "subos_remove",
            std::format("remove subos '{}'? This deletes {} ({}) and cannot be undone",
                        name, dir.string(), what),
            yes, yesSpelling);
        if (asked.outcome == confirm::Outcome::Declined) {
            log::println("cancelled; subos '{}' was not removed", name);
            return 0;
        }
        if (asked.outcome == confirm::Outcome::NobodyToAsk) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::InvalidInput,
                .message = std::format(
                    "removing subos '{}' deletes {} ({}); nothing was removed",
                    name, dir.string(), what),
                .recoverable = true,
                .hint = userdata::needs_confirmation_hint(yesSpelling, "remove_subos"),
            });
            return 2;
        }

        // V6: image-storage subos has an ext4 mount at <subos>/.mountpoint.
        // remove_all would either (a) hit EBUSY at the mountpoint, leaving
        // a half-cleaned tree behind, or (b) silently recurse into the
        // live mount and erase the image's contents before EBUSY surfaces.
        // Detect and umount first.
        auto mountpoint = dir / ".mountpoint";
        if (luban::platform::on_linux() && fs::exists(mountpoint)
            && sandbox::is_mounted_(mountpoint))
        {
            if (sandbox::unmount_image_(mountpoint) != 0) {
                stream.emit(ErrorEvent{
                    .code = ErrorCode::Permission,
                    .message = "failed to unmount " + mountpoint.string()
                               + " (image storage subos); refusing to "
                                 "remove to avoid corrupting the live "
                                 "filesystem",
                    .recoverable = true,
                    .hint = "ensure no shell is inside this subos, then "
                            "retry — or manually: sudo umount "
                            + mountpoint.string(),
                });
                return 1;
            }
        }
        if (auto removed = userdata::delete_subos(home_view(), dir, "subos-remove", *asked.token);
            !removed) {
            stream.emit(ErrorEvent{
                .code = ErrorCode::Permission,
                .message = removed.error(),
                .recoverable = false,
            });
            return 1;
        }
    }

    // Its record (config/subos/<n>: what it is, its policy, its persona,
    // luban's settings) goes with it: a record of nothing is what a later
    // `subos new` of the same name -- a Luban system moving into its prefix
    // domain -- found and refused as "output already exists".
    {
        std::error_code ec;
        const auto record = home_view().config_dir(name);
        for (fs::directory_iterator it(record, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec)) fs::remove(it->path(), ec);
        fs::remove(record, ec);
    }

    // remove_all above walks the whole subos tree and can run for a long
    // time on a big one. Deleting our key out of a document read before that
    // walk would resurrect every other key's pre-walk value.
    auto committed = update_home_config(p.homeDir, [&](nlohmann::json& json) {
        if (!json.contains("subos") || !json["subos"].is_object()) return false;
        return json["subos"].erase(name) > 0;
    });
    if (!committed) {
        stream.emit(ErrorEvent{
            .code = ErrorCode::Internal,
            .message = "subos '" + name + "' was deleted from disk but its "
                       "entry could not be removed: " + committed.error(),
            .recoverable = true,
            .hint = "retry once the other xlings finishes",
        });
        return 1;
    }

    nlohmann::json payload;
    payload["name"] = name;
    stream.emit(DataEvent{"subos_removed", payload.dump()});
    return 0;
}

}  // namespace xlings::subos
