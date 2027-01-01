module libxlings.layout;

import std;
import libxlings.package;
import xlings.core.platforms;
import xlings.core.xim.catalog;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;

namespace libxlings::layout {

std::string store_name(const PackageRef& package) {
    return xlings::xim::package_store_name(package.ns, package.name);
}

std::filesystem::path payload_dir(const std::filesystem::path& store, const PackageRef& package) {
    return store / store_name(package) / xlings::platforms::key(package.platform, package.version);
}

std::optional<PackageRef> payload_of(std::string_view dir) {
    const auto found = xlings::xvm::coordinate_from_payload_path(dir);
    if (!found || found->empty()) return std::nullopt;
    const auto release = xlings::platforms::split(found->version);
    return PackageRef{.ns = found->ns, .name = found->package, .version = release.version, .platform = release.platform};
}

std::expected<std::vector<Entry>, std::string> entries(const std::filesystem::path& store) {
    namespace fs = std::filesystem;
    std::vector<Entry> out;
    std::error_code ec;
    if (!fs::exists(store, ec)) return out;
    for (fs::directory_iterator names(store, ec), end; !ec && names != end; names.increment(ec)) {
        std::error_code e;
        if (!names->is_directory(e)) continue;
        for (fs::directory_iterator versions(names->path(), e), vend; !e && versions != vend; versions.increment(e)) {
            std::error_code d;
            if (!versions->is_directory(d) || fs::is_empty(versions->path(), d)) continue;
            // A store need not be named `xpkgs`; the identity is its two last components.
            auto ref = payload_of("xpkgs/" + names->path().filename().string() + "/" + versions->path().filename().string());
            if (!ref) continue;
            out.push_back({.package = std::move(*ref), .dir = versions->path()});
        }
        if (e) return std::unexpected(std::format("{}: {}", names->path().string(), e.message()));
    }
    if (ec) return std::unexpected(std::format("{}: {}", store.string(), ec.message()));
    std::ranges::sort(out, [](const Entry& a, const Entry& b) { return a.dir < b.dir; });
    return out;
}

}  // namespace libxlings::layout
