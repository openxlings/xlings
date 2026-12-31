module xlings.core.xim.hook_hold;

import std;
import mcpplibs.os;
import luban.platform;
import luban.subos.confine;
import luban.subos.rootfs;
import luban.subos.spec;
import xlings.core.config;
import xlings.core.utils;

namespace xlings::xim::hook_hold {

namespace {

using luban::subos::spec::MountKind;
using luban::subos::spec::MountOp;

// The directories every program writes its passing files to: a start has its own.
constexpr std::array<std::string_view, 2> kPassing{"/tmp", "/var/tmp"};

bool beneath(const fs::path& path, const fs::path& directory) {
    const auto rest = path.lexically_relative(directory);
    return !rest.empty() && !rest.is_absolute() && *rest.begin() != "..";
}

bool can_be_listed(const fs::path& path) {
    std::error_code ec;
    const fs::directory_iterator first(path, ec);
    return !ec;
}

bool directory(const fs::path& path) {
    std::error_code ec;
    return !path.empty() && fs::is_directory(path, ec);
}

std::vector<fs::path> passing() {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto name : kPassing)
        if (directory(name) && !fs::is_symlink(fs::symlink_status(name, ec))) out.emplace_back(name);
    return out;
}

// Of a system, whose views are not written once they are made, its own directories, which the next one is made of; of
// another SubOS and of a project, all of it.
std::vector<fs::path> content_of(const fs::path& scope) {
    if (!directory(scope)) return {};
    if (!luban::subos::rootfs::current(scope)) return {scope};
    std::vector<fs::path> out;
    for (const auto name : {"usr", "lib", "share", "etc", "bin"}) {
        std::error_code ec;
        fs::create_directories(scope / name, ec);
        if (directory(scope / name)) out.push_back(scope / name);
    }
    return out;
}

// The directories among `paths` that lie in no other of them: each place is one a start has to be given, and it is
// given no more than a few.
std::vector<fs::path> outermost(std::vector<fs::path> paths) {
    std::erase_if(paths, [](const fs::path& path) { return !directory(path); });
    for (auto& path : paths) path = path.lexically_normal();
    std::ranges::sort(paths, {}, [](const fs::path& path) { return std::ranges::distance(path); });
    std::vector<fs::path> out;
    for (auto& path : paths)
        if (std::ranges::none_of(out, [&](const fs::path& outer) { return path == outer || beneath(path, outer); })) out.push_back(std::move(path));
    return out;
}

fs::path home_of(const std::map<std::string, std::string>& variables) {
    const auto it = variables.find("HOME");
    return it == variables.end() ? fs::path{} : fs::path(it->second);
}

}  // namespace

std::expected<bool, std::string> wanted() {
    const auto asked = utils::get_env_or_default(std::string(kVariable));
    const auto& word = asked.empty() ? Config::hook_boundary() : asked;
    if (word.empty() || word == kHeld) return true;
    if (word == kOff) return false;
    return std::unexpected(std::format("{} is `{}`; it is `{}` or `{}`", asked.empty() ? std::string_view("the setting hook_boundary") : kVariable,
                                       word, kHeld, kOff));
}

bool has_room_for(const std::vector<MountOp>& mounts) {
    std::vector<fs::path> made;
    for (const auto& m : mounts) {
        if (m.kind == MountKind::TmpOverlay) return false;
        const fs::path at = m.dst;
        std::error_code ec;
        if (!fs::exists(at, ec) && std::ranges::none_of(made, [&](const fs::path& outer) { return beneath(at, outer); })) return false;
        made.push_back(at);
    }
    return true;
}

std::expected<void, std::string> give(const fs::path& download, const fs::path& to) {
    std::error_code ec;
    const auto copied = fs::is_directory(download, ec) ? mcpplibs::os::fs::copy_tree(download, to) : mcpplibs::os::fs::copy_file(download, to);
    if (!copied) return std::unexpected(copied.error().message());
    return {};
}

