module xlings.subos.door;

import std;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import luban.subos.home_view;
import luban.subos.ports;
import xlings.subos.tools;
import luban.platform;

namespace xlings::subos::door {

namespace os = mcpplibs::os;
namespace hd = luban::hostdoor;
using hd::Answer;
using hd::json;

namespace {

std::optional<tools::Source> source_of(std::string_view s) {
    for (auto v : {tools::Source::RootOwned, tools::Source::Payload, tools::Source::Runtimedir, tools::Source::Host})
        if (tools::to_string(v) == s) return v;
    return std::nullopt;
}

bool agent_mode() {
    const char* agent = std::getenv("XLINGS_AGENT_MODE");
    return agent && std::string_view(agent) == "1";
}

}  // namespace

void add_environment_verbs(hd::Provider& provider, const luban::subos::Ports& ports) {
    provider.offer("tool", [ports](hd::Request& r) {
        const luban::subos::HomeView home{fs::path(r.args.value("home", std::string()))};
        json found = json::array();
        for (auto const& f : tools::candidates(r.args.value("name", std::string()), home, ports))
            found.push_back(json{{"tool", f.tool}, {"bin", f.bin.string()}, {"source", std::string(tools::to_string(f.source))}});
        return Answer::ok(json{{"found", std::move(found)}});
    });
    provider.offer("tool_hint", [](hd::Request& r) {
        return Answer::ok(json{{"hint", tools::how_to_get(r.args.value("name", std::string()))}});
    });
}

hd::Client& client() {
    static hd::Client c = [] {
        if constexpr (os::is_image) {
            if (const char* door = std::getenv("XLINGS_DOOR"); door && *door)
            {
                std::vector<std::pair<std::string, std::string>> env;
                for (auto& [k, v] : luban::platform::environment()) env.emplace_back(k, v);
                return hd::Client{hd::start(fs::path(door), {"__door"}, std::move(env))};
            }
            return hd::Client{hd::unreachable("no host door program here (XLINGS_DOOR is not set)")};
        } else {
            static const hd::Provider p = luban::hostdoor::host::provider();
            return hd::Client{hd::in_process(p)};
        }
    }();
    return c;
}

std::optional<Identity> identity() {
    auto a = client().call("identity");
    if (!a) return std::nullopt;
    Identity id;
    id.user = a.value.value("user", std::string());
    if (a.value.contains("uid")) id.uid = a.value["uid"].get<std::uint32_t>();
    if (a.value.contains("gid")) id.gid = a.value["gid"].get<std::uint32_t>();
    id.admin = a.value.value("admin", false);
    id.home = a.value.value("home", std::string());
    if (a.value.contains("invoker") && a.value["invoker"].is_object()) {
        auto const& i = a.value["invoker"];
        id.invoker = Identity::Invoker{i.value("user", std::string()), i.value("uid", 0u), i.value("gid", 0u),
                                       fs::path(i.value("home", std::string()))};
    }
    return id;
}

luban::platform::UserIds user_ids() {
    auto id = identity();
    if (!id) return {};
    const unsigned uid = id->uid.value_or(0), gid = id->gid.value_or(0);
    return {uid, gid, id->admin ? 0u : uid};
}

bool is_admin() {
    auto id = identity();
    return id && id->admin;
}

std::optional<std::uint32_t> owner(const fs::path& p) {
    auto a = client().call("owner", json{{"path", p.string()}});
    if (!a) return std::nullopt;
    return a.value.value("uid", 0u);
}

bool own(const fs::path& p, std::uint32_t uid, std::uint32_t gid, bool tree) {
    return static_cast<bool>(client().call("own", json{{"path", p.string()}, {"uid", uid}, {"gid", gid}, {"tree", tree}}));
}

bool writable(const fs::path& p) {
    auto a = client().call("writable", json{{"path", p.string()}});
    return a && a.value.value("writable", false);
}

std::optional<fs::path> home_of(std::string_view user) {
    auto a = client().call("home_of", json{{"user", std::string(user)}});
    if (!a) return std::nullopt;
    return fs::path(a.value.value("home", std::string()));
}

fs::path target_home() {
    auto id = identity();
    if (!id) return {};
    if (id->invoker && !id->invoker->home.empty()) return id->invoker->home;
    return id->home;
}

void give_to_invoker(const fs::path& p, bool tree) {
    auto id = identity();
    if (!id || !id->invoker) return;
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(p, ec))) return;
    (void)own(p, id->invoker->uid, id->invoker->gid, tree);
}

