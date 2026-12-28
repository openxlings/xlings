module xlings.entry.exec;

import std;
import nlohmann.json;
import mcpplibs.os;

namespace xlings::entry::exec {

namespace {

fs::path& handoff_path() {
    static fs::path path;
    return path;
}

// Bytes as they are, each field ended by a NUL: an argument is a file's name and a value is a person's, and
// neither has to be UTF-8, which JSON holds a string to. The directory, the count of arguments, the arguments,
// then of the environment what changed since this program began, NAME=VALUE, and NAME for one that is gone:
// both sides began with the same, and what a person keeps there (a token) is not written down. An empty field ends
// it: a request without one was cut off.
std::string packed(const Request& request) {
    std::string out = request.cwd.string() + '\0' + std::to_string(request.argv.size()) + '\0';
    for (const auto& arg : request.argv) (out += arg) += '\0';
    std::map<std::string, std::string, std::less<>> before;
    for (const auto& entry : mcpplibs::os::env::variables())
        if (const auto eq = entry.find('=', 1); eq != entry.npos) before.emplace(entry.substr(0, eq), entry.substr(eq + 1));
    for (const auto& [name, value] : request.env) {
        const auto had = before.extract(name);
        if (had.empty() || had.mapped() != value) ((out += name) += '=') += value + '\0';
    }
    for (const auto& name : before | std::views::keys) (out += name) += '\0';
    return out += '\0';
}

// Another file to look at, in the place of a request: this byte, and its name. No request begins with it.
constexpr char kElsewhere = '@';

bool in_memory(const fs::path& name) { return name.native().starts_with(fs::path("/proc/").native()); }

fs::path file_in(const fs::path& home) {
    const auto dir = home / "data" / "runtimedir" / "exec";
    std::error_code ec;
    if (fs::create_directories(dir, ec)) fs::permissions(dir, fs::perms::owner_all, ec);
    std::random_device random;
    return dir / std::format("{:08x}{:08x}{:08x}", random(), random(), random());
}

bool write_whole(const fs::path& file, std::string_view text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    return static_cast<bool>(out);
}

// `whole': the request says where it ends, or it is none. One of before 2026.12.28.2 does not say so, and is a file
// that was given its name when it was written.
std::optional<Taken> unpacked(std::string_view text, bool whole) {
    std::vector<std::string_view> fields;
    for (std::size_t end; (end = text.find('\0')) != text.npos; text.remove_prefix(end + 1))
        fields.push_back(text.substr(0, end));
    std::size_t count = 0;
    if (!text.empty() || fields.size() < 2) return std::nullopt;
    const auto counted = fields[1];
    const auto [last, ec] = std::from_chars(counted.data(), counted.data() + counted.size(), count);
    if (ec != std::errc{} || last != counted.data() + counted.size() || count > fields.size() - 2) return std::nullopt;
    Taken out{.cwd = fs::path(std::string(fields[0])), .argv = {}, .env = {}};
    for (const auto arg : std::span(fields).subspan(2, count)) out.argv.emplace_back(arg);
    auto entries = std::span(fields).subspan(2 + count);
    if (!entries.empty() && entries.back().empty()) entries = entries.first(entries.size() - 1);
    else if (whole) return std::nullopt;
    for (const auto entry : entries) {
        const auto eq = entry.find('=');
        out.env.emplace_back(entry.substr(0, eq), eq == entry.npos ? std::nullopt : std::optional<std::string>(entry.substr(eq + 1)));
    }
    return out;
}

// Between an entry and an image of two releases: an entry of before 2026.12.27.1 names a `.json' file, and an
// image of before writes JSON whatever the name.
std::string json_of(const Request& request) {
    nlohmann::json env = nlohmann::json::array();
    for (const auto& [name, value] : request.env)
        env.push_back(nlohmann::json{{"name", name}, {"value", value}});
    nlohmann::json doc = nlohmann::json::object();
    doc["cwd"] = request.cwd.string();
    doc["argv"] = request.argv;
    doc["env"] = std::move(env);
    return doc.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::optional<Taken> from_json(std::string_view text) {
    const auto doc = nlohmann::json::parse(text, nullptr, false);
    if (!doc.is_object()) return std::nullopt;
    Taken request{.whole = true};
    request.cwd = fs::path(doc.value("cwd", std::string()));
    if (const auto it = doc.find("argv"); it != doc.end() && it->is_array())
        for (const auto& arg : *it)
            if (arg.is_string()) request.argv.push_back(arg.get<std::string>());
    if (const auto it = doc.find("env"); it != doc.end() && it->is_array())
        for (const auto& entry : *it)
            if (entry.is_object())
                request.env.emplace_back(entry.value("name", std::string()), entry.value("value", std::string()));
    if (request.argv.empty()) return std::nullopt;
    return request;
}

}  // namespace

void set_handoff(fs::path file) { handoff_path() = std::move(file); }

fs::path handoff() { return handoff_path(); }

bool request_handoff(const Request& request) {
    const auto& file = handoff_path();
    if (file.empty()) return false;
    const auto text = file.extension() == ".json" ? json_of(request) : packed(request);
    // Where the name is there (memory), it is written; where it is not, it appears with all of the request.
    std::error_code ec;
    if (in_memory(file)) return write_whole(file, text);
    fs::create_directories(file.parent_path(), ec);
    const auto staged = fs::path(file.string() + ".tmp");
    if (write_whole(staged, text) && mcpplibs::os::fs::rename(staged, file, true)) return true;
    fs::remove(staged, ec);
    return false;
}

std::optional<Taken> take_handoff(const fs::path& file) {
    std::string text;
    if (std::ifstream in(file, std::ios::binary); in) text.assign(std::istreambuf_iterator<char>(in), {});
    if (in_memory(file)) {
        if (text.starts_with(kElsewhere)) return take_handoff(fs::path(text.substr(1)));
        return unpacked(text, true);
    }
    std::error_code ec;
    fs::remove(file, ec);
    return text.starts_with('{') ? from_json(text) : unpacked(text, false);
}

Place place_of_request(const fs::path& home) {
    if constexpr (mcpplibs::os::is_linux) {
        std::error_code ec;
        const auto self = fs::read_symlink("/proc/self", ec);
        auto memory = mcpplibs::os::file::anonymous(0);
        // A file's stream is its descriptor there; what the name leads to is looked at, not taken on trust. The
        // number is this process' in the namespace /proc is of, which the image sees through the same /proc.
        if (memory && !self.empty()) {
            const auto name = fs::path("/proc") / self / "fd" / std::to_string(memory->stream().handle());
            if (fs::read_symlink(name, ec).native().starts_with(fs::path("/memfd:").native())) return {std::move(*memory), name};
        }
    }
    return {{}, file_in(home)};
}

fs::path name_for(const fs::path& home, const fs::path& named, bool renames) {
    if (!renames || !in_memory(named)) return named;
    const auto file = file_in(home);
    return write_whole(named, kElsewhere + file.string()) ? file : named;
}

}  // namespace xlings::entry::exec
