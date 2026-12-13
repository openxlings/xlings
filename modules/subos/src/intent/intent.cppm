export module xlings.subos.intent;

import std;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.spec;

// What a sandbox is asked to be, before anything decides how
// (SubOS design part 3 §6.1).
//
// The policy and the call (spec::Request) lowered into the decisions that do
// not depend on the backend: who the user is, what the network should be,
// which host paths are mapped in -- in order, each with its refusal when it
// may not be, the shape of an openkal preopen: a name inside, a source, a
// mode -- which devices and sockets are granted, which variables may pass.
// An implementation (xlings.confine) turns an Intent into its own plan; it
// never reads the policy again.
export namespace xlings::subos::intent {

namespace fs = std::filesystem;

// A host path mapped in (`--mount`), or the reason it may not be.
struct Grant {
    std::string source;          // host path, POSIX form
    std::string inside;          // where it appears
    bool writable { true };
    std::optional<std::string> refused;   // a Must: the sandbox is not entered
    // A device node (/dev/kvm): bound with its devices usable -- a plain bind
    // in the sandbox's mount namespace is nodev, and opening it fails.
    bool device { false };
};

struct Identity {
    bool neutral { false };      // private/locked: `user`, the instance's host name, UTC
    std::string user;            // login name inside
    std::string login;           // the caller's login (a host-side directory name)
    std::string home_inside;     // /home/<user>
    fs::path etc_dir;            // the instance's passwd/group/hosts
    std::string tz;              // neutral only; empty = UTC
    std::string hostname;        // neutral only: the persona's; empty = the instance's name
};

struct Network {
    luban::subos::policy::Net mode { luban::subos::policy::Net::Host };
    std::string proxy;           // Net::Proxy
    bool host_loopback { false };
    std::vector<std::string> publish;
};

struct Environment {
    bool clear { true };                          // !env_inherit
    std::vector<std::string> pass;                // base + policy env_pass
    bool explicit_any { true };                   // --env may name any variable
};

struct Intent {
    luban::subos::spec::Persist persist { luban::subos::spec::Persist::All };
    std::string instance;
    fs::path instance_dir;
    Identity id;
    luban::subos::spec::Storage storage { luban::subos::spec::Storage::Shared };
    fs::path image_mountpoint;
    fs::path root;                                // a rootfs instance's tree; empty = a view
    std::vector<luban::subos::spec::MountOp> root_mounts;
    std::vector<Grant> mounts;                    // in the policy's order
    std::set<std::string, std::less<>> grants;    // named grants: policy's and this call's
    bool gpu { false };
    std::vector<std::string> gpu_nodes;           // the host door's answer (Request::gpu_nodes)
    std::vector<std::string> gpu_views;
    std::string gpu_absent;
    Network net;
    Environment env;
    bool disable_userns { false };
    bool interactive { false };
    std::string shell;
    std::vector<std::string> argv;
    std::string cwd;
    luban::subos::spec::Request::RootLogin root_login;
    std::map<std::string, std::string> host_env;
    std::map<std::string, std::string> explicit_env;
    std::map<std::string, std::string> system_env;   // Request::system_env
    std::function<bool(std::string_view)> host_exists;
    std::function<std::string(std::string_view)> host_resolve;
    std::function<bool(std::string_view)> host_device;

    // How hard a dimension is required: Must under --no-degrade, else the
    // policy's word, else Should.
    std::map<std::string, luban::subos::policy::Need, std::less<>> needs;
    bool no_degrade { false };
    [[nodiscard]] luban::subos::policy::Need need(std::string_view dimension) const;

    // A host path exists (the request's seam, so goldens pin host facts).
    [[nodiscard]] bool exists(std::string_view path) const;
    // Where it resolves, its symlinks followed (the same seam).
    [[nodiscard]] std::string resolve(std::string_view path) const;
    // It is a character or block device (the same seam).
    [[nodiscard]] bool device(std::string_view path) const;
};

Intent lower(const luban::subos::policy::Policy& policy, const luban::subos::HomeView& home, const luban::subos::spec::Request& request);

}  // namespace xlings::subos::intent
