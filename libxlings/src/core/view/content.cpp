module xlings.core.view.content;

import std;
import xlings.core.xvm.db;
import xlings.core.home_config;
import xlings.core.state.selection;
import nlohmann.json;
import luban.platform;
import luban.subos.rootfs;
import luban.subos.roles;
import xlings.core.config;
import xlings.core.xvm.types;
import xlings.core.subos.root;
import xlings.core.subos.store_closure;

namespace xlings::view::content {

std::expected<nlohmann::json, std::string> table(const fs::path& home, std::string_view instance,
                                                 const fs::path& scope_dir, std::string_view presenter) {
    const auto db = Config::versions();
    const auto& workspace = Config::workspace();
    nlohmann::json out = {{"scope", std::format("home:{}", instance)}, {"presenter", presenter},
                          {"programs", nlohmann::json::object()}, {"workspace", nlohmann::json::object()},
                          {"facts", nlohmann::json::object()}};
    for (const auto& [target, version] : workspace) {
        nlohmann::json entry = {{"version", version}};
        if (auto info = db.find(target); info != db.end())
            if (auto v = info->second.versions.find(version); v != info->second.versions.end())
                entry["path"] = v->second.path;
        out["programs"][target] = std::move(entry);
    }
    // The scope's own record of its packages, as its state file keeps it: what a restore of this
    // generation writes back (`subos __restore`).
    if (auto selection = subos_selection(home, scope_dir); selection && *selection) {
        out["workspace"] = xvm::subos_workspace_to_json(**selection);
        out["facts"] = state::facts_of(**selection);
    }
    out["links"] = luban::subos::rootfs::to_json(subos_root::inputs(home, scope_dir, workspace, db));
    auto kind = subos_root::read_kind(home, instance);
    if (!kind) return std::unexpected(kind.error());
    if (*kind == luban::subos::roles::Kind::Rootfs) {
        auto scope = subos_root::store_closure::read_scope(home, std::string(instance),
                                                         subos_root::tree_of(home, instance));
        if (!scope) return std::unexpected(scope.error());
        auto plan = subos_root::store_closure::view_plan(*scope);
        if (!plan) return std::unexpected(plan.error());
        out["view"] = std::move(*plan);
    }
    return out;
}

}  // namespace xlings::view::content
