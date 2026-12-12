module xlings.confine.common;

import std;
import xlings.subos.home_view;
import xlings.subos.intent;
import xlings.subos.policy;
import xlings.subos.spec;

namespace xlings::confine::common {

namespace policy = xlings::subos::policy;
using sp::MountKind;

std::string posix(const fs::path& p) { return p.generic_string(); }

void host_userland(std::vector<sp::MountOp>& m, const in::Intent& i, sp::Storage, bool host_time) {
    auto try_ro = [&](const char* src, const char* dst) {
        if (i.exists(src)) m.push_back({MountKind::RoBind, src, dst});
    };
    try_ro("/usr", "/usr");
    // The top-level program and library directories as the host has them: a
    // merged-/usr host's /lib is /usr/lib, Alpine's /lib (ld-musl) and
    // openSUSE Leap 15's /lib64 (ld-linux) are directories of their own, and
    // their programs name those loaders by these paths.
    for (const auto* top : {"/bin", "/sbin", "/lib", "/lib32", "/lib64", "/libx32"})
        if (i.exists(top)) m.push_back({MountKind::RoBind, i.resolve(top), top});
    // A file of /etc: by where it really is, and only a regular file -- a
    // link into a mount the sandbox does not see (a Luban system's cache in
    // its /run) was bound as the link and could not be found (H26).
    // On this host, a file deleted under its mount (a container's /etc file
    // replaced on its host: no name left, link count 0) cannot be bound --
    // bwrap fails the whole sandbox for it; it is left out, as an absent one is.
    auto try_ro_file = [&](const char* src, const char* dst) {
        if (!i.exists(src)) return;
        const auto real = i.resolve(src);
        std::error_code ec;
        if (!i.host_exists && !std::filesystem::is_regular_file(real, ec)) return;
        if (!i.host_exists && std::filesystem::hard_link_count(real, ec) == 0 && !ec) return;
        m.push_back({MountKind::RoBind, real, dst});
    };
    try_ro_file("/etc/resolv.conf", "/etc/resolv.conf");
    try_ro_file("/etc/ld.so.cache", "/etc/ld.so.cache");
    try_ro("/etc/ssl", "/etc/ssl");
    try_ro("/etc/pki", "/etc/pki");
    try_ro("/etc/alternatives", "/etc/alternatives");
    if (host_time) try_ro_file("/etc/localtime", "/etc/localtime");
}

namespace {

// The xlings home as a sandbox sees it (#640 F1, F6; design §16).
//
// At its own absolute path -- xvm alias targets, RPATH and INTERP are
// absolute host paths baked at install time -- and READ-ONLY: the shims, the
// profile, the payloads and the home config are code the host runs, and a
// sandbox that can write them has escaped. Writable inside it is only this
// instance's own tree. Other instances, the audit (logs/), the sockets
// (run/) and the host facts (state/) are covered by empty tmpfs. Of config/,
// only this instance's own directory is there, read-only: the xlings inside
// reads its own policy and cannot change it, and another instance's policy,
// persona and record are not in sight. What instances share is the home's
// common part -- the payloads, the indexes, the shims -- never each other.
void home_view_ro(std::vector<sp::MountOp>& m, const HomeView& home, const in::Intent& i) {
    const auto h = posix(home.home);
    m.push_back({MountKind::RoBind, h, h});
    m.push_back({MountKind::Tmpfs, "", posix(home.subos_root())});
    m.push_back({MountKind::Bind, posix(i.instance_dir), posix(home.instance(i.instance))});
    // Only where it is: bwrap cannot make a mount point inside the read-only
    // home, and a home with no config/subos has nothing there to hide.
    if (i.exists(posix(home.home / "config" / "subos"))) {
        m.push_back({MountKind::Tmpfs, "", posix(home.home / "config" / "subos")});
        if (i.exists(posix(home.config_dir(i.instance))))
            m.push_back({MountKind::RoBind, posix(home.config_dir(i.instance)), posix(home.config_dir(i.instance))});
    }
    for (auto dir : {"logs", "run", "state"})
        m.push_back({MountKind::Tmpfs, "", posix(home.home / dir)});
}

}  // namespace

void instance_files(std::vector<sp::MountOp>& m, const HomeView& home, const in::Intent& i,
                    sp::Storage storage, bool read_only_home) {
    const auto dir = i.instance_dir;
    if (storage == sp::Storage::Shared) {
        m.push_back({MountKind::Bind, posix(dir / "home"), "/home"});
        m.push_back({MountKind::Bind, posix(dir / "tmp"), "/tmp"});
    } else if (storage == sp::Storage::Image) {
        m.push_back({MountKind::Bind, posix(i.image_mountpoint), "/home"});
    }
    if (read_only_home) home_view_ro(m, home, i);
    else m.push_back({MountKind::Bind, posix(home.home), posix(home.home)});
    for (auto f : {"passwd", "group", "hosts", "nsswitch.conf"})
        m.push_back({MountKind::Bind, posix(i.id.etc_dir / f), std::string("/etc/") + f});
}

void gpu_grant(const in::Intent& i, sp::SandboxSpec& s) {
    for (const auto& node : i.gpu_nodes) s.mounts.push_back({MountKind::DevBind, node, node});
    for (const auto& view : i.gpu_views) s.mounts.push_back({MountKind::RoBind, view, view});
    if (i.gpu_nodes.empty())
        s.degraded.push_back({"gpu",
                              i.gpu_absent.empty() ? std::string("this machine has no GPU device to give")
                                                   : i.gpu_absent,
                              "", i.need("gpu")});
}

void proxy_env(sp::SandboxSpec& s) {
    if (!s.net_proxy) return;
    s.env["ALL_PROXY"] = "socks5h://127.0.0.1:1080";
    s.env["all_proxy"] = s.env["ALL_PROXY"];
    for (const auto* key : {"http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "no_proxy", "NO_PROXY"})
        s.env[key] = "";
}

void explicit_env(const in::Intent& i, sp::SandboxSpec& s, std::string_view config_name) {
    for (auto& [k, v] : i.system_env) s.env[k] = v;
    for (auto& [k, v] : i.explicit_env) {
        if (i.env.explicit_any || policy::env_name_matches(k, i.env.pass)) s.env[k] = v;
        else s.degraded.push_back({"env", "--env " + k + " is not in the policy's env_pass",
                                   std::format("xlings subos config {} --env-pass {}", config_name, k),
                                   policy::Need::Should});
    }
}

// The environment of a view of the host (bwrap, fake, proot).
void view_finish(const in::Intent& i, const HomeView& home, const std::map<std::string, std::string>& grant_env,
                 sp::SandboxSpec& s) {
    if (i.id.neutral) {
        s.env["TZ"] = i.id.tz.empty() ? "UTC" : i.id.tz;
        s.env["LANG"] = "C.UTF-8";
        std::erase_if(s.env, [](const auto& kv) { return kv.first.starts_with("LC_"); });
    }
    for (auto& [k, v] : grant_env) s.env[k] = v;
    s.env["HOME"] = i.id.home_inside;
    s.env["XLINGS_HOME"] = posix(home.home);
    // /run/xlings last: the client that hosts the session, there whatever the
    // home holds -- every instance has an xlings (design §8). The home's own
    // entry comes first and stays the authority on what dispatches.
    s.env["PATH"] = std::format("{0}/subos/{1}/bin:{0}/bin:/usr/local/bin:/usr/bin:/bin:/run/xlings",
                                posix(home.home), i.instance);
    if (s.backend == sp::Backend::Proot) s.env["PROOT_NO_SECCOMP"] = "1";
    if (s.clear_env) {
        s.env["USER"] = i.id.user;
        s.env["LOGNAME"] = i.id.user;
        s.env["SHELL"] = i.shell;
    }
    explicit_env(i, s, "<name>");
    s.cwd = i.cwd.empty() ? fs::path(i.id.home_inside) : fs::path(i.cwd);
    if (i.argv.empty()) {
        s.argv = {i.shell};
        // `sh -i` prints prompts and job-control warnings into a pipe; -i only
        // on a terminal, and never under proot (it did not pass it before).
        if (i.interactive && s.backend != sp::Backend::Proot) s.argv.push_back("-i");
    } else {
        s.argv = i.argv;
    }
    proxy_env(s);
}

}  // namespace xlings::confine::common
