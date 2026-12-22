module xlings.core.xself.migrate;

import std;
import xlings.core.config;
import xlings.core.log;
import xlings.core.xself.init;
import xlings.core.xself.upgrade;
import xlings.core.xvm.lock;
import xlings.home.format;
import xlings.terminal.glyph;

namespace xlings::xself {

int cmd_migrate(bool dry_run) {
    namespace fs = std::filesystem;
    const auto home = Config::paths().homeDir;
    const auto steps = upgrade::format_steps();
    if (dry_run) {
        bool any = false;
        for (const auto& step : steps) {
            bool due = false;
            try { due = !step.needed || step.needed(home); } catch (...) { due = true; }
            if (!due) continue;
            any = true;
            std::string files;
            if (step.writes)
                for (const auto& f : step.writes(home))
                    files += (files.empty() ? "" : ", ") + Config::display_path(f);
            log::println("{}{}", step.name, files.empty() ? "" : " · writes " + files);
        }
        log::println("command routes of every SubOS");
        if (!any) log::println("the home's format is this client's; only the routes would be rebuilt");
        return 0;
    }
    auto lock = xvm::acquire_state_lock(home);
    if (!lock) {
        log::error("another xlings is changing this home: {}", lock.error());
        return 1;
    }
    const auto report = home::format::run(home, steps, {.from = "migrate", .to = std::string(Info::VERSION)});
    for (const auto& [step, what] : report.done) log::done("{}", what);
    for (const auto& [step, why] : report.failed)
        log::failed("{}: {} (put back as it was)", step, why);
    if (!report.backup.empty())
        log::detail("the files as they were: {}", Config::display_path(report.backup));
    Config::reload_state();
    int rc = report.failed.empty() ? 0 : 1;
    for (const auto& [name, why] : rebuild_routes_all()) {
        log::failed("routes of subos '{}': {}", name, why);
        rc = 1;
    }
    if (rc == 0) log::done("home    the format of xlings {}", Info::VERSION);
    return rc;
}

}  // namespace xlings::xself