std::expected<luban::subos::confine::Within, std::string> within(const Hooks& hooks, const fs::path& own) {
    const auto tmp = hooks.scratch / "tmp";
    std::error_code ec;
    fs::create_directories(tmp, ec);
    if (ec) return std::unexpected(std::format("cannot make {}: {}", tmp.string(), ec.message()));
    std::vector<MountOp> mounts{{MountKind::RoBind, "/", "/"}};
    const auto own_here = passing();
    for (const auto& at : own_here) mounts.push_back({MountKind::Bind, tmp.generic_string(), at.generic_string()});
    const auto is_covered = [&](const fs::path& path) { return std::ranges::any_of(own_here, [&](const fs::path& at) { return beneath(path, at); }); };
    // By the name it is given and where that leads: an index is a link in the home to the directory it was added from.
    auto finds = hooks.finds;
    for (const auto& path : hooks.finds) finds.push_back(fs::weakly_canonical(path, ec));
    // One that cannot be read is found by no hook either, and with it in the list nothing would hold the hook.
    std::erase_if(finds, [&](const fs::path& path) { return !is_covered(path) || !can_be_listed(path); });
    for (const auto& path : outermost(std::move(finds)))
        mounts.push_back({MountKind::RoBind, path.generic_string(), path.generic_string()});
    mounts.insert(mounts.end(), hooks.runtime.begin(), hooks.runtime.end());
    auto written = content_of(hooks.scope);
    written.insert(written.end(), {hooks.package, hooks.logs, hooks.scratch});
    written.insert(written.end(), hooks.person.begin(), hooks.person.end());
    for (const auto& path : outermost(std::move(written))) mounts.push_back({MountKind::Bind, path.generic_string(), path.generic_string()});
    luban::subos::spec::SandboxSpec sandbox;
    sandbox.backend = luban::subos::spec::Backend::Openkal;
    sandbox.mounts = std::move(mounts);
    sandbox.cwd = hooks.scratch;
    return luban::subos::confine::within(sandbox, own);
}

std::map<std::string, std::string> environment(const Hooks& hooks, std::map<std::string, std::string> variables) {
    const auto person = home_of(variables);
    variables["TMPDIR"] = passing().empty() ? (hooks.scratch / "tmp").generic_string() : std::string(kPassing.front());
    // A home that is found by HOME alone is found by its own variable when HOME is another directory.
    variables["XLINGS_HOME"] = Config::paths().homeDir.string();
    if (!hooks.person.empty()) return variables;
    const auto home = hooks.scratch / "home";
    std::error_code ec;
    fs::create_directories(home, ec);
    for (fs::directory_iterator it(person, ec), end; !person.empty() && !ec && it != end; it.increment(ec)) {
        std::error_code each;
        if (it->is_regular_file(each)) fs::create_symlink(it->path(), home / it->path().filename(), each);
    }
    if (!variables.contains("XDG_CONFIG_HOME") && directory(person / ".config")) variables["XDG_CONFIG_HOME"] = (person / ".config").generic_string();
    variables["HOME"] = home.generic_string();
    for (const auto& [name, at] : {std::pair{"XDG_CACHE_HOME", ".cache"}, {"XDG_DATA_HOME", ".local/share"}, {"XDG_STATE_HOME", ".local/state"}})
        variables[name] = (home / at).generic_string();
    // Where a program of a session keeps its locks and sockets: beneath the passing files, whose name is short enough
    // for a socket's.
    if (variables.contains("XDG_RUNTIME_DIR")) {
        fs::create_directories(hooks.scratch / "tmp" / "run", ec);
        variables["XDG_RUNTIME_DIR"] = variables["TMPDIR"] + "/run";
    }
    return variables;
}

std::set<std::string> added_at_home(const fs::path& scratch) {
    std::set<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(scratch / "home", ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code each;
        if (!fs::is_symlink(it->symlink_status(each))) out.insert(it->path().filename().string());
    }
    return out;
}

namespace {

// The place a message is about: the last absolute path in it (`<recipe>:11: <path>: Permission denied`,
// `EACCES: permission denied, mkdir '<path>'`).
std::optional<fs::path> place_in_(std::string_view line) {
    constexpr std::string_view kBetween = " \t'\"`", kAfter = ":,;.)";
    std::optional<fs::path> last;
    for (std::size_t at = 0; at < line.size();) {
        const auto end = std::min(line.find_first_of(kBetween, at), line.size());
        auto word = line.substr(at, end - at);
        while (!word.empty() && kAfter.contains(word.back())) word.remove_suffix(1);
        if (const fs::path path{std::u8string(word.begin(), word.end())}; path.is_absolute()) last = path;
        at = end + 1;
    }
    return last;
}

bool may_write_(fs::path place) {
    std::error_code ec;
    while (place.has_relative_path() && !fs::exists(place, ec)) place = place.parent_path();
    return luban::platform::can_write(place);
}

}  // namespace

std::string refused_write(std::string_view output) {
    constexpr std::array<std::string_view, 3> kReadOnly{"read-only file system", "read only file system", "erofs"};
    constexpr std::array<std::string_view, 5> kDenied{"permission denied", "eacces", "operation not permitted", "eperm", "access is denied"};
    std::istringstream lines{std::string(output)};
    for (std::string line; std::getline(lines, line);) {
        auto lower = line;
        std::ranges::transform(lower, lower.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        const auto says = [&](std::string_view word) { return lower.contains(word); };
        const bool readOnly = std::ranges::any_of(kReadOnly, says);
        if (!readOnly && std::ranges::none_of(kDenied, says)) continue;
        const auto place = place_in_(line);
        if (place ? may_write_(*place) : readOnly) return line;
    }
    return {};
}

}  // namespace xlings::xim::hook_hold
