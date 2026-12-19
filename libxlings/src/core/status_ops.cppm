// A home's status as a program reports it without running doctor (design mcpp 2026-10-17 X3): the
// paths and settings in force and the binding state `self doctor` inspects. The machine interface's
// `system_status` and libxlings::Home::status are this function, so the records are one.
export module xlings.core.status_ops;

import std;
import xlings.runtime;

export namespace xlings::status_ops {

// Records `system_info` (`title`, `fields`: each `label`, `value`, `highlight`) and `binding_state`
// (`findings`: each `code`, `severity` -- "broken" or "notice" -- `subos`, `target`, `version`,
// `summary`, `hint`). Read-only.
int cmd_system_status(EventStream& stream);

}  // namespace xlings::status_ops

module :private;

import nlohmann.json;
import xlings.core.config;
import xlings.core.profile;
import xlings.core.xvm.inspect;
import xlings.core.xvm.types;

namespace xlings::status_ops {

int cmd_system_status(EventStream& stream) {
    auto& p = Config::paths();
    nlohmann::json fields = nlohmann::json::array();
    auto addField = [&](const std::string& label, const std::string& value, bool hl = false) {
        fields.push_back({{"label", label}, {"value", value}, {"highlight", hl}});
    };
    addField("XLINGS_HOME", p.homeDir.string());
    addField("XLINGS_DATA", p.dataDir.string());
    addField("XLINGS_SUBOS", p.subosDir.string());
    addField("active subos", p.activeSubos, true);
    addField("bin", p.binDir.string());

    auto mirror = Config::mirror();
    if (!mirror.empty()) addField("mirror", mirror);
    auto lang = Config::lang();
    if (!lang.empty()) addField("lang", lang);

    nlohmann::json payload;
    payload["title"] = "xlings status";
    payload["fields"] = std::move(fields);
    stream.emit(DataEvent{"system_info", payload.dump()});

    // The binding state as `self doctor` reads it, for a client that manages
    // this home and reports on it without running doctor (feature
    // `binding_state`, protocol 1.11; mcpp design 2026-10-17 X3). Read-only,
    // and the same inspectors doctor renders.
    nlohmann::json findings = nlohmann::json::array();
    const auto add = [&](const xvm::BindingFinding& f, std::string_view subos) {
        findings.push_back({{"code", f.code}, {"severity", f.severity == xvm::BindingSeverity::Broken ? "broken" : "notice"},
                            {"subos", subos}, {"target", f.target}, {"version", f.version},
                            {"summary", f.summary}, {"hint", f.hint}});
    };
    const auto db = Config::versions();
    const auto active = Config::effective_workspace();
    for (const auto& f : xvm::inspect_binding_state(db, active)) add(f, p.activeSubos);
    for (const auto& [target, version] :
         xvm::plan_scope_reference_repair(db, active, Config::workspace_installed()).dropInstalled)
        add({.code = "xvm-installed-version-missing", .summary = "an installed[] entry is not registered",
             .target = target, .version = version,
             .hint = "run `xlings self doctor --fix` to drop it",
             .severity = xvm::BindingSeverity::Notice}, p.activeSubos);
    std::error_code cec;
    const auto here = std::filesystem::weakly_canonical(p.subosDir, cec);
    for (const auto& snapshot : profile::load_subos_snapshots(p.homeDir)) {
        std::error_code sec;
        if (std::filesystem::weakly_canonical(snapshot.dir, sec) == here) continue;
        const xvm::SubosRef other{.subos = snapshot.name, .active = snapshot.workspace.active,
                                  .installed = snapshot.workspace.installed};
        for (const auto& f : xvm::inspect_subos_references(db, {other})) add(f, snapshot.name);
    }
    stream.emit(DataEvent{"binding_state", nlohmann::json{{"findings", std::move(findings)}}.dump()});
    return 0;
}

}  // namespace xlings::status_ops
