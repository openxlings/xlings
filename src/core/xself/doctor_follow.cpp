// self doctor's check of the version graph (design 2026-12-14, E5): a version that follows a program
// must find it active within the range it requires.
module xlings.core.xself.doctor;

import std;
import xlings.core.config;
import xlings.core.xvm.types;
import xlings.core.xvm.graph;

namespace xlings::xself {

std::vector<Finding> detect_follows_(const DoctorState& st) {
    std::vector<Finding> out;
    xvm::graph::Graph graph;
    for (const auto& store : Config::stores()) {
        auto part = xvm::graph::read(store);
        graph.edges.insert(graph.edges.end(), part.edges.begin(), part.edges.end());
    }
    if (graph.edges.empty()) return out;
    const auto plane = xvm::graph::plane_of(st.db, st.ws);
    std::map<std::string, std::vector<std::string>> installed;
    for (const auto& [target, info] : st.db)
        for (const auto& [key, data] : info.versions) {
            const auto package = xvm::graph::package_of(data);
            if (package.empty()) continue;
            auto& versions = installed[package];
            const auto version = xvm::strip_namespace(key);
            if (std::ranges::find(versions, version) == versions.end()) versions.push_back(version);
        }
    for (const auto& broken : xvm::graph::outside(graph, plane, installed)) {
        const auto active = std::ranges::find(plane, broken.package, &xvm::graph::Node::package);
        Finding finding;
        finding.kind = FindingKind::FollowOutsideRange;
        finding.level = FindingLevel::Error;
        finding.target = broken.package;
        finding.version = active->version;
        finding.detail = std::format("{} {} follows {} and requires `{}`, and {} is active at {}", broken.dependent.package,
                                     broken.dependent.version, broken.package, broken.range, broken.package, active->version);
        if (!broken.allowed.empty()) finding.remedy = std::format("xlings use {} {}", broken.package, broken.allowed.front());
        out.push_back(std::move(finding));
    }
    return out;
}

}  // namespace xlings::xself
