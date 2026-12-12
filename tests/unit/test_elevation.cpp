// Administrator rights are asked for only where somebody can answer.
import xlings.test.support;
import std;
import xlings.platform;
import xlings.subos.door;
import xlings.core.xself.repair;

import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace door = xlings::subos::door;

UTest Elevation__AgentModeAsksNobody{"Elevation.AgentModeAsksNobody", tag{"area:subos"}, clause{"ELEVATION-NOBODY-TO-ASK"}, [] {
    xlings::platform::set_env_variable("XLINGS_AGENT_MODE", "1");
    expect(!static_cast<bool>(door::can_ask()));
    xlings::platform::unset_env_variable("XLINGS_AGENT_MODE");
    const auto line = door::nobody_to_ask("mounting the home image of 'box'", "xlings subos use box");
    expect(ne(line.find("xlings subos use box"), std::string::npos)) << line;
}};

UTest Elevation__RepairChildrenReadNothingFromTheTerminal{"Elevation.RepairChildrenReadNothingFromTheTerminal", tag{"area:self"}, clause{"ELEVATION-NOBODY-TO-ASK"}, [] {
    const auto suffix = xlings::xself::quiet_suffix();
    expect(ne(suffix.find(std::format("<{}", xlings::platform::null_device())), std::string::npos)) << suffix;
    if constexpr (mcpplibs::os::is_posix) {
        // The child sees agent mode; the parent's environment is restored.
        const int rc = xlings::xself::run_unattended("test \"$XLINGS_AGENT_MODE\" = 1");
        expect(eq(rc, 0));
        expect(eq(std::getenv("XLINGS_AGENT_MODE"), nullptr));
    }
}};
