module xlings.core.view.late;

import std;
import luban.okelf;

namespace xlings::view::late {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kInside = "/xlings/";

fs::path here(const fs::path& home, const fs::path& target) {
    const auto text = target.generic_string();
    return text.starts_with(kInside) ? home / text.substr(kInside.size()) : target;
}

// The libraries' names a view gives its programs by the list.
bool lists(const fs::path& usr, std::string_view soname) {
    std::error_code ec;
    return std::ranges::any_of(std::array{"lib", "lib64"}, [&](const char* dir) { return !fs::is_directory(usr / dir, ec) ? false : fs::exists(fs::symlink_status(usr / dir / soname, ec)); });
}

// Whether the search path the file carries leads to it, `$ORIGIN` being where the file is.
bool finds_itself(const fs::path& home, const fs::path& file, std::string_view paths, std::string_view soname) {
    for (const auto part : std::views::split(paths, ':')) {
        std::string dir(std::string_view(part.begin(), part.end()));
        for (const std::string_view word : {"${ORIGIN}", "$ORIGIN"})
            if (const auto at = dir.find(word); at != std::string::npos) dir.replace(at, word.size(), file.parent_path().generic_string());
        std::error_code ec;
        if (!dir.empty() && fs::exists(here(home, dir) / soname, ec)) return true;
    }
    return false;
}

// The first library `file` finds by the list of `next` alone, which `base` does not have.
std::optional<std::string> by_the_list(const fs::path& home, const fs::path& file, const fs::path& base, const fs::path& next) {
    const auto elf = luban::okelf::inspect(file);
    if (!elf || elf->interpreter.empty()) return std::nullopt;
    const auto it = std::ranges::find_if(elf->needed, [&](const std::string& soname) {
        return !finds_itself(home, file, elf->rpath.value_or(""), soname) && !finds_itself(home, file, elf->runpath.value_or(""), soname)
            && !lists(base, soname) && lists(next, soname);
    });
    return it == elf->needed.end() ? std::nullopt : std::optional(*it);
}

}  // namespace

std::vector<Program> programs(const fs::path& home, const fs::path& base, const fs::path& next) {
    std::vector<Program> out;
    std::map<fs::path, std::optional<std::string>> asked;   // one file may be several programs
    std::error_code ec;
    for (fs::directory_iterator it(next / "bin", ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code each;
        const auto target = fs::read_symlink(it->path(), each);
        if (each || fs::read_symlink(base / "bin" / it->path().filename(), each) == target) continue;
        const auto file = fs::canonical(here(home, target), each);
        if (each) continue;
        const auto [known, unknown] = asked.try_emplace(file);
        if (unknown) known->second = by_the_list(home, file, base, next);
        if (known->second) out.push_back({it->path().filename().string(), *known->second});
    }
    std::ranges::sort(out, {}, &Program::name);
    return out;
}

std::string said(const std::vector<Program>& programs, std::string_view system) {
    constexpr std::size_t kNamed = 3;
    std::string names;
    for (std::size_t i = 0; i < std::min(programs.size(), kNamed); ++i) names += (names.empty() ? "" : ", ") + programs[i].name;
    if (programs.size() > kNamed) names += std::format(" and {} more", programs.size() - kNamed);
    const bool one = programs.size() == 1;
    return std::format("{} {} {} by the list of libraries, which a run of {} keeps from its start: {} from the next one on", names, one ? "finds" : "find",
                       one ? programs.front().library : "a library", system, one ? "it starts" : "they start");
}

}  // namespace xlings::view::late
