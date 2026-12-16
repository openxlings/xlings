module xlings.core.xim.completion_adapters;

import std;
import mcpplibs.cmdline;
import mcpplibs.xpkg.executor;
import luban.platform;

namespace xlings::xim::completion_adapters {

std::vector<Adapter> declared(std::span<const mcpplibs::xpkg::XvmOp> operations,
                              const std::filesystem::path& payload) {
    std::vector<Adapter> out;
    for (const auto& op : operations) {
        if (op.op != "add" || op.type != "files" || op.protocol != "cmdline") continue;
        // `.xpkg/completion/<shell>/<program>`: the shell is the folder's name,
        // `pwsh` the one cmdline calls powershell.
        const std::filesystem::path src(op.src);
        const auto folder = src.parent_path().filename().string();
        const auto shell = mcpplibs::cmdline::shell_from_string(folder == "pwsh" ? "powershell" : folder);
        if (!shell || op.program.empty() || op.entry.empty()) continue;
        const auto base = op.bindir.empty() ? payload : std::filesystem::path(op.bindir);
        out.push_back({base / src, mcpplibs::cmdline::completions::adapter(*shell, op.program, op.entry)});
    }
    return out;
}

std::vector<std::filesystem::path> write(std::span<const Adapter> adapters) {
    std::vector<std::filesystem::path> missing;
    for (const auto& adapter : adapters) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(adapter.file, ec)
            && luban::platform::read_file_to_string(adapter.file.string()) == adapter.text)
            continue;
        try {
            std::filesystem::create_directories(adapter.file.parent_path(), ec);
            luban::platform::write_file_atomic(adapter.file.string(), adapter.text);
        } catch (const std::exception&) {
        }
        if (!std::filesystem::is_regular_file(adapter.file, ec)) missing.push_back(adapter.file);
    }
    return missing;
}

}  // namespace xlings::xim::completion_adapters
