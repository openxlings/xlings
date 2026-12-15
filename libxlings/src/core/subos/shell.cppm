export module xlings.core.subos.shell;

import std;
import mcpplibs.os;
import luban.platform;
import xlings.entry.exec;

export namespace xlings::subos::shell {

// Enter a shell after a SubOS switch: interactive entry asks the native entry that supervises this
// image to replace its process with the shell (process model); everywhere else, or when the
// request cannot be written, the shell is started here.
inline int run(const std::string& cmd) {
    if (!cmd.empty()) return luban::platform::run_shell(cmd, false);
    if constexpr (mcpplibs::os::is_image) {
        if (luban::platform::on_posix()) {
            xlings::entry::exec::Request request;
            std::error_code ec;
            request.cwd = std::filesystem::current_path(ec);
            request.argv = luban::platform::shell_command_argv(
                luban::platform::resolve_shell(), "", true);
            for (const auto& entry : luban::platform_impl::live_environment()) {
                const auto eq = entry.find('=');
                if (eq != std::string::npos)
                    request.env.emplace_back(entry.substr(0, eq), entry.substr(eq + 1));
            }
            if (xlings::entry::exec::request_handoff(request)) return 0;
            // No native supervisor named a handoff path: the shell is started as a child,
            // as the image's process cannot replace itself.
            return luban::platform::run_shell_command("", true);
        }
    }
    return luban::platform::run_shell(cmd, true);
}

}  // namespace xlings::subos::shell
