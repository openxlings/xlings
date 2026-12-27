// cmd_install_declared (xlings.core.xim.commands): what the files ask is read in view; the install is
// the command's.
module xlings.core.xim.commands;

import std;
import xlings.core.view.declared;
import xlings.core.config;
import xlings.runtime;
import luban.runtime.cancellation;
import luban.platform.target;

namespace xlings::xim {

std::vector<std::string> declared_targets(const nlohmann::json& workspace, const std::filesystem::path& file,
                                          std::string_view platform) {
    return view::declared::targets(workspace, file, platform);
}

int cmd_install_declared(EventStream& stream, luban::runtime::CancellationToken* cancel, bool reconfig) {
    if (!Config::has_project_config()) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
                               .message = "not a project: the SubOS a project's xlings.toml declares is asked",
                               .recoverable = false, .hint = "xlings subos new --project"});
        return 2;
    }
    auto asked = view::declared::ask(Config::foreign_system() ? Config::system().str() : luban::platform::host().str());
    if (!asked) return asked.error();
    if (!asked->targets.empty()) {
        InstallContext context;
        for (auto& [id, version] : asked->pins) context.pins[id] = version;
        set_install_context(std::move(context));
        // A project's SubOS runs what it declares: each version serves in it (XT-34), as the command's
        // install makes it.
        int rc = 0;
        try {
            rc = cmd_install(asked->targets, /*yes=*/true, /*noDeps=*/false, stream, /*forceGlobal=*/false, cancel,
                             /*dryRun=*/false, /*useAfterInstall=*/true, nullptr, reconfig);
        } catch (...) {
            set_install_context({});
            throw;
        }
        set_install_context({});
        if (rc != 0) return rc;
    }
    return view::declared::take();
}

}  // namespace xlings::xim
