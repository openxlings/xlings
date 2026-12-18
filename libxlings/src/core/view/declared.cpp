module xlings.core.view.declared;

import std;
import nlohmann.json;
import xlings.core.config;
import xlings.core.diag;
import xlings.core.log;
import xlings.core.view.declaration;
import xlings.core.view.envs;
import xlings.core.view.isolation;
import xlings.core.xvm.db;

namespace xlings::view::declared {

namespace {

namespace fs = std::filesystem;

std::filesystem::path declaration_() {
    return declaration_file(Config::project_dir(), Config::project_variant());
}

// The versions the locks keep (XL-4): the files the SubOS is built on first, its own rows over theirs.
std::vector<std::pair<std::string, std::string>> kept_(const std::vector<fs::path>& files, std::string_view platform) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& file : files | std::views::reverse) {
        std::error_code ec;
        if (!fs::is_regular_file(lock_file(file), ec)) continue;
        const auto held = lock::read(lock_file(file));
        if (!held) continue;
        for (const auto& [id, version] : lock::pins(*held, platform)) {
            const auto at = std::ranges::find_if(out, [&](const auto& p) { return p.first == id; });
            if (at == out.end()) out.emplace_back(id, version);
            else at->second = version;
        }
    }
    return out;
}

// Its own lock against the declaration (XL-5); a file that is not there is no lock.
bool stale_(const fs::path& declaration, const nlohmann::json& workspace, std::string_view platform) {
    const auto file = lock_file(declaration);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
    const auto held = lock::read(file);
    std::string why;
    if (!held) why = held.error();
    else if (const auto problems = lock::check(*held, platform, declared_on(workspace, platform)); !problems.empty())
        why = problems.front().why + (problems.size() > 1 ? std::format(" (and {} more)", problems.size() - 1) : "");
    if (why.empty()) return false;
    diag::emit({
        .code    = "scope.lock_stale",
        .summary = std::format("{} does not satisfy {}, and it is read here, not written",
                               file.filename().string(), declaration.filename().string()),
        .source  = Config::display_path(file.string()),
        .facts   = { { "reason", why } },
        .actions = { { "resolve again and write the lock", "xlings install" } },
        .nothingChanged = true,
    });
    return true;
}

// The file as composed, or said and none.
std::optional<Composed> composed_(const fs::path& declaration) {
    auto composed = compose(declaration);
    if (composed) return std::move(*composed);
    const auto& e = composed.error();
    diag::emit({
        .code    = e.code,
        .summary = e.text.empty() ? e.message : e.text,
        .source  = e.line > 0 ? std::format("{}:{}", e.file, e.line) : e.file,
        .nothingChanged = true,
    });
    return std::nullopt;
}

}  // namespace

std::expected<Ask, int> ask(std::string_view platform) {
    const auto declaration = declaration_();
    const auto composed = composed_(declaration);
    if (!composed) return std::unexpected(1);
    const auto workspace = composed->settings.value("workspace", nlohmann::json::object());
    if (stale_(declaration, workspace, platform)) return std::unexpected(1);
    return Ask{.targets = Config::workspace_install_targets(xvm::workspace_from_json(workspace)),
               .pins = kept_(composed->files, platform)};
}

int take() {
    const auto root = Config::project_dir();
    const auto composed = composed_(declaration_());
    if (!composed) return 1;
    if (auto taken = envs::take_project_envs(root, composed->settings.value("envs", nlohmann::json::object())); !taken) {
        log::error("{}", taken.error());
        return 1;
    }
    const auto subos = Config::subos_scope().root;
    const auto policy = isolation::resolve(composed->settings.value("policy", nlohmann::json()), root, subos, root);
    if (auto taken = isolation::take(isolation::state_file(root, subos), policy); !taken) {
        log::error("{}", taken.error());
        return 1;
    }
    return 0;
}

}  // namespace xlings::view::declared
