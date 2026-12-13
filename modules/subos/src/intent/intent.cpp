module xlings.subos.intent;

import std;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.spec;

namespace xlings::subos::intent {

namespace {

std::string posix(const fs::path& p) { return p.generic_string(); }

// A host path a mount may not use (design §11): the system's own trees, the
// sandbox's machinery, and the xlings home or anything above it.
std::optional<std::string> mount_refusal(const std::string& src, const std::string& dst,
                                         const luban::subos::HomeView& home) {
    auto norm = [](const std::string& p) { return fs::path(p).lexically_normal().generic_string(); };
    const auto s = norm(src), d = norm(dst);
    const auto h = posix(home.home.lexically_normal());
    if (s.empty() || s.front() != '/') return "the host path must be absolute";
    if (d.empty() || d.front() != '/') return "the path inside must be absolute";
    if (h == s || h.starts_with(s.ends_with('/') ? s : s + "/"))
        return "the xlings home, or a directory above it, cannot be mapped";
    for (std::string_view sys : {"/", "/usr", "/bin", "/sbin", "/lib", "/lib64", "/etc", "/proc",
                                 "/dev", "/sys", "/run", "/run/xlings", "/boot"}) {
        if (d == sys) return std::format("{} is the sandbox's own; map below it or elsewhere", sys);
    }
    if (d.starts_with("/run/xlings/") || d.starts_with("/proc/") || d.starts_with("/sys/"))
        return "that path inside is the sandbox's own";
    return std::nullopt;
}

}  // namespace

luban::subos::policy::Need Intent::need(std::string_view dimension) const {
    if (no_degrade) return luban::subos::policy::Need::Must;
    auto it = needs.find(dimension);
    return it == needs.end() ? luban::subos::policy::Need::Should : it->second;
}

bool Intent::exists(std::string_view path) const {
    if (host_exists) return host_exists(path);
    std::error_code ec;
    return fs::exists(fs::path(path), ec);
}

bool Intent::device(std::string_view path) const {
    if (host_device) return host_device(path);
    std::error_code ec;
    const auto s = fs::status(fs::path(path), ec);
    return !ec && (fs::is_character_file(s) || fs::is_block_file(s));
}

std::string Intent::resolve(std::string_view path) const {
    if (host_resolve) return host_resolve(path);
    std::error_code ec;
    auto resolved = fs::canonical(fs::path(path), ec);
    return ec ? std::string(path) : resolved.generic_string();
}

Intent lower(const luban::subos::policy::Policy& policy, const luban::subos::HomeView& home, const luban::subos::spec::Request& r) {
    Intent in;
    in.instance = r.instance;
    in.instance_dir = r.instance_dir;
    in.id.neutral = policy.identity == luban::subos::policy::Identity::Neutral;
    in.id.user = in.id.neutral ? std::string("user") : r.user;
    in.id.login = r.user;
    in.id.home_inside = "/home/" + in.id.user;
    in.id.etc_dir = r.instance_dir / (in.id.neutral ? "etc-neutral" : "etc");
    in.id.tz = policy.tz;
    in.id.hostname = r.hostname;
    in.storage = r.storage;
    in.image_mountpoint = r.image_mountpoint;
    in.root = r.root;
    in.root_mounts = r.root_mounts;
    in.gpu = r.grants.contains("gpu") || policy.grants.contains("gpu");
    in.gpu_nodes = r.gpu_nodes;
    in.gpu_views = r.gpu_views;
    in.gpu_absent = r.gpu_absent;
    in.grants = policy.grants;
    in.grants.insert(r.grants.begin(), r.grants.end());
    in.net.mode = policy.net;
    in.net.proxy = policy.proxy;
    in.net.host_loopback = policy.grants.contains("host-loopback") || r.grants.contains("host-loopback");
    in.net.publish = r.publish;
    in.env.clear = !policy.env_inherit;
    in.env.pass.assign(luban::subos::policy::kBaseEnvPass.begin(), luban::subos::policy::kBaseEnvPass.end());
    in.env.pass.insert(in.env.pass.end(), policy.env_pass.begin(), policy.env_pass.end());
    in.env.explicit_any = policy.env_explicit_any;
    in.disable_userns = policy.disable_userns;
    in.interactive = r.interactive;
    in.shell = r.shell;
    in.persist = r.persist;
    in.argv = r.argv;
    in.cwd = r.cwd;
    in.root_login = r.root_login;
    in.host_env = r.host_env;
    in.explicit_env = r.explicit_env;
    in.system_env = r.system_env;
    in.host_exists = r.host_exists;
    in.host_resolve = r.host_resolve;
    in.host_device = r.host_device;
    in.needs = policy.needs;
    in.no_degrade = policy.no_degrade;
    for (const auto& m : policy.mounts) {
        Grant g{m.src, m.dst.empty() ? m.src : m.dst, m.rw, std::nullopt};
        if (auto why = mount_refusal(g.source, g.inside, home)) g.refused = g.source + ": " + *why;
        else if (!in.exists(g.source)) g.refused = g.source + ": does not exist on the host";
        else g.device = in.device(g.source);
        in.mounts.push_back(std::move(g));
    }
    return in;
}

}  // namespace xlings::subos::intent
