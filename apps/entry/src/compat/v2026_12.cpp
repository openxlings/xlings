// COMPAT(2026.12.5 -> drop in 2027.6): see v2026_12.cppm.
module xlings.entry.compat.v2026_12;

import std;
import nlohmann.json;

namespace xlings::entry::compat::v2026_12 {

fs::path okb_of_native_registration(const fs::path& payload) {
    std::error_code ec;
    const auto okb = payload / "xlings.okb";
    return fs::is_regular_file(okb, ec) ? okb : fs::path{};
}

std::string selection_in_active_subos(const fs::path& home) {
    const auto read = [](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json();
    };
    const auto cfg = read(home / ".xlings.json");
    if (!cfg.is_object()) return {};
    const auto active = cfg.value("activeSubos", std::string{});
    if (active.empty() || active == "default" || active.find('/') != std::string::npos) return {};
    const auto doc = read(home / "subos" / active / ".xlings.json");
    if (!doc.is_object()) return {};
    const auto ws = doc.find("workspace");
    if (ws == doc.end() || !ws->is_object()) return {};
    const auto it = ws->find("xlings");
    if (it == ws->end()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_object() && it->contains("active") && (*it)["active"].is_string())
        return (*it)["active"].get<std::string>();
    return {};
}

}  // namespace xlings::entry::compat::v2026_12
