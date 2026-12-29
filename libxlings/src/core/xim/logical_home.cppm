// A home of another system may be made somewhere else than where it lies in that system (`--at`). What is
// written into its files states the place it has there, so that the home is usable as it stands once it is
// there: ELF interpreters and run paths, text files and symbolic links, restated once the hooks have run.
export module xlings.core.xim.logical_home;

import std;
import luban.okelf;
import luban.platform;
import luban.subos.home_view;
import mcpplibs.os;

export namespace xlings::xim {

// `text` with each mention of `physical` as `logical`, a mention being the whole directory or what is under it.
[[nodiscard]] std::string as_logical(std::string_view text, const std::filesystem::path& physical,
                                     const std::filesystem::path& logical);

// The files and symbolic links under each root (a root that is itself a file or a link included), restated.
// Returns how many were changed, or the first that could not be and why: that one is then as it was. An ELF file
// has its interpreter and run path restated; a text file, each mention; a file holding a NUL byte that is not
// ELF is left. A link into the home becomes relative, so that it holds here and there. A file is replaced by one
// written beside it, with its mode and time. The home's records of this machine's work (`<home>/logs`,
// `<home>/run`) are left.
[[nodiscard]] std::expected<std::size_t, std::string> relocate_to_logical(
    std::span<const std::filesystem::path> roots, const std::filesystem::path& physical,
    const std::filesystem::path& logical);

// What a command writes of a home itself, beside the payloads: its SubOSes, their configuration, the run-time
// links, the entry and the records at its top. Nothing where the home lies here.
[[nodiscard]] std::expected<std::size_t, std::string> relocate_home(const std::filesystem::path& physical,
                                                                    const std::filesystem::path& logical);

}  // namespace xlings::xim

module :private;

namespace xlings::xim {

namespace {

namespace fs = std::filesystem;
using Restated = std::expected<bool, std::string>;

// A directory as text names it. One of Windows is named with either separator, written twice where a string is
// escaped (JSON), in whatever mixture the programs that wrote it make; a letter of its name has no case.
struct Named_ {
    std::string text;       // with `/`
    bool windows;           // it begins with a drive

    explicit Named_(const fs::path& path) : text(path.generic_string()) {
        windows = text.size() > 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':'
            && (text[2] == '/' || text[2] == '\\');
        if (windows) std::ranges::replace(text, '\\', '/');
        while (text.size() > 1 && text.ends_with('/')) text.pop_back();
    }
};

// How many characters at `at` are one separator: `/`, a backslash, or two of them (escaped).
std::size_t separator_(std::string_view text, std::size_t at) {
    if (at >= text.size() || (text[at] != '/' && text[at] != '\\')) return 0;
    return text[at] == '\\' && at + 1 < text.size() && text[at + 1] == '\\' ? 2 : 1;
}

char lower_(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

// Where a mention of `directory` that begins at `at` ends, or npos.
std::size_t matches_(std::string_view text, std::size_t at, const Named_& directory) {
    if (!directory.windows)
        return text.substr(at).starts_with(directory.text) ? at + directory.text.size() : std::string_view::npos;
    for (const char c : directory.text) {
        const auto width = c == '/' ? separator_(text, at) : at < text.size() && lower_(text[at]) == lower_(c) ? 1 : 0;
        if (width == 0) return std::string_view::npos;
        at += width;
    }
    return at;
}

// The next mention of `directory` from `at` on: the whole directory, or what is under it. `/h/a` is none in `/h/ab`.
std::optional<std::pair<std::size_t, std::size_t>> mention_(std::string_view text, std::size_t at, const Named_& directory) {
    // What a mention cannot be without, found at once in a long text: the whole name, or the drive's colon.
    const std::string_view sign = directory.windows ? std::string_view(directory.text).substr(1, 1)
                                                    : std::string_view(directory.text);
    const std::size_t before = directory.windows ? 1 : 0;
    for (auto hit = text.find(sign, at + before); hit != std::string_view::npos; hit = text.find(sign, hit + 1)) {
        const auto end = matches_(text, hit - before, directory);
        if (end == std::string_view::npos) continue;
        const bool longer = end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end]))
            || text[end] == '_' || text[end] == '-' || text[end] == '.');
        if (!longer) return std::pair{hit - before, end};
    }
    return std::nullopt;
}

