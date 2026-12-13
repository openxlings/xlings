export module xlings.confine.provider;

import std;
import luban.platform;
import luban.subos.spec;

// Providers translate a SandboxSpec and decide nothing (design §16-§17).
//
// Each one is a pure function of the spec, so the argv a sandbox runs with is
// a golden-testable value. A capability the spec asks for that a backend
// cannot express is the COMPILER's problem (it reports it as unmet); a
// provider that silently dropped one would be a second, invisible policy.
namespace xlings::confine::provider { namespace spec = luban::subos::spec; }

export namespace xlings::confine::provider {

// `bwrap ... -- <argv>`. A spec that blocks terminal injection has the
// program inside put the filter up (session-init; process_env says so): no
// descriptor is handed to bwrap by its number.
std::vector<std::string> bwrap_argv(const luban::subos::spec::SandboxSpec& s);

// `proot -r <root> --bind=... --cwd=... <argv>`. proot has no read-only bind
// and no namespaces: it is a view, not a boundary.
std::vector<std::string> proot_argv(const luban::subos::spec::SandboxSpec& s);

// The environment the backend process is started with: exactly spec.env
// when the spec clears it, otherwise `inherited` with spec.env on top.
std::map<std::string, std::string> process_env(const luban::subos::spec::SandboxSpec& s,
                                               const std::map<std::string, std::string>& inherited);

// `pasta --config-net ... ` without its target PID (the host that starts it
// appends `--pid`): the nat options the spec asks for, and the identity pasta
// joins the namespace as. `supervisor` is the process that creates the
// namespace and starts pasta. Started as root in the initial user namespace,
// passt drops to nobody before it joins (isolate_user), and nobody cannot open
// /proc/<pid>/ns/user of a namespace root made (xlings#732); a root supervisor
// therefore runs it as the namespace's owner, `--runas <uid>:<gid>`.
std::vector<std::string> pasta_args(const luban::subos::spec::SandboxSpec& s,
                                    const luban::platform::UserIds& supervisor);

}  // namespace xlings::confine::provider
