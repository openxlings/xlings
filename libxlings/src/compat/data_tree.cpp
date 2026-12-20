// COMPAT(0.4 -> drop in 2027.6): see data_tree.cppm.
module xlings.compat.data_tree;

import std;
import mcpplibs.os;
import luban.subos.home_view;
import nlohmann.json;
import luban.platform;
import xlings.core.home_config;

namespace xlings::compat::data_tree::v0_4 {

bool stale(const fs::path& home) {
    std::error_code ec;
    if (fs::exists(luban::subos::HomeView{home}.instance("default") / "bin", ec)) return false;
    for (const auto* name : {"bin", "lib", "xvm"})
        if (fs::exists(home / "data" / name, ec)) return true;
    return false;
}

std::expected<std::string, std::string> bring(const fs::path& home) {
    const auto defaultDir = luban::subos::HomeView{home}.instance("default");
    std::error_code ec;
    fs::create_directories(defaultDir, ec);
    std::vector<std::string> moved;
    for (const auto* name : {"bin", "lib", "xvm"}) {
        const auto src = home / "data" / name;
        if (!fs::exists(src, ec)) continue;
        const auto dst = defaultDir / name;
        fs::rename(src, dst, ec);
        if (ec) {
            ec.clear();
            // The fallback for a rename keeps links as the rename would.
            if (auto copied = mcpplibs::os::fs::copy_tree(src, dst); !copied)
                return std::unexpected(std::format("data/{}: {}", name, copied.error().message()));
            fs::remove_all(src, ec);
        }
        moved.push_back(std::format("data/{}", name));
    }
    fs::create_directories(defaultDir / "usr", ec);
    fs::create_directories(defaultDir / "generations", ec);
    auto committed = update_home_config(home, [](nlohmann::json& json) {
        json["activeSubos"] = "default";
        if (!json.contains("subos") || !json["subos"].is_object()) json["subos"] = nlohmann::json::object();
        json["subos"]["default"] = {{"dir", ""}};
        return true;
    });
    if (!committed) return std::unexpected(std::format("the home config: {}", committed.error()));
    const auto current = luban::subos::HomeView{home}.instance("current");
    fs::remove(current, ec);
    luban::platform::create_directory_link(current, defaultDir);
    std::string line;
    for (const auto& m : moved) line += (line.empty() ? "" : ", ") + m;
    return std::format("{} moved to subos/default", line.empty() ? std::string("nothing") : line);
}

std::vector<fs::path> writes(const fs::path& home) { return {home / ".xlings.json"}; }

}  // namespace xlings::compat::data_tree::v0_4
