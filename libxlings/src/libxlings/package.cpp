module libxlings.package;

import std;
import libxlings.events;
import xlings.libapi;
import xlings.core.platforms;
import xlings.core.xim.catalog;

namespace libxlings {

std::string PackageRef::coordinate() const { return ns.empty() ? name : ns + ":" + name; }

std::string PackageRef::text() const {
    const auto out = coordinate();
    return version.empty() && platform.empty() ? out : std::format("{}@{}", out, xlings::platforms::with(version, platform));
}

Result<PackageRef> parse_package_ref(std::string_view text) {
    // The grammar is the core's: one parser for the command line, the interface and the library.
    const auto parsed = xlings::xim::parse_package_target(std::string(text));
    if (parsed.name.empty() || parsed.name.find(':') != std::string::npos
        || (parsed.explicitNamespace && parsed.namespaceName.empty()))
        return std::unexpected(xlings::libapi::make_problem(
            "libxlings.invalid_ref", "a package reference is `[namespace:]name[@version]`", {},
            {{"text", std::string(text)}}));
    return PackageRef{.ns = parsed.namespaceName, .name = parsed.name, .version = parsed.version, .platform = parsed.platform};
}

}  // namespace libxlings
