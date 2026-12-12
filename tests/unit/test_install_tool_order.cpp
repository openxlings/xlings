import xlings.test.support;
import std;
import xlings.core.xim.resolver;
import xlings.core.xim.libxpkg.types.type;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace xim = xlings::xim;

namespace {
xim::PlanNode node(std::string name) {
    xim::PlanNode result;
    result.name = name;
    result.version = "1";
    result.namespaceName = "xim";
    result.canonicalName = "xim:" + name;
    return result;
}
std::vector<std::string> names(const xim::InstallPlan& plan) {
    std::vector<std::string> result;
    for (const auto& item : plan.nodes) result.push_back(item.name);
    return result;
}
}

UTest InstallToolOrder__RelocationToolRunsBeforeConsumersWithoutChangingTheirRuntimeClosure{"InstallToolOrder.RelocationToolRunsBeforeConsumersWithoutChangingTheirRuntimeClosure", tag{"area:xim"}, clause{"DOM-ELFPATCH-FAILCLOSED"}, [] {
    xim::InstallPlan plan;
    auto xz = node("xz");
    xz.deps = {"glibc"};
    xz.runtime_deps = {"glibc"};
    xz.depEdges = {{"glibc", xim::DepKind::Runtime, "xim:glibc@1"}};
    plan.nodes = {node("glibc"), xz, node("patchelf")};
    expect(fatal(static_cast<bool>(xim::require_install_tool(plan, "xim:patchelf@1"))));
    expect(eq(names(plan), (std::vector<std::string>{"patchelf", "glibc", "xz"})));
    expect(eq(plan.nodes.back().runtime_deps, (std::vector<std::string>{"glibc"})));
    expect(eq(plan.nodes.back().deps, (std::vector<std::string>{"glibc"})));
    expect(eq(plan.nodes.back().depEdges.back().kind, xim::DepKind::Build));
}};

UTest InstallToolOrder__TheToolsOwnDependenciesPrecedeItWithoutCreatingABootstrapCycle{"InstallToolOrder.TheToolsOwnDependenciesPrecedeItWithoutCreatingABootstrapCycle", tag{"area:xim"}, clause{"DOM-ELFPATCH-FAILCLOSED"}, [] {
    xim::InstallPlan plan;
    auto tool = node("patchelf");
    tool.depEdges = {{"glibc", xim::DepKind::Runtime, "xim:glibc@1"}};
    plan.nodes = {node("xz"), tool, node("glibc")};
    expect(fatal(static_cast<bool>(xim::require_install_tool(plan, "xim:patchelf@1"))));
    expect(eq(names(plan), (std::vector<std::string>{"glibc", "patchelf", "xz"})));
    expect(static_cast<bool>(plan.nodes.front().depEdges.empty()));
}};

UTest InstallToolOrder__MissingToolsDependenciesAndCyclesLeaveThePlanUnchanged{"InstallToolOrder.MissingToolsDependenciesAndCyclesLeaveThePlanUnchanged", tag{"area:xim"}, clause{"DOM-ELFPATCH-FAILCLOSED"}, [] {
    xim::InstallPlan plan;
    plan.nodes = {node("xz")};
    expect(!static_cast<bool>(xim::require_install_tool(plan, "xim:patchelf@1")));
    expect(eq(names(plan), (std::vector<std::string>{"xz"})));
    auto tool = node("patchelf");
    tool.depEdges = {{"glibc", xim::DepKind::Runtime, "xim:glibc@1"}};
    plan.nodes.push_back(tool);
    expect(!static_cast<bool>(xim::require_install_tool(plan, "xim:patchelf@1")));
    auto libc = node("glibc");
    libc.depEdges = {{"patchelf", xim::DepKind::Runtime, "xim:patchelf@1"}};
    plan.nodes.push_back(libc);
    expect(!static_cast<bool>(xim::require_install_tool(plan, "xim:patchelf@1")));
    expect(eq(names(plan), (std::vector<std::string>{"xz", "patchelf", "glibc"})));
    expect(static_cast<bool>(plan.nodes.front().depEdges.empty()));
}};
