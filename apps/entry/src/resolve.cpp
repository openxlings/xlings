module xlings.entry.resolve;

import std;
import mcpplibs.os;
import nlohmann.json;
import xlings.entry.compat.v2026_12;
import xlings.entry.loose_json;

namespace xlings::entry::resolve {

namespace {

nlohmann::json read_json(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return nlohmann::json();
    return loose_json::read(std::string(std::istreambuf_iterator<char>(in), {})).doc;
}

std::string strip_namespace(std::string_view s) {
    const auto at = s.find(':');
    return std::string(at == std::string_view::npos ? s : s.substr(at + 1));
}

std::string expand_home(std::string path, const fs::path& home) {
    constexpr std::string_view marker = "${XLINGS_HOME}";
    if (path.starts_with(marker)) path = home.string() + path.substr(marker.size());
    return path;
}

std::string program_file() {
    if constexpr (mcpplibs::os::is_windows) return "xlings.exe";
    else return "xlings";
}

bool is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

// The version after a door's marker `XLINGS_DOOR_<name>=`, empty where the file has none.
std::string marker_of(const fs::path& file, std::string_view name) {
    if (file.empty() || !is_file(file)) return {};
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    // Assembled, so that this reader's own text is not a marker in the binary that carries it.
    const std::string needle = std::format("XLINGS_DOOR_{}=", name);
    const auto version_at = [](std::string_view buf, std::size_t at) {
        std::string version;
        for (; at < buf.size() && ((buf[at] >= '0' && buf[at] <= '9') || buf[at] == '.'); ++at) version += buf[at];
        return version;
    };
    std::string buf;
    std::vector<char> chunk(1u << 20);
    while (in) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) break;
        buf.append(chunk.data(), got);
        // A marker whose version runs to the end of what was read waits for the next chunk.
        std::size_t done = buf.size() > needle.size() + 32 ? buf.size() - (needle.size() + 32) : 0;
        for (auto at = buf.find(needle); at != std::string::npos; at = buf.find(needle, at + 1)) {
            if (at >= done && in) break;
            if (auto v = version_at(buf, at + needle.size()); !v.empty() && v.front() != '.') return v;
        }
        buf.erase(0, std::min(done, buf.size()));
    }
    return {};
}

// The registration of a version in the record of its release (design 2026-12-29 §3), as the home's configuration has it.
nlohmann::json recorded(const fs::path& home, std::string_view selection) {
    const auto version = strip_namespace(selection);
    const auto record = read_json(home / "data" / "releases" / ("xim-x-xlings@" + version + ".json"));
    if (!record.is_object() || record.value("format", 0) != 1) return {};
    for (const char* section : {"commands", "other"}) {
        const auto entries = record.find(section);
        if (entries == record.end() || !entries->is_object() || !entries->contains("xlings")) continue;
        auto data = (*entries)["xlings"];
        if (!data.is_object() || data.contains("path")) return data;
        const auto dir = fs::path(data.value("at", std::string{})).parent_path();
        data["path"] = (home / "data" / "xpkgs" / "xim-x-xlings" / version / dir).string();
        return data;
    }
    return {};
}

}  // namespace

std::string door_build_of(const fs::path& file) { return marker_of(file, "BUILD"); }

std::string door_okrun_of(const fs::path& file) { return marker_of(file, "OKRUN"); }

std::string selection_of(const fs::path& scope_dir, std::string_view target) {
    const auto active_in = [](const nlohmann::json& map, const std::string& name) -> std::string {
        const auto it = map.is_object() ? map.find(name) : map.end();
        if (!map.is_object() || it == map.end()) return {};
        if (it->is_string()) return it->get<std::string>();
        return it->is_object() && it->contains("active") && (*it)["active"].is_string() ? (*it)["active"].get<std::string>()
                                                                                        : std::string{};
    };
    const auto doc = read_json(scope_dir / ".xlings.json");
    if (doc.is_object() && doc.contains("workspace")) return active_in(doc["workspace"], std::string(target));
    // The selection itself, by package (design 2026-12-29 §4): what the file above is written of while clients read it.
    const auto own = read_json(scope_dir / "packages.json");
    if (!own.is_object() || own.value("format", 0) != 1) return {};
    if (const auto stated = own.find("targets"); stated != own.end() && stated->is_object() && stated->contains(std::string(target)))
        return active_in(*stated, std::string(target));
    return own.contains("packages") ? active_in(own["packages"], "xim:" + std::string(target)) : std::string{};
}

std::string home_selection(const fs::path& home) {
    if (auto own = selection_of(home / "subos" / "default", "xlings"); !own.empty()) return own;
    return compat::v2026_12::selection_in_active_subos(home);
}