// What follows a directory of Windows in a path, written as another system has it: up to the first character that
// ends a path in text. Returns where it ends.
std::size_t follow_(std::string_view text, std::size_t at, std::string& out) {
    constexpr std::string_view kEnds = "/\\\"'`;:,<>|*?()[]{}=";
    for (auto width = separator_(text, at); width != 0; width = separator_(text, at)) {
        out += '/';
        at += width;
        while (at < text.size() && static_cast<unsigned char>(text[at]) > ' ' && kEnds.find(text[at]) == std::string_view::npos)
            out += text[at++];
    }
    return at;
}

bool mentions_(std::string_view text, const fs::path& physical) {
    const Named_ directory(physical);
    return !directory.text.empty() && mention_(text, 0, directory).has_value();
}

std::unexpected<std::string> cannot_(const fs::path& path, std::string_view why) {
    return std::unexpected(std::format("cannot restate {}: {}", path.string(), why));
}

fs::path beside_(const fs::path& path) {
    return path.parent_path() / std::format(".{}.xlings-restate", path.filename().string());
}

// `from` takes the place of `to`. Where one rename does not do it (on Windows, over a directory link or a
// file that may not be written), `to` is moved aside first and put back if `from` does not arrive.
std::error_code replace_(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) return ec;
    const auto aside = fs::path(beside_(to).concat(".old"));
    std::error_code moved;
    fs::rename(to, aside, moved);
    if (moved) return ec;
    fs::rename(from, to, ec);
    std::error_code ignored;
    if (ec) fs::rename(aside, to, ignored);
    else fs::remove(aside, ignored);
    return ec;
}

Restated relocate_link_(const fs::path& link, const fs::path& physical, const fs::path& logical) {
    std::error_code ec;
    const auto target = fs::read_symlink(link, ec);
    if (ec) return cannot_(link, ec.message());
    // A home of Windows may be written by an image, to which a path with a drive is a relative name.
    if (!mentions_(target.generic_string(), physical)) return false;
    auto restated = fs::path(Named_(target).text).lexically_relative(Named_(link.parent_path()).text);
    if (restated.empty()) restated = as_logical(target.generic_string(), physical, logical);
    const bool directory = fs::is_directory(link, ec);
    const auto made = beside_(link);
    fs::remove(made, ec);
    if (directory) fs::create_directory_symlink(restated, made, ec);
    else fs::create_symlink(restated, made, ec);
    if (ec) return cannot_(link, ec.message());
    if (const auto failed = replace_(made, link)) {
        fs::remove(made, ec);
        return cannot_(link, failed.message());
    }
    return true;
}

Restated relocate_elf_(const fs::path& file, const fs::path& physical, const fs::path& logical) {
    namespace ok = luban::okelf;
    const auto facts = ok::inspect(file);
    if (!facts) return cannot_(file, facts.error().reason);
    ok::Edits edits;
    if (mentions_(facts->interpreter, physical))
        edits.interpreter = as_logical(facts->interpreter, physical, logical);
    // Of the two tags the loader takes DT_RUNPATH where a file has both.
    if (const auto& path = facts->runpath ? facts->runpath : facts->rpath;
        path && mentions_(*path, physical))
        edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, as_logical(*path, physical, logical), !facts->runpath};
    if (edits.empty()) return false;
    std::error_code ec;
    const auto written = fs::last_write_time(file, ec);
    if (ec) return cannot_(file, ec.message());
    // Writes beside the file and renames over it, keeping its mode.
    if (const auto edited = ok::edit(file, edits); !edited) return cannot_(file, edited.error().reason);
    fs::last_write_time(file, written, ec);
    if (ec) return cannot_(file, ec.message());
    return true;
}

