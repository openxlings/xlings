// self doctor's runner check (design 2026-12-11 §7.5): every registered program of a format this
// environment does not start on its kernel has a runner the one function chooses.
module xlings.core.xself.doctor;

import std;
import xlings.core.config;
import xlings.core.xvm.types;
import xlings.core.xvm.runner;
import xlings.core.xself.init;

namespace xlings::xself {

std::vector<Finding> detect_runners_(const DoctorState& st) {
    std::vector<Finding> out;
    const auto table = Config::runners();
    const auto okrun = entry_okrun();
    for (const auto& [target, info] : st.db) {
        for (const auto& [version, data] : info.versions) {
            if (data.format.empty() || xvm::runner::native(data.format, table)) continue;
            // An ok program is run by the entry's built-in libokrun when the entry is the native
            // door; no okrun package is required (design 2026-12-14 E8, 2026-12-16 §5.4).
            if (data.format == "ok" &&
                xvm::runner::entry_runs_ok(table, data.runner, okrun) &&
                entry_supports_loader(xlings_binary_in_home(Config::paths().homeDir)))
                continue;
            const auto chosen = xvm::runner::resolve(st.db, st.running, table, data.format, data.runner);
            if (chosen) continue;
            out.push_back({
                .kind = FindingKind::RunnerUnresolved,
                .level = FindingLevel::Error,
                .target = target,
                .version = version,
                .detail = std::format("{} {} is a program of format '{}': {}", target, xvm::strip_namespace(version),
                                      data.format, chosen.error().message),
                .remedy = chosen.error().install,
            });
        }
    }
    return out;
}

}  // namespace xlings::xself
