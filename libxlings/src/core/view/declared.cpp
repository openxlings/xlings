module xlings.core.view.declared;

import std;
import nlohmann.json;
import xlings.core.config;
import xlings.core.diag;
import xlings.core.log;
import xlings.core.view.declaration;
import xlings.core.view.envs;
import xlings.core.platforms;
import xlings.core.view.isolation;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;

namespace xlings::view::declared {

static_assert(lock::kDefaultIndex == xvm::kDefaultNamespace);

namespace {

namespace fs = std::filesystem;

std::filesystem::path declaration_() {
    return declaration_file(Config::project_dir(), Config::project_variant());
}

// The versions the locks keep (XL-4): the files the SubOS is built on first, its own rows over theirs.
std::vector<std::pair<std::string, std::string>> kept_(const std::vector<fs::path>& files, const platforms::Here& here) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& file : files | std::views::reverse) {
        std::error_code ec;
        if (!fs::is_regular_file(lock_file(file), ec)) continue;
        const auto held = lock::read(lock_file(file));
        if (!held) continue;
        for (const auto& [id, version] : lock::pins(*held, here)) {
            const auto at = std::ranges::find_if(out, [&](const auto& p) { return p.first == id; });
            if (at == out.end()) out.emplace_back(id, version);
            else at->second = version;
        }
    }
    return out;
}

// Its own lock against the declaration (XL-5); a file that is not there is no lock.
bool stale_(const fs::path& declaration, const nlohmann::json& workspace, const platforms::Here& here) {
    const auto file = lock_file(declaration);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
    const auto held = lock::read(file);
    std::string why;
    if (!held) why = held.error();
    else if (const auto problems = lock::check(*held, here, declared_on(workspace, here)); !problems.empty())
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

std::string package_of_(const std::string& target) { return lock::normalize(target.substr(0, target.find('@'))); }
std::string command_of_(const std::string& target) {
    const auto package = package_of_(target);
    return package.substr(package.rfind(':') + 1);
}

// The package whose version serves `command` in the scope now; empty when none does.
std::string serving_(const std::string& command) {
    const auto db = Config::versions();
    const auto key = xvm::get_active_version(Config::workspace(), command);
    if (key.empty() || !xvm::has_version(db, command, key)) return {};
    const auto of = xvm::package_of(db, command, key);
    return lock::normalize(of.ns + ":" + of.package);
}

}  // namespace

std::vector<std::string> targets(const nlohmann::json& workspace, const fs::path& file, const platforms::Here& here) {
    const auto held = lock::read(lock_file(file));
    auto out = lock::targets(held ? *held : lock::Lock{}, here, declared_on(workspace, here));
    std::map<std::string, int> declared;
    for (const auto& target : out) ++declared[command_of_(target)];
    for (const auto& [command, count] : declared) {
        if (count < 2) continue;
        const auto serving = serving_(command);
        const auto is = [&](const std::string& package) {
            return std::ranges::find_if(out, [&](const std::string& t) { return command_of_(t) == command && package_of_(t) == package; });
        };
        auto last = is(serving);
        if (last == out.end()) last = is(command);
        if (last != out.end()) std::ranges::rotate(last, last + 1, out.end());
    }
    return out;
}

std::expected<Ask, int> ask(const platforms::Here& here) {
    const auto declaration = declaration_();
    const auto composed = composed_(declaration);
    if (!composed) return std::unexpected(1);
    const auto workspace = composed->settings.value("workspace", nlohmann::json::object());
    if (stale_(declaration, workspace, here)) return std::unexpected(1);
    return Ask{.targets = targets(workspace, declaration, here),
               .pins = kept_(composed->files, here)};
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
