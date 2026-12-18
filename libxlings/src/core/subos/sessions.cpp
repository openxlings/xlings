module xlings.core.subos.sessions;

import std;
import mcpplibs.os;
import xlings.compat.sessions;

namespace xlings::subos::sessions {

namespace legacy = xlings::compat::sessions::v2026_12;

std::optional<Info> find(const luban::subos::HomeView& home, std::string_view instance) {
    if (auto live = luban::subos::session::find(home, instance)) return live;
    // A native build speaks the older protocol itself (base's compat); an image asks its door.
    if constexpr (mcpplibs::os::is_openkal) return legacy::find(home, instance);
    return std::nullopt;
}

std::vector<Info> list(const luban::subos::HomeView& home) {
    std::vector<Info> out;
    std::error_code ec;
    const auto root = home.run_root();
    if (!std::filesystem::is_directory(root, ec)) return out;
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (auto i = find(home, it->path().filename().string())) out.push_back(std::move(*i));
    std::ranges::sort(out, {}, &Info::instance);
    return out;
}

bool stop(const luban::subos::HomeView& home, std::string_view instance) {
    if (luban::subos::session::find(home, instance)) return luban::subos::session::stop(home, instance);
    if constexpr (mcpplibs::os::is_openkal) {
        if (auto older = legacy::find(home, instance)) return legacy::stop(home, instance, *older);
    }
    return true;
}

bool older(const Info& info) { return !info.digest.starts_with("sha256:"); }

}  // namespace xlings::subos::sessions
