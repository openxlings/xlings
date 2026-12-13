module xlings.confine.linux_proot;

import std;
import xlings.confine.implementation;
import xlings.confine.common;
import luban.subos.home_view;
import luban.subos.caps;
import xlings.subos.intent;
import luban.subos.policy;
import luban.subos.spec;

namespace xlings::confine::backends {

namespace policy = luban::subos::policy;
using sp::MountKind;

Implementation linux_proot() {
    Implementation impl;
    impl.backend = sp::Backend::Proot;
    impl.name = "linux-proot";
    impl.available = [](const Caps& caps, const in::Intent& i, fs::path& chosen) -> std::optional<sp::Unmet> {
        if (!caps.proot) return sp::Unmet{"backend", "proot not installed", "xlings install proot", luban::subos::policy::Need::Must};
        if (i.persist != sp::Persist::All)
            return sp::Unmet{"persist", "keeping nothing of a session needs bwrap's memory overlay",
                             "xlings install bwrap", luban::subos::policy::Need::Must};
        if (i.storage != sp::Storage::Shared) {
            std::string hint = "xlings install bwrap";
            if (caps.bwrap && !caps.bwrap->usable) hint = "xlings self doctor --isolation";
            return sp::Unmet{"storage",
                             std::string(sp::to_string(i.storage))
                                 + " storage requires bwrap (proot does not support mount namespace)",
                             hint, luban::subos::policy::Need::Must};
        }
        chosen = caps.proot->bin;
        return std::nullopt;
    };
    impl.view = [](const in::Intent& i, const HomeView& home, sp::SandboxSpec& s) -> std::optional<sp::Unmet> {
        // proot passes /proc, /sys and /dev through whole; --gpu is a no-op.
        s.mounts.push_back({MountKind::Bind, "/proc", "/proc"});
        s.mounts.push_back({MountKind::Bind, "/sys", "/sys"});
        s.mounts.push_back({MountKind::Bind, "/dev", "/dev"});
        common::host_userland(s.mounts, i, sp::Storage::Shared, !i.id.neutral);
        // proot binds read-write only: the home stays writable, and says so.
        common::instance_files(s.mounts, home, i, sp::Storage::Shared, /*read_only_home=*/false);
        s.proot_root = i.instance_dir / "sandbox-root";
        return std::nullopt;
    };
    impl.processes = [](const in::Intent&, sp::SandboxSpec& s) {
        for (auto dim : {"fs", "pid", "ipc", "terminal"})
            s.degraded.push_back({dim, std::string(dim) == "fs"
                                           ? "proot has no namespaces: the home, other SubOS included, stays writable"
                                           : "proot has no namespaces",
                                  "xlings self doctor --isolation", luban::subos::policy::Need::Should});
    };
    impl.finish = [](const in::Intent& i, const HomeView& home, const Caps&,
                     const std::map<std::string, std::string>& grant_env, sp::SandboxSpec& s) {
        common::view_finish(i, home, grant_env, s);
    };
    impl.gates = [](const Caps& c) -> std::vector<GateClaim> {
        if (c.platform != "linux" || !c.proot) return {};
        return {{"FsGate", true, Enforced::Advisory, "proot (ptrace) is a view, not a security boundary",
                 "xlings self doctor --isolation"}};
    };
    return impl;
}

}  // namespace xlings::confine::backends