Restated relocate_text_(const fs::path& file, std::string_view content, const fs::path& physical,
                        const fs::path& logical) {
    std::error_code ec;
    const auto permissions = fs::status(file, ec).permissions();
    if (ec) return cannot_(file, ec.message());
    const auto written = fs::last_write_time(file, ec);
    if (ec) return cannot_(file, ec.message());
    const auto made = beside_(file);
    const auto discard = [&](std::string_view why) {
        std::error_code ignored;
        fs::remove(made, ignored);
        return cannot_(file, why);
    };
    fs::remove(made, ec);
    // A copy that may be written whatever the file is, and may be started where the file may.
    if (const auto copied = mcpplibs::os::fs::copy_file(file, made); !copied) return discard(copied.error().message());
    {
        std::ofstream out(made, std::ios::binary | std::ios::trunc);
        out << as_logical(content, physical, logical);
        if (!out.flush()) return discard("it cannot be written beside itself");
    }
    // The time first: a file that may not be written may not have its time set either.
    fs::last_write_time(made, written, ec);
    if (ec) return discard(ec.message());
    // The whole mode, natively: an image keeps only whether a file may be started, which the copy has.
    if constexpr (!mcpplibs::os::is_image) {
        fs::permissions(made, permissions, ec);
        if (ec) return discard(ec.message());
    }
    if (const auto failed = replace_(made, file)) return discard(failed.message());
    return true;
}

Restated relocate_file_(const fs::path& file, const fs::path& physical, const fs::path& logical) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return cannot_(file, "it cannot be read");
    const std::string content{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) return cannot_(file, "it cannot be read");
    in.close();
    if (!mentions_(content, physical)) return false;
    if (content.starts_with("\x7f" "ELF")) return relocate_elf_(file, physical, logical);
    if (content.find('\0') != std::string::npos) return false;
    return relocate_text_(file, content, physical, logical);
}

}  // namespace

std::string as_logical(std::string_view text, const std::filesystem::path& physical,
                       const std::filesystem::path& logical) {
    const Named_ from(physical), to(logical);
    std::string out;
    std::size_t at = 0;
    if (!from.text.empty() && from.text != to.text)
        while (const auto found = mention_(text, at, from)) {
            out += text.substr(at, found->first - at);
            out += to.text;
            // A path of another system has that system's separators to its end.
            at = from.windows && !to.windows ? follow_(text, found->second, out) : found->second;
        }
    out += text.substr(at);
    return out;
}

std::expected<std::size_t, std::string> relocate_to_logical(std::span<const std::filesystem::path> roots,
                                                            const std::filesystem::path& physical,
                                                            const std::filesystem::path& logical) {
    if (physical == logical) return 0;
    const std::array records{physical / "logs", physical / "run"};
    std::vector<fs::path> entries;
    for (const auto& root : roots) {
        std::error_code ec;
        const auto status = fs::symlink_status(root, ec);
        if (status.type() == fs::file_type::not_found) continue;
        if (ec) return cannot_(root, ec.message());
        if (!fs::is_directory(status)) {
            entries.push_back(root);
            continue;
        }
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (std::ranges::find(records, it->path()) != records.end()) it.disable_recursion_pending();
            else entries.push_back(it->path());
        }
        if (ec) return cannot_(root, ec.message());
    }
    // Gathered before anything is written: the files written beside others are not walked.
    std::size_t changed = 0;
    for (const auto& path : entries) {
        std::error_code ec;
        const auto status = fs::symlink_status(path, ec);
        if (ec) return cannot_(path, ec.message());
        Restated done = false;
        if (fs::is_symlink(status)) done = relocate_link_(path, physical, logical);
        else if (fs::is_regular_file(status)) done = relocate_file_(path, physical, logical);
        if (!done) return std::unexpected(std::move(done.error()));
        changed += *done;
    }
    return changed;
}

std::expected<std::size_t, std::string> relocate_home(const std::filesystem::path& physical,
                                                      const std::filesystem::path& logical) {
    const luban::subos::HomeView view{physical};
    // The generations of the run-time links, not `abi` alone: that is a link to one of them, and a link is
    // restated from where it lies.
    const std::array roots{view.subos_root(), view.config_root(), physical / "abi.gen", physical / "abi",
                           physical / "bin", physical / ".xlings.json", physical / ".xlings-home",
                           physical / "abi.json", physical / "data" / "versions.json",
                           physical / "data" / "releases", physical / "data" / "releases.index"};
    return relocate_to_logical(roots, physical, logical);
}

}  // namespace xlings::xim