bool can_ask() {
    if (agent_mode()) return false;
    auto a = client().call("can_ask");
    return a && a.value.value("can_ask", false);
}

bool rights_without_question() {
    auto a = client().call("can_ask");
    return a && a.value.value("without_question", false);
}

int elevate(const luban::subos::HomeView& home, const std::vector<std::string>& argv, std::string_view purpose) {
    auto a = client().call("elevate", json{{"argv", argv}, {"purpose", std::string(purpose)},
                                            {"log", (home.home / "logs" / "elevation.ndjson").string()},
                                            {"ask", !agent_mode()}});
    if (!a) return kNobodyToAsk;
    return a.value.value("exit", kNobodyToAsk);
}

std::vector<tools::Found> tool(std::string_view name, const luban::subos::HomeView& home, const luban::subos::Ports& ports) {
    if constexpr (!os::is_image) return tools::candidates(name, home, ports);
    std::vector<tools::Found> out;
    auto a = client().call("tool", json{{"name", std::string(name)}, {"home", home.home.string()}});
    if (!a || !a.value.contains("found")) return out;
    for (auto const& f : a.value["found"]) {
        tools::Found x;
        x.tool = f.value("tool", std::string());
        x.bin = f.value("bin", std::string());
        x.source = source_of(f.value("source", std::string())).value_or(tools::Source::Host);
        out.push_back(std::move(x));
    }
    return out;
}

std::optional<tools::Found> first_tool(std::string_view name, const luban::subos::HomeView& home, const luban::subos::Ports& ports) {
    auto all = tool(name, home, ports);
    if (all.empty()) return std::nullopt;
    return all.front();
}

std::string nobody_to_ask(std::string_view purpose, std::string_view command) {
    return std::format("{} needs administrator rights, and nobody can be asked here; run `{}` at a terminal",
                       purpose, command);
}

bool end_program(std::uint64_t id, std::chrono::milliseconds grace) {
    auto a = client().call("end_program", json{{"id", id}, {"grace_ms", grace.count()}});
    return a && a.value.value("ended", false);
}

std::expected<std::pair<os::channel::stream, os::channel::stream>, std::string>
confine_start(const ConfineStart& r) {
    auto a = client().call("confine_start", json{{"argv", r.argv}, {"env", r.env}, {"pasta", r.pasta},   // tool-ok: a JSON key
                                                 {"proxy_url", r.proxy_url}, {"trace", r.trace},
                                                 {"audit_log", r.audit_log.string()},
                                                 {"audit_required", r.audit_required}});
    if (!a) return std::unexpected(a.reason.empty() ? std::string("the host door did not start the worker") : a.reason);
    if (a.streams.size() != 2) return std::unexpected("the host door did not hand the worker's exchange back");
    return std::pair{std::move(a.streams[0]), std::move(a.streams[1])};
}

std::expected<Devices, std::string> devices(std::string_view kind) {
    auto a = client().call("devices", json{{"kind", std::string(kind)}});
    if (!a) return std::unexpected(a.reason.empty() ? std::string("the host door did not answer") : a.reason);
    Devices d;
    for (const auto* key : {"nodes", "views"})
        if (auto it = a.value.find(key); it != a.value.end() && it->is_array())
            for (const auto& v : *it)
                if (v.is_string()) (std::string_view(key) == "nodes" ? d.nodes : d.views).push_back(v.get<std::string>());
    return d;
}

std::optional<std::string> restart_user_space() {
    auto a = client().call("restart_user_space");
    if (a) return std::nullopt;
    return a.reason.empty() ? std::string("the host door did not answer") : a.reason;
}

}  // namespace xlings::subos::door
