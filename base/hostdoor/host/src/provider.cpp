module luban.hostdoor.host;

import std;
import luban.hostdoor;
import mcpplibs.os;

namespace os = mcpplibs::os;

namespace luban::hostdoor::host {

namespace {

using hostdoor::Answer;
using hostdoor::json;

std::filesystem::path path_arg(const hostdoor::Request& r, const char* key) {
    return std::filesystem::path(r.args.value(key, std::string()));
}

// A question of rights reaches a person only from a terminal this program holds the foreground
// of: one in the background that asks is stopped by the system and waits for ever.
bool terminal_can_ask() {
    if constexpr (os::is_windows) return true;   // UAC asks in its own window
    return os::terminal::interactive(os::terminal::stream::in) && os::terminal::foreground(os::terminal::stream::in);
}

void record(const std::filesystem::path& log, json line) {
    if (log.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(log.parent_path(), ec);
    std::ofstream out(log, std::ios::app | std::ios::binary);
    out << line.dump() << '\n';
}

std::string utc_now() {
    return std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

// Offered where this system answers it, declined with its reason where not.
void offer(hostdoor::Provider& p, std::string verb, hostdoor::Provider::Handler h) {
    if (auto why = system::unanswered(verb)) p.decline(std::move(verb), std::move(*why));
    else p.offer(std::move(verb), std::move(h));
}

}  // namespace

std::optional<Invoker> parse_sudo(std::string_view uid, std::string_view gid, std::string_view user) {
    auto number = [](std::string_view t) -> std::optional<std::uint32_t> {
        std::uint32_t v = 0;
        if (t.empty()) return std::nullopt;
        auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
        if (ec != std::errc{} || end != t.data() + t.size()) return std::nullopt;
        return v;
    };
    auto u = number(uid), g = number(gid);
    if (!u || !g) return std::nullopt;
    return Invoker{*u, *g, std::string(user)};
}

std::optional<DeviceNodes> device_nodes(std::string_view kind, const std::function<bool(const std::string&)>& exists) {
    if (kind != "gpu") return std::nullopt;
    DeviceNodes out;
    const auto node = [&](std::string path) {
        if (exists(path)) out.nodes.push_back(std::move(path));
    };
    // NVIDIA's single nodes, then one per GPU (16: an 8-GPU node with room).
    for (const auto* n : {"/dev/nvidiactl", "/dev/nvidia-uvm", "/dev/nvidia-uvm-tools", "/dev/nvidia-modeset"}) node(n);
    for (int i = 0; i < 16; ++i) node("/dev/nvidia" + std::to_string(i));
    // DRM: every vendor's render and card nodes. WSL2's GPU has no DRM node: /dev/dxg is it.
    node("/dev/dri");
    node("/dev/dxg");
    // The driver's view of the bus (libcuda, nvml, mesa enumerate PCI devices through it).
    out.views.push_back("/sys");
    return out;
}

hostdoor::Provider provider() {
    hostdoor::Provider p;
    offer(p, "identity", [](hostdoor::Request&) {
        auto w = system::who();
        json v = json::object();
        v["user"] = w.user;
        v["admin"] = w.admin;
        v["home"] = w.home.string();
        if (w.uid) v["uid"] = *w.uid;
        if (w.gid) v["gid"] = *w.gid;
        if (w.invoker)
            v["invoker"] = json{{"user", w.invoker->user}, {"uid", w.invoker->uid}, {"gid", w.invoker->gid},
                                {"home", w.invoker_home.string()}};
        return Answer::ok(std::move(v));
    });
    offer(p, "home_of", [](hostdoor::Request& r) {
        const auto user = r.args.value("user", std::string());
        const auto home = system::home_of(user);
        if (home.empty()) return Answer::failed(std::format("the user database has no user '{}'", user));
        return Answer::ok(json{{"home", home.string()}});
    });
    offer(p, "owner", [](hostdoor::Request& r) {
        const auto path = path_arg(r, "path");
        const auto uid = system::owner(path);
        if (!uid) return Answer::failed(std::format("the owner of {} cannot be read", path.string()));
        return Answer::ok(json{{"uid", *uid}});
    });
    offer(p, "own", [](hostdoor::Request& r) {
        const auto path = path_arg(r, "path");
        if (auto failed = system::own(path, r.args.value("uid", 0u), r.args.value("gid", 0u), r.args.value("tree", false)))
            return Answer::failed(*failed);
        return Answer::ok();
    });
    p.offer("writable", [](hostdoor::Request& r) {
        return Answer::ok(json{{"writable", os::fs::writable(path_arg(r, "path"))}});
    });
    // Whether a person can be asked here, and whether rights are held or granted without asking.
    p.offer("can_ask", [](hostdoor::Request&) {
        return Answer::ok(json{{"can_ask", terminal_can_ask()}, {"without_question", system::rights_without_question()}});
    });
    offer(p, "elevate", [](hostdoor::Request& r) {
        std::vector<std::string> argv;
        if (r.args.contains("argv") && r.args["argv"].is_array())
            for (auto const& a : r.args["argv"])
                if (a.is_string()) argv.push_back(a.get<std::string>());
        if (argv.empty()) return Answer::failed("nothing to run");
        const bool held = system::who().admin;
        // The caller's policy says whether a person may be asked at all (an agent's run never
        // waits for one); the terminal says whether one can be.
        const bool ask = r.args.value("ask", true) && terminal_can_ask();
        int rc = kNobodyToAsk;
        if (held || ask || system::rights_without_question()) rc = system::run_with_rights(argv);
        json line{{"ts", utc_now()}, {"purpose", r.args.value("purpose", std::string())}, {"argv", argv},
                  {"exit", rc}, {"already_elevated", held}, {"could_ask", ask}};
        if (rc == kNobodyToAsk && !held && !ask) line["refused"] = "nobody to ask";
        record(path_arg(r, "log"), std::move(line));
        return Answer::ok(json{{"exit", rc}});
    });
    // A program this one did not start, by its identifier: asked to end, then ended (`grace_ms').
    offer(p, "end_program", [](hostdoor::Request& r) {
        const auto id = r.args.value("id", std::uint64_t{0});
        if (id == 0) return Answer::failed("no program named");
        const auto grace = std::chrono::milliseconds(r.args.value("grace_ms", 2000));
        return Answer::ok(json{{"ended", system::end_program(id, grace)}});
    });
    offer(p, "devices", [](hostdoor::Request& r) {
        const auto kind = r.args.value("kind", std::string());
        auto found = device_nodes(kind, [](const std::string& path) {
            std::error_code ec;
            return std::filesystem::exists(path, ec);
        });
        if (!found) return Answer::failed(std::format("no device of the kind '{}' is given here", kind));
        return Answer::ok(json{{"nodes", found->nodes}, {"views", found->views}});
    });
    offer(p, "restart_user_space", [](hostdoor::Request&) {
        if (auto why = system::restart_user_space()) return Answer::failed(*why);
        return Answer::ok();
    });
    return p;
}

}  // namespace luban::hostdoor::host