Target from_registration(const fs::path& home, std::string_view selection, std::string_view arch,
                         std::string_view source) {
    Target broken{.kind = Target::Kind::Broken, .source = std::string(source)};
    const auto cfg = read_json(home / ".xlings.json");
    const nlohmann::json* entries = nullptr;
    if (cfg.is_object()) {
        if (auto v = cfg.find("versions"); v != cfg.end() && v->is_object())
            if (auto x = v->find("xlings"); x != v->end() && x->is_object())
                if (auto e = x->find("versions"); e != x->end() && e->is_object()) entries = &*e;
    }
    const nlohmann::json* data = nullptr;
    if (entries) {
        for (auto it = entries->begin(); it != entries->end() && !data; ++it)
            if (it.key() == selection) data = &it.value();
        for (auto it = entries->begin(); it != entries->end() && !data; ++it)
            if (strip_namespace(it.key()) == strip_namespace(selection)) data = &it.value();
    }
    nlohmann::json own;
    if (!data) own = recorded(home, selection);
    if (own.is_object()) data = &own;
    if (!data || !data->is_object()) {
        // The selected version where its install places it in the store (a home config reset or
        // edited by hand drops the registration, not the payload): the same version, never another.
        const auto stored = home / "data" / "xpkgs" / "xim-x-xlings" / strip_namespace(selection);
        for (const auto& image : {stored / "lib" / std::string(arch) / "xlings.oke", stored / "xlings.okb"})
            if (is_file(image)) return {.kind = Target::Kind::Image, .file = image, .source = std::string(source)};
        broken.what = std::format("xlings {} is selected ({}) but not registered", selection, source);
        return broken;
    }
    const fs::path payload = expand_home(data->value("path", std::string{}), home);
    if (payload.empty()) {
        broken.what = std::format("the registration of xlings {} names no payload", selection);
        return broken;
    }
    if (data->value("format", std::string{}) == "ok") {
        auto file = data->value("file", std::string{});
        for (auto at = file.find("${arch}"); at != std::string::npos; at = file.find("${arch}", at + arch.size()))
            file.replace(at, 7, arch);
        if (!file.empty() && is_file(payload / file))
            return {.kind = Target::Kind::Image, .file = payload / file, .source = std::string(source)};
        broken.what = std::format("xlings {}: {} is missing", selection, (payload / file).string());
        return broken;
    }
    // An older client's registration of an okb payload (its door and xlings.okb at the root).
    if (auto image = compat::v2026_12::okb_of_native_registration(payload); !image.empty())
        return {.kind = Target::Kind::Image, .file = image, .source = std::string(source)};
    for (const auto& program : {payload / program_file(), payload / "bin" / program_file()}) {
        if (!is_file(program)) continue;
        // The entry of a release: what is selected is that release, whose client is its image.
        if (auto image = image_of_entry(program, arch); !image.empty())
            return {.kind = Target::Kind::Image, .file = image, .source = std::string(source)};
        // A door registered as a program carries no client: the selection names nothing to run, and
        // the images are searched as for a home without registrations.
        if (!door_build_of(program).empty())
            return {.kind = Target::Kind::None, .file = program, .source = std::string(source),
                    .what = std::format("xlings {}: {} is a door, not a client", selection, program.string())};
        return {.kind = Target::Kind::Native, .file = program, .source = std::string(source)};
    }
    broken.what = std::format("xlings {}: no program in {}", selection, payload.string());
    return broken;
}

Target registered(const fs::path& home, const fs::path& scope_dir, std::string_view arch) {
    if (auto own = selection_of(scope_dir, "xlings"); !own.empty())
        return from_registration(home, own, arch, "scope");
    if (auto selected = home_selection(home); !selected.empty())
        return from_registration(home, selected, arch, "home");
    return {};
}

Target unregistered(const fs::path& home, std::string_view arch, const std::vector<fs::path>& beside_entry) {
    std::error_code ec;
    const auto store = home / "data" / "xpkgs" / "xim-x-xlings";
    std::vector<fs::path> versions;
    if (fs::is_directory(store, ec))
        for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_directory(ec)) versions.push_back(it->path());
    std::ranges::sort(versions, [](const fs::path& a, const fs::path& b) {
        return compare_versions(a.filename().string(), b.filename().string()) > 0;
    });
    for (const auto& v : versions)
        for (const auto& image : {v / "lib" / std::string(arch) / "xlings.oke", v / "xlings.okb"})
            if (is_file(image)) return {.kind = Target::Kind::Image, .file = image, .source = "store"};
    for (const auto& image : beside_entry)
        if (is_file(image)) return {.kind = Target::Kind::Image, .file = image, .source = "beside the entry"};
    return {};
}

fs::path package_of(const fs::path& door) {
    const auto dir = door.parent_path();
    const auto loaders = dir.parent_path();
    if (loaders.filename() == "xlings" && loaders.parent_path().filename() == "libexec")
        return loaders.parent_path().parent_path();
    return dir.parent_path();
}

fs::path image_of_entry(const fs::path& entry, std::string_view arch) {
    for (const auto& image : {package_of(entry) / "lib" / std::string(arch) / "xlings.oke", entry.parent_path() / "xlings.okb"})
        if (is_file(image)) return image;
    return {};
}

fs::path door_of(const fs::path& package, std::string_view system) {
    const auto exe = system.starts_with("windows-") ? ".exe" : "";
    return package / "libexec" / "xlings" / std::string(system) / (std::string("xlings-door") + exe);
}

int compare_versions(std::string_view a, std::string_view b) {
    // The platform of a release (`2027.1.2.2+openkal`) is no part of its order.
    a = a.substr(0, a.find('+')), b = b.substr(0, b.find('+'));
    const auto next = [](std::string_view& s) {
        const auto dot = s.find('.');
        auto part = s.substr(0, dot);
        s = dot == std::string_view::npos ? std::string_view{} : s.substr(dot + 1);
        return part;
    };
    const auto numeric = [](std::string_view p) {
        return !p.empty() && std::ranges::all_of(p, [](char c) { return c >= '0' && c <= '9'; });
    };
    while (!a.empty() || !b.empty()) {
        auto pa = next(a), pb = next(b);
        if (pa.empty()) pa = "0";
        if (pb.empty()) pb = "0";
        if (numeric(pa) && numeric(pb)) {
            while (pa.size() > 1 && pa.front() == '0') pa.remove_prefix(1);
            while (pb.size() > 1 && pb.front() == '0') pb.remove_prefix(1);
            if (pa.size() != pb.size()) return pa.size() < pb.size() ? -1 : 1;
        }
        if (const int c = pa.compare(pb); c != 0) return c < 0 ? -1 : 1;
    }
    return 0;
}

}  // namespace xlings::entry::resolve
