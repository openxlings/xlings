// A home of another system may be made somewhere else than where it lies in that system (`--at`). What is
// written into its files states the place it has there, so that the home is usable as it stands once it is
// there: ELF interpreters and run paths, text files and symbolic links, restated once the hooks have run.
export module xlings.core.xim.logical_home;

import std;
import luban.okelf;

export namespace xlings::xim {

// `text` with each mention of `physical` as `logical`, a mention being the whole directory or what is under it.
[[nodiscard]] std::string as_logical(std::string_view text, const std::filesystem::path& physical,
                                     const std::filesystem::path& logical);

// The files and symbolic links under each root, restated. Returns how many were changed. An ELF file has its
// interpreter and run path restated; a text file, each mention; a file holding a NUL byte that is not ELF is
// left. A link into the home becomes relative, so that it holds here and there. What records this machine's
// work (`logs`, `run`) is left.
std::size_t relocate_to_logical(std::span<const std::filesystem::path> roots, const std::filesystem::path& physical,
                                const std::filesystem::path& logical);

}  // namespace xlings::xim

module :private;

namespace xlings::xim {

namespace {

// Each way the machine that writes spells the directory: with `/`, and with its own separator.
std::vector<std::string> spellings_(const std::filesystem::path& path) {
    std::vector<std::string> out{path.generic_string()};
    if (const auto native = path.string(); native != out.front()) out.push_back(native);
    return out;
}

bool mentions_(std::string_view text, const std::filesystem::path& physical, const std::filesystem::path& logical) {
    return as_logical(text, physical, logical) != text;
}

bool relocate_elf_(const std::filesystem::path& file, const std::filesystem::path& physical,
                   const std::filesystem::path& logical) {
    namespace ok = luban::okelf;
    const auto facts = ok::inspect(file);
    if (!facts) return false;
    ok::Edits edits;
    if (mentions_(facts->interpreter, physical, logical))
        edits.interpreter = as_logical(facts->interpreter, physical, logical);
    // Of the two tags the loader takes DT_RUNPATH where a file has both.
    if (const auto& path = facts->runpath ? facts->runpath : facts->rpath;
        path && mentions_(*path, physical, logical))
        edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, as_logical(*path, physical, logical), !facts->runpath};
    return !edits.empty() && ok::edit(file, edits).has_value();
}

bool relocate_link_(const std::filesystem::path& link, const std::filesystem::path& physical,
                    const std::filesystem::path& logical) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto target = fs::read_symlink(link, ec);
    if (ec || !target.is_absolute() || !mentions_(target.generic_string(), physical, logical)) return false;
    auto restated = target.lexically_relative(link.parent_path());
    if (restated.empty()) restated = as_logical(target.generic_string(), physical, logical);
    const bool directory = fs::is_directory(link, ec);
    fs::remove(link, ec);
    if (directory) fs::create_directory_symlink(restated, link, ec);
    else fs::create_symlink(restated, link, ec);
    return !ec;
}

bool relocate_text_(const std::filesystem::path& file, const std::filesystem::path& physical,
                    const std::filesystem::path& logical) {
    constexpr std::uintmax_t kText = 4 * 1024 * 1024;   // no script or configuration is larger
    std::error_code ec;
    if (std::filesystem::file_size(file, ec) > kText || ec) return false;
    std::ifstream in(file, std::ios::binary);
    const std::string content{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    if (content.find('\0') != std::string::npos || !mentions_(content, physical, logical)) return false;
    // In place, so that the file keeps its mode.
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << as_logical(content, physical, logical);
    return out.good();
}

}  // namespace

std::string as_logical(std::string_view text, const std::filesystem::path& physical,
                       const std::filesystem::path& logical) {
    const auto to = logical.generic_string();
    std::string out(text);
    for (const auto& from : spellings_(physical)) {
        if (from.empty() || from == to) continue;
        for (std::size_t at = out.find(from); at != std::string::npos; at = out.find(from, at)) {
            const auto after = at + from.size();
            // `/h/a` is no mention of the home in `/h/ab`.
            const bool whole = after == out.size() || !(std::isalnum(static_cast<unsigned char>(out[after]))
                || out[after] == '_' || out[after] == '-' || out[after] == '.');
            if (!whole) {
                at = after;
                continue;
            }
            out.replace(at, from.size(), to);
            at += to.size();
        }
    }
    return out;
}

std::size_t relocate_to_logical(std::span<const std::filesystem::path> roots, const std::filesystem::path& physical,
                                const std::filesystem::path& logical) {
    namespace fs = std::filesystem;
    if (physical == logical) return 0;
    std::size_t changed = 0;
    for (const auto& root : roots) {
        std::error_code ec;
        std::vector<fs::path> entries;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename();
            if (name == "logs" || name == "run") {
                std::error_code dec;
                if (it->is_directory(dec)) it.disable_recursion_pending();
                continue;
            }
            entries.push_back(it->path());
        }
        for (const auto& path : entries) {
            std::error_code fec;
            const auto status = fs::symlink_status(path, fec);
            if (fec) continue;
            if (fs::is_symlink(status)) changed += relocate_link_(path, physical, logical);
            else if (!fs::is_regular_file(status)) continue;
            else if (luban::okelf::is_elf(path)) changed += relocate_elf_(path, physical, logical);
            else changed += relocate_text_(path, physical, logical);
        }
    }
    return changed;
}

}  // namespace xlings::xim
