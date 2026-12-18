// COMPAT(2026.12.5 -> drop in 2027.6): see self_registration.cppm.
module xlings.compat.self_registration;

import std;
import luban.subos.home_view;
import nlohmann.json;
import luban.platform;
import luban.subos.roles;
import xlings.core.subos.root;
import xlings.entry.resolve;

namespace xlings::compat::self_registration::v2026_12 {

namespace {

nlohmann::json read_(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json();
}

std::vector<std::string> instances_(const fs::path& home) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(luban::subos::HomeView{home}.subos_root(), ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name == "current" || name.starts_with('.') || !it->is_directory(ec) || it->is_symlink(ec)) continue;
        out.push_back(name);
    }
    std::ranges::sort(out);
    return out;
}

bool rootfs_(const fs::path& home, const std::string& name) {
    const auto kind = xlings::subos_root::read_kind(home, name);
    return kind && *kind == luban::subos::roles::Kind::Rootfs;
}

std::string selection_(const nlohmann::json& doc) {
    if (!doc.is_object() || !doc.contains("workspace") || !doc["workspace"].is_object()) return {};
    const auto& ws = doc["workspace"];
    if (!ws.contains("xlings")) return {};
    const auto& v = ws["xlings"];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_object() && v.contains("active") && v["active"].is_string()) return v["active"].get<std::string>();
    return {};
}

std::string expand_(std::string path, const fs::path& home) {
    constexpr std::string_view marker = "${XLINGS_HOME}";
    if (path.starts_with(marker)) path = home.string() + path.substr(marker.size());
    return path;
}

// The older client's registrations: not `format = "ok"`, with `xlings.okb` at the payload root.
std::vector<std::string> older_registrations_(const fs::path& home, const nlohmann::json& cfg) {
    std::vector<std::string> keys;
    if (!cfg.is_object() || !cfg.contains("versions") || !cfg["versions"].is_object()) return keys;
    const auto& v = cfg["versions"];
    if (!v.contains("xlings") || !v["xlings"].is_object() || !v["xlings"].contains("versions")) return keys;
    const auto& entries = v["xlings"]["versions"];
    if (!entries.is_object()) return keys;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (!it->is_object() || it->value("format", std::string{}) == "ok") continue;
        std::error_code ec;
        if (fs::is_regular_file(fs::path(expand_(it->value("path", std::string{}), home)) / "xlings.okb", ec))
            keys.push_back(it.key());
    }
    return keys;
}

void write_(const fs::path& file, const nlohmann::json& doc) {
    luban::platform::write_file_atomic(file.string(), doc.dump(2));
}

}  // namespace

bool stale(const fs::path& home) {
    if (!older_registrations_(home, read_(home / ".xlings.json")).empty()) return true;
    for (const auto& name : instances_(home)) {
        if (name == "default" || rootfs_(home, name)) continue;
        if (!selection_(read_(luban::subos::HomeView{home}.instance(name) / ".xlings.json")).empty()) return true;
    }
    return false;
}

std::expected<std::string, std::string> bring(const fs::path& home) {
    std::vector<std::string> said;
    // The registrations.
    auto cfg = read_(home / ".xlings.json");
    if (const auto keys = older_registrations_(home, cfg); !keys.empty()) {
        for (const auto& key : keys) {
            auto& entry = cfg["versions"]["xlings"]["versions"][key];
            entry["format"] = "ok";
            entry["file"] = "xlings.okb";
        }
        try {
            write_(home / ".xlings.json", cfg);
        } catch (const std::exception& e) {
            return std::unexpected((home / ".xlings.json").string() + ": " + e.what());
        }
        // The versions file is derived from the home config's field and would now disagree with it:
        // removed, the next write makes it again from the config (derived state, design D145).
        std::error_code ec;
        fs::remove(home / "data" / "versions.json", ec);
        said.push_back(std::format("{} xlings registration(s) name their okb", keys.size()));
    }
    // The selection: the default SubOS's, else the active SubOS's, else the newest any SubOS names.
    const auto defaultFile = luban::subos::HomeView{home}.instance("default") / ".xlings.json";
    auto defaultDoc = read_(defaultFile);
    std::string chosen = selection_(defaultDoc);
    const auto active = cfg.is_object() ? cfg.value("activeSubos", std::string{}) : std::string{};
    std::vector<std::pair<std::string, std::string>> others;   // overlay SubOS, its selection
    for (const auto& name : instances_(home)) {
        if (name == "default" || rootfs_(home, name)) continue;
        if (auto s = selection_(read_(luban::subos::HomeView{home}.instance(name) / ".xlings.json")); !s.empty()) others.emplace_back(name, s);
    }
    if (chosen.empty() && !others.empty()) {
        for (const auto& [name, s] : others)
            if (name == active) chosen = s;
        if (chosen.empty())
            for (const auto& [name, s] : others)
                if (chosen.empty() || xlings::entry::resolve::compare_versions(s.substr(s.find(':') + 1),
                                                                               chosen.substr(chosen.find(':') + 1)) > 0)
                    chosen = s;
        if (!defaultDoc.is_object()) defaultDoc = nlohmann::json::object();
        if (!defaultDoc.contains("workspace") || !defaultDoc["workspace"].is_object())
            defaultDoc["workspace"] = nlohmann::json::object();
        defaultDoc["workspace"]["xlings"] = chosen;
        try {
            write_(defaultFile, defaultDoc);
        } catch (const std::exception& e) {
            return std::unexpected(defaultFile.string() + ": " + e.what());
        }
        said.push_back(std::format("the home selects xlings {}", chosen));
    }
    for (const auto& [name, s] : others) {
        const auto file = luban::subos::HomeView{home}.instance(name) / ".xlings.json";
        auto doc = read_(file);
        if (!doc.is_object() || !doc.contains("workspace") || !doc["workspace"].is_object()) continue;
        doc["workspace"].erase("xlings");
        try {
            write_(file, doc);
        } catch (const std::exception& e) {
            return std::unexpected(file.string() + ": " + e.what());
        }
    }
    if (!others.empty()) said.push_back(std::format("{} SubOS(es) follow the home's xlings", others.size()));
    if (said.empty()) return std::string("the home's xlings registration is current");
    std::string line;
    for (const auto& s : said) line += (line.empty() ? "" : "; ") + s;
    return line;
}

std::vector<fs::path> writes(const fs::path& home) {
    std::vector<fs::path> out{home / ".xlings.json"};
    for (const auto& name : instances_(home)) out.push_back(luban::subos::HomeView{home}.instance(name) / ".xlings.json");
    return out;
}

}  // namespace xlings::compat::self_registration::v2026_12
