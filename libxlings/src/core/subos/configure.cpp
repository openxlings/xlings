// `subos config / status / doctor`: what an instance may do, what this host
// gives it, and whether it is healthy (module xlings.core.subos).
module xlings.core.subos;

import luban.subos.roles;
import luban.subos.rootfs;
import xlings.core.subos.root;
import std;
import xlings.core.owner_commands;
import xlings.core.subos.environment;
import xlings.core.subos.sessions;
import xlings.core.config;
import xlings.core.home_config;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import xlings.runtime;
import xlings.core.utils;
import xlings.core.xself;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xim.commands;
import xlings.subos.gpu;
import xlings.subos.graphics;
import xlings.core.subos.sandbox;
import luban.subos.manifest;
import xlings.cli.spec;
import xlings.i18n;
import xlings.core.confirm;
import xlings.core.destructive_log;
import xlings.subos.userdata;
import luban.subos.model;
import xlings.core.subos.ports;
import luban.subos.session;
import luban.subos.policy;
import luban.subos.persona;
import luban.subos.network;
import luban.subos.policy_store;
import luban.subos.broker;
import luban.journal;
import xlings.core.home;
import luban.sha.sha256;
import xlings.core.version_order;
import luban.subos.home_view;

namespace xlings::subos {

// A policy package (design §7.3): `ns:name[@version]`, an xpkg whose payload
// carries policy.json. Installed when absent (always, for an upgrade), then
// read from the newest matching version and locked by sha256. On a system
// install, /etc/xlings/config.json's `subos_policy_sources` (globs) limits
// which packages an owner may select.
std::expected<luban::subos::policy::Policy, std::pair<int, std::string>>
select_policy_package_(const std::string& ref, bool upgrade) {
    const auto sys = home::read_system_config();
    if (auto it = sys.find("subos_policy_sources"); it != sys.end() && it->is_array()) {
        bool allowed = false;
        for (auto& g : *it)
            if (g.is_string() && luban::subos::policy::glob_match(g.get<std::string>(), ref)) allowed = true;
        if (!allowed)
            return std::unexpected(std::pair{13, std::format(
                "E_PERMISSION: {} is not among the policy packages {} allows ({})",
                ref, home::system_config_path().string(), it->dump())});
    }
    const auto colon = ref.find(':');
    const auto at = ref.find('@', colon);
    const auto ns = ref.substr(0, colon);
    const auto name = ref.substr(colon + 1, at == std::string::npos ? std::string::npos : at - colon - 1);
    const auto want = at == std::string::npos ? std::string{} : ref.substr(at + 1);
    // Each part becomes a path component under data/xpkgs: names only.
    auto plain = [](std::string_view v) {
        return v.find('/') == std::string_view::npos && v.find('\\') == std::string_view::npos
            && v != "." && v != ".." && v.find("..") == std::string_view::npos;
    };
    if (ns.empty() || name.empty() || !plain(ns) || !plain(name) || !plain(want))
        return std::unexpected(std::pair{2, std::format("'{}': a policy package is ns:name[@version]", ref)});
    const auto root = Config::paths().homeDir / "data" / "xpkgs" / (ns + "-x-" + name);

    auto newest = [&]() -> std::optional<fs::path> {
        std::optional<fs::path> best;
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return best;
        for (auto& e : luban::platform::dir_entries(root)) {
            const auto v = e.path().filename().string();
            if (!want.empty() && v != want && !v.starts_with(want + ".")) continue;
            if (!fs::is_regular_file(e.path() / "policy.json", ec)) continue;
            if (!best || version_order::compare(v, best->filename().string()) > 0) best = e.path();
        }
        return best;
    };
    auto dir = newest();
    if (!dir || upgrade) {
        log::info("installing the policy package {}...", ref);
        const auto rc = luban::platform::run_argv({luban::platform::get_executable_path().string(),
                                            "install", ref, "-y", "--no-declare"});   // a policy payload is no one's declaration
        if (rc != 0)
            return std::unexpected(std::pair{rc, std::format("could not install {} (exit {})", ref, rc)});
        dir = newest();
    }
    if (!dir)
        return std::unexpected(std::pair{2, std::format(
            "{} has no policy.json in its payload: not a subos-policy package", ref)});
    const auto file = *dir / "policy.json";
    const auto sha = luban::sha256::hex_file(file);
    std::ifstream in(file, std::ios::binary);
    auto doc = nlohmann::json::parse(in, nullptr, false);
    if (!sha || doc.is_discarded())
        return std::unexpected(std::pair{2, std::format("{}: not readable JSON", file.string())});
    const auto from = std::format("{}:{}@{}", ns, name, dir->filename().string());
    auto p = luban::subos::policy::from_package(doc, ref, {from, *sha});
    if (!p) return std::unexpected(std::pair{2, std::format("{}: {}", from, p.error())});
    if (auto supported = luban::subos::policy::check_client(*p, Info::VERSION); !supported)
        return std::unexpected(std::pair{2, std::format("{}: {}", from, supported.error())});
    return std::move(*p);
}

// `subos config <name> [changes]`: the owner's declaration of what the
// instance may do (design §7). Written outside the instance; every change is
// audited with its diff. No change prints the policy in force.
int run_config_(int argc, char* argv[], EventStream& stream,
                const std::function<void(std::string_view)>& usageError) {
    std::string name;
    int nameIndex = 0;
    std::vector<std::pair<int, std::string>> normalizedMounts;
    bool json = false, reset = false;
    std::optional<luban::subos::policy::Preset> preset;
    std::optional<std::string> package;          // --sandbox ns:name[@version]
    bool upgrade = false;                        // --policy-upgrade
    std::optional<luban::subos::policy::Net> net;
    std::optional<std::string> proxy;
    std::optional<std::string> tz;               // --tz utc|proxy|<Area/City>
    std::optional<luban::subos::policy::Fetch> fetch, index_update;
    std::optional<luban::subos::policy::Observe> observe;
    std::optional<bool> no_degrade;
    std::set<std::string> allow, disallow, env_pass;
    std::optional<std::set<std::string>> grants_allowed;
    std::vector<luban::subos::policy::Mount> mounts;
    std::set<std::string> unmounts;
    bool changed = false;
    auto value_of = [&](int& i, std::string_view a, std::string_view flag) -> std::optional<std::string> {
        if (a.starts_with(std::string(flag) + "=")) return std::string(a.substr(flag.size() + 1));
        if (a == flag && i + 1 < argc) return std::string(argv[++i]);
        return std::nullopt;
    };
    auto split = [](std::string_view list) {
        std::set<std::string> out;
        while (!list.empty()) {
            auto c = list.find(',');
            if (auto item = list.substr(0, c); !item.empty()) out.insert(std::string(item));
            if (c == std::string_view::npos) break;
            list.remove_prefix(c + 1);
        }
        return out;
    };
    for (int i = 3; i < argc; ++i) {
        std::string_view a = argv[i];
        std::optional<std::string> v;
        if (a == "--json") json = true;
        else if (a == "--reset") { reset = true; changed = true; }
        else if ((v = value_of(i, a, "--sandbox"))) {
            if (luban::subos::policy::is_package_ref(*v)) package = *v;
            else {
                preset = luban::subos::policy::preset_from_string(*v);
                if (!preset || *preset == luban::subos::policy::Preset::Legacy) {
                    usageError("--sandbox expects dev, private, locked or a policy package (ns:name[@version])");
                    return 1;
                }
            }
            changed = true;
        }
        else if (a == "--policy-upgrade") { upgrade = true; changed = true; }
        else if ((v = value_of(i, a, "--net"))) {
            net = luban::subos::policy::net_from_string(*v);
            if (!net) { usageError("--net expects host, nat, none or proxy"); return 1; }
            changed = true;
        }
        else if ((v = value_of(i, a, "--proxy"))) {
            const auto endpoint = luban::subos::network::parse_proxy(*v);
            if (!endpoint) { usageError(endpoint.error()); return 1; }
            proxy = *v;
            net = luban::subos::policy::Net::Proxy;
            changed = true;
        }
        else if ((v = value_of(i, a, "--tz"))) {
            // A neutral identity's zone (Luban design §C4): UTC, the proxy's
            // exit ("proxy"), or an IANA name.
            if (*v == "proxy") tz = "proxy";
            else if (auto zone = luban::subos::persona::normalize_zone(*v); !zone.empty()) tz = zone;
            else { usageError("--tz expects utc, proxy or a zone name such as Asia/Tokyo"); return 1; }
            changed = true;
        }
        else if ((v = value_of(i, a, "--fetch"))) {
            fetch = luban::subos::policy::fetch_from_string(*v);
            if (!fetch) { usageError("--fetch expects auto, ask or deny"); return 1; }
            changed = true;
        }
        else if ((v = value_of(i, a, "--index-update"))) {
            index_update = luban::subos::policy::fetch_from_string(*v);
            if (!index_update) { usageError("--index-update expects auto, ask or deny"); return 1; }
            changed = true;
        }
        else if ((v = value_of(i, a, "--observe"))) {
            observe = luban::subos::policy::observe_from_string(*v);
            if (!observe) { usageError("--observe expects off, basic, standard or full"); return 1; }
            changed = true;
        }
        else if ((v = value_of(i, a, "--allow"))) { auto g = split(*v); allow.insert(g.begin(), g.end()); changed = true; }
        else if ((v = value_of(i, a, "--disallow"))) { auto g = split(*v); disallow.insert(g.begin(), g.end()); changed = true; }
        else if ((v = value_of(i, a, "--grants-allowed"))) { grants_allowed = split(*v); changed = true; }
        else if ((v = value_of(i, a, "--env-pass"))) { auto e = split(*v); env_pass.insert(e.begin(), e.end()); changed = true; }
        else if ((v = value_of(i, a, "--mount"))) {
            std::error_code ec;
            auto m = luban::subos::policy::parse_mount(*v, utils::get_env_or_default("HOME"),
                                         fs::current_path(ec).generic_string());
            if (!m) { usageError(m.error()); return 1; }
            auto spec = m->src + (m->dst.empty() ? "" : ":" + m->dst);
            if (m->mode_given) spec += m->rw ? ":rw" : ":ro";
            normalizedMounts.emplace_back(i, a == "--mount" ? spec : "--mount=" + spec);
            mounts.push_back(std::move(*m));
            changed = true;
        }
        else if ((v = value_of(i, a, "--unmount"))) { unmounts.insert(*v); changed = true; }
        else if (a == "--no-degrade") { no_degrade = true; changed = true; }
        else if (a == "--degrade") { no_degrade = false; changed = true; }
        else if (!a.empty() && a[0] != '-' && name.empty()) { name = std::string(a); nameIndex = i; }
        else { usageError("unknown option for `xlings subos config`: " + std::string(a)); return 1; }
    }
    if (name.empty()) { usageError("missing <name> for: xlings subos config"); return 1; }
    auto resolved = resolve_use_name_(name, stream);
    if (resolved.selected.empty()) return resolved.exitCode;
    name = resolved.selected;
    std::vector<std::string> domainArgs{"subos", "config"};
    domainArgs.insert(domainArgs.end(), argv + 3, argv + argc);
    domainArgs[nameIndex - 1] = name;
    for (const auto& [index, spec] : normalizedMounts) domainArgs[index - 1] = spec;
    if (auto result = run_domain_operation_(name, domainArgs, stream)) return *result;
    const auto home = home_view();

    auto current = luban::subos::policy_store::read(home, name, Info::VERSION);
    if (!current) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = current.error(),
                                .recoverable = true, .hint = "fix the file, or: xlings subos config " + name + " --reset" });
        if (!reset) return 1;
    }
    const luban::subos::policy::Policy before = current && *current ? **current : luban::subos::policy::legacy();

    if (!changed) {
        auto doc = luban::subos::policy::to_json(before);
        doc["source"] = current && *current ? "file" : "default";
        std::println(std::cout, "{}", json ? doc.dump() : doc.dump(2));
        return 0;
    }

    // The host is what grants isolation, not something isolated (part 2 §8.3).
    if (!role_allows_(luban::subos::roles::Op::Policy, name, stream)) return 1;

    // Only the owner, outside the sandbox (design §8.1): the instance does not
    // get to rewrite what it is allowed.
    const bool inside = utils::get_env_or_default("XLINGS_SUBOS_MODE") == "sandbox";
    auto decision = luban::subos::policy::decide(before, {.kind = "policy_change", .from_inside = inside, .instance = name});
    if (decision.action != luban::subos::policy::Action::Allow) {
        stream.emit(ErrorEvent{ .code = ErrorCode::Permission,
            .message = "E_PERMISSION: " + decision.reason, .recoverable = false,
            .hint = "outside the sandbox: " + decision.owner_command });
        return 13;
    }

    if (reset) {
        std::error_code ec;
        fs::remove(home.policy_file(name), ec);
        luban::journal::append(home.logs_dir(name) / "events.ndjson", luban::journal::Event{
            .kind = luban::journal::Kind::Lifecycle,
            .fields = {{"event", "policy-reset"}, {"instance", name}}});
        log::info("'{}' has no policy file now (an undeclared instance)", name);
        return 0;
    }

    if (upgrade && !package) {
        if (!before.package) {
            usageError(std::format("'{}' does not use a policy package", name));
            return 1;
        }
        package = before.extends;
    }
    std::optional<luban::subos::policy::Policy> selected;
    if (package) {
        auto p = select_policy_package_(*package, upgrade);
        if (!p) {
            stream.emit(ErrorEvent{ .code = p.error().first == 13 ? ErrorCode::Permission : ErrorCode::InvalidInput,
                                    .message = p.error().second, .recoverable = false });
            return p.error().first;
        }
        selected = std::move(*p);
        // What the owner is choosing, against the preset it builds on: a
        // package can loosen as well as tighten, and that is shown, not hidden.
        if (!json) {
            const auto base = luban::subos::policy::preset(selected->preset);
            log::info("{} ({}), compared with the built-in {}:", *package,
                      selected->package->from, luban::subos::policy::to_string(selected->preset));
            for (auto& c : luban::subos::policy::diff(base, *selected))
                if (!c.starts_with("/extends") && !c.starts_with("/resolved")) log::info("  {}", c);
        }
    }

    luban::subos::policy::Policy after = selected ? *selected : preset ? luban::subos::policy::preset(*preset) : before;
    if (!selected && !preset && before.preset == luban::subos::policy::Preset::Legacy) {
        // The first declaration of an undeclared instance starts from dev.
        after = luban::subos::policy::preset(luban::subos::policy::Preset::Dev);
    }
    if (net) after.net = *net;
    if (proxy) after.proxy = *proxy;
    if (tz) {
        after.tz = *tz;
        if (after.identity != luban::subos::policy::Identity::Neutral)
            log::info("--tz takes effect with a neutral identity (the private and locked presets); "
                      "'{}' keeps the host's for now", name);
    }
    if (fetch) after.fetch = *fetch;
    if (index_update) after.index_update = *index_update;
    if (observe) after.observe = *observe;
    if (no_degrade) after.no_degrade = *no_degrade;
    if (grants_allowed) {
        after.grants_allowed.clear();
        for (auto& g : *grants_allowed) after.grants_allowed.insert(g);
    }
    for (auto& g : allow) {
        if (std::ranges::find(luban::subos::policy::kGrants, std::string_view(g)) == luban::subos::policy::kGrants.end()) {
            usageError("--allow " + g + ": not a grant"); return 1;
        }
        after.grants.insert(g);
    }
    for (auto& g : disallow) { after.grants.erase(g); after.grants_allowed.erase(g); }
    for (auto& e : env_pass)
        if (std::ranges::find(after.env_pass, e) == after.env_pass.end()) after.env_pass.push_back(e);
    std::erase_if(after.mounts, [&](const luban::subos::policy::Mount& m) {
        return unmounts.contains(m.src) || unmounts.contains(m.dst);
    });
    for (auto m : mounts) {
        if (!m.mode_given && after.mounts_ro_default) m.rw = false;
        std::erase_if(after.mounts, [&](const luban::subos::policy::Mount& x) { return x.src == m.src; });
        after.mounts.push_back(std::move(m));
    }

    if (auto why = luban::subos::policy::not_enforced(after)) { usageError(*why); return 1; }
    if (auto w = luban::subos::policy_store::write(home, name, after); !w) {
        stream.emit(ErrorEvent{ .code = ErrorCode::Internal, .message = w.error(), .recoverable = true });
        return 1;
    }
    auto changes = luban::subos::policy::diff(before, after);
    luban::journal::append(home.logs_dir(name) / "events.ndjson", luban::journal::Event{
        .kind = luban::journal::Kind::Lifecycle,
        .fields = {{"event", "policy-change"}, {"instance", name}, {"diff", changes}}});
    if (json) {
        std::println(std::cout, "{}", nlohmann::json{{"instance", name}, {"diff", changes},
                                          {"policy", luban::subos::policy::to_json(after)}}.dump());
    } else {
        log::info("'{}' policy ({}):", name, luban::subos::policy::to_string(after.preset));
        for (auto& c : changes) log::info("  {}", c);
        if (xlings::subos::sessions::find(home, name))
            log::info("the running session keeps its isolation until `xlings subos stop {}`", name);
    }
    return 0;
}

// `subos doctor [<name>] [--json] [--fix]` (design §14, C25): is each
// instance able to do what it declares, on this host? Findings, not repairs:
// `--fix` only re-installs a selected policy package's missing payload
// (derived data). A record of a session whose supervisor died is cleaned by
// reading it -- that is what every reader of it does -- and is reported.
int run_doctor_(int argc, char* argv[], EventStream& stream,
                const std::function<void(std::string_view)>& usageError) {
    std::string only;
    int nameIndex = 0;
    bool json = false, fix = false;
    for (int i = 3; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a == "--json") json = true;
        else if (a == "--fix") fix = true;
        else if (!a.empty() && a[0] != '-' && only.empty()) { only = std::string(a); nameIndex = i; }
        else { usageError("unknown option for `xlings subos doctor`: " + std::string(a)); return 1; }
    }
    std::vector<std::string> names;
    if (!only.empty()) {
        auto resolved = resolve_use_name_(only, stream);
        if (resolved.selected.empty()) return resolved.exitCode;
        std::vector<std::string> domainArgs{"subos", "doctor"};
        domainArgs.insert(domainArgs.end(), argv + 3, argv + argc);
        domainArgs[nameIndex - 1] = resolved.selected;
        if (auto result = run_domain_operation_(resolved.selected, domainArgs, stream)) return *result;
        names.push_back(resolved.selected);
    } else {
        for (auto& n : Config::list_subos_names()) if (n != "current") names.push_back(n);
    }
    const auto home = home_view();
    nlohmann::json report{{"instances", nlohmann::json::array()}};
    int errors = 0;
    for (const auto& name : names) {
        nlohmann::json findings = nlohmann::json::array();
        auto add = [&](std::string check, std::string level, std::string detail, std::string fix_hint = {}) {
            if (level == "error") ++errors;
            findings.push_back({{"check", std::move(check)}, {"level", std::move(level)},
                                {"detail", std::move(detail)}, {"fix", std::move(fix_hint)}});
        };
        // The manifest: what the instance holds. Unreadable is not empty.
        {
            const auto manifest = luban::subos::HomeView{Config::paths().homeDir}.instance(name) / ".xlings.json";
            std::error_code ec;
            if (fs::exists(manifest, ec)) {
                std::ifstream in(manifest, std::ios::binary);
                if (nlohmann::json::parse(in, nullptr, false).is_discarded())
                    add("manifest", "error", manifest.string() + " does not parse",
                        "restore it; nothing rewrites a file it cannot read");
            }
        }
        // The policy: declared, readable, enforceable by this version.
        luban::subos::policy::Policy pol = luban::subos::policy::legacy();
        auto file = luban::subos::policy_store::read(home, name);
        bool supported = true;
        if (!file) {
            add("policy", "error", file.error(), "xlings subos config " + name + " --reset");
        } else if (*file) {
            pol = **file;
            if (auto compatible = luban::subos::policy::check_client(pol, Info::VERSION); !compatible) {
                supported = false;
                add("client", "error", compatible.error(), "xlings self update");
            }
            add("policy", "ok", std::format("{} ({})", home.policy_file(name).string(), luban::subos::policy::to_string(pol.preset)));
        } else {
            add("policy", "ok", "none of its own");
        }
        // Can it enter here, as declared? Not at all while the policy
        // cannot be read: entry refuses rather than guess (fail closed).
        // Not asked where its owner enters it, by means that are its own.
        const auto left = environment::left_to_owner(home.home, name);
        EventStream quiet;
        const auto eff = left && *left ? nlohmann::json::object() : sandbox::preview(name, pol, quiet);
        if (!left) {
            add("enters", "error", left.error());
        } else if (*left) {
            add("enters", "ok", "by its owner: " + owner::command("enter", name));
        } else if (!file || !supported) {
            add("enters", "error", "refused until the policy is readable and the client meets min_client", "");
        } else if (eff.value("enters", false)) {
            std::string degraded;
            for (auto& d : eff["spec"]["degraded"])
                degraded += (degraded.empty() ? "" : "; ") + d.value("dimension", "") + ": " + d.value("reason", "");
            // The probe is the entry itself (design §18): the same spec, the
            // same supervisor, with `true` for the command.
            std::string cmd = luban::platform::shell_quote(luban::platform::get_executable_path().string());
            for (const auto* a : {"subos", "exec", name.c_str(), "--sandbox", "--"})
                cmd += " " + luban::platform::shell_quote(a);
            cmd += luban::platform::on_windows() ? " cmd /c exit 0" : " true";
            auto [status, output] = luban::platform::run_command_capture(cmd + " 2>&1");
            if (status != 0) {
                while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) output.pop_back();
                add("enters", "error", std::format("backend {} -- entering failed: {}",
                    eff["spec"].value("backend", "?"), output.empty() ? std::format("status {}", status) : output),
                    "xlings self doctor --isolation");
            } else {
                add("enters", degraded.empty() ? "ok" : "warn",
                    std::format("entered{}: {}{}", log::get_level() == log::Level::Debug ? " with " + eff["spec"].value("backend", "?") : std::string{},
                                environment::rows(eff["boundary"])[0].value("value", ""),
                                degraded.empty() ? std::string{} : "; not in effect: " + degraded));
            }
        } else {
            std::string why, fixes;
            for (auto& m : eff["missing"]) {
                why += (why.empty() ? "" : "; ") + m.value("dimension", "") + ": " + m.value("reason", "");
                if (auto f = m.value("fix", ""); !f.empty() && fixes.find(f) == std::string::npos)
                    fixes += (fixes.empty() ? "" : "; ") + f;
            }
            add("enters", "warn", "cannot enter on this host: " + why, fixes);
        }
        // A selected policy package: still the payload it was locked to?
        if (pol.package) {
            const auto& from = pol.package->from;
            const auto colon = from.find(':'), at = from.rfind('@');
            const auto dir = Config::paths().homeDir / "data" / "xpkgs"
                / (from.substr(0, colon) + "-x-" + from.substr(colon + 1, at - colon - 1)) / from.substr(at + 1);
            auto sha = luban::sha256::hex_file(dir / "policy.json");
            if (!sha && fix) {
                (void)luban::platform::run_argv({luban::platform::get_executable_path().string(), "install", from, "-y", "--no-declare"});
                sha = luban::sha256::hex_file(dir / "policy.json");
            }
            if (!sha)
                add("package", "warn", from + " is not installed (the instance keeps its copy of the policy)",
                    "xlings subos doctor " + name + " --fix");
            else if (*sha != pol.package->sha256)
                add("package", "warn", from + " changed since it was selected (sha256 " + sha->substr(0, 12) + "...)",
                    "xlings subos config " + name + " --policy-upgrade");
            else
                add("package", "ok", from + " (sha256 matches)");
        }
        // Sessions: a record whose supervisor is gone is removed by reading it.
        {
            std::error_code ec;
            const bool recorded = fs::exists(home.run_dir(name) / "session.json", ec);
            auto live = xlings::subos::sessions::find(home, name);
            if (live) add("session", "ok", "running (" + live->id + ")");
            else if (recorded) add("session", "ok", "a record of a session that had ended was removed");
        }
        report["instances"].push_back({{"instance", name}, {"findings", findings}});
    }
    {
        EventStream quiet;
        report["gates"] = sandbox::preview(names.empty() ? std::string("default") : names.front(),
                                           luban::subos::policy::legacy(), quiet)["gates"];
    }
    report["errors"] = errors;
    if (json) {
        std::println(std::cout, "{}", report.dump());
        return errors ? 1 : 0;
    }
    for (auto& inst : report["instances"]) {
        auto fields = nlohmann::json::array(), unmet = nlohmann::json::array();
        for (const auto& f : inst["findings"]) {
            const auto level = f.value("level", ""), check = f.value("check", "");
            unmet.push_back({{"dimension", check}, {"reason", f.value("detail", "")}, {"fix", f.value("fix", "")}});
            auto row = environment::lacking(level == "ok" ? "✓ " + check : level == "error" ? "✗ " + check : check, unmet.back());
            row["alert"] = level == "warn";
            fields.push_back(std::move(row));
        }
        auto next = environment::remedies(unmet);
        stream.emit(DataEvent{"info_panel", nlohmann::json{{"title", "subos " + inst.value("instance", "")}, {"fields", std::move(fields)}, {"next", std::move(next)}}.dump()});
    }
    if (log::get_level() == log::Level::Debug) stream.emit(DataEvent{"table", environment::parts(report["gates"]).dump()});
    return errors ? 1 : 0;
}

// `subos status <name>`: what the instance asks for, what this host gives it,
// and why not when it does not (design §14).
int run_status_(int argc, char* argv[], EventStream& stream,
                const std::function<void(std::string_view)>& usageError) {
    std::string name;
    bool json = false;
    for (int i = 3; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a == "--json") json = true;
        else if (!a.empty() && a[0] != '-' && name.empty()) name = std::string(a);
        else { usageError("unknown option for `xlings subos status`: " + std::string(a)); return 1; }
    }
    if (name.empty()) {
        int rc = 0;
        name = pick_subos_or_fail_("status", stream, usageError, &rc);
        if (name.empty()) return rc;
    }
    auto resolved = resolve_use_name_(name, stream);
    if (resolved.selected.empty()) return resolved.exitCode;
    name = resolved.selected;
    std::vector<std::string> domainArgs{"subos", "status", name};
    if (json) domainArgs.push_back("--json");
    if (auto result = run_domain_operation_(name, domainArgs, stream)) return *result;
    const auto home = home_view();
    auto file = luban::subos::policy_store::read(home, name, Info::VERSION);
    nlohmann::json out{{"instance", name}};
    luban::subos::policy::Policy pol = luban::subos::policy::legacy();
    if (!file) {
        out["policy_error"] = file.error();
    } else if (*file) {
        pol = **file;
        out["policy_source"] = "file";
    } else {
        out["policy_source"] = "default";
    }
    out["requested"] = luban::subos::policy::to_json(pol);
    const auto left = environment::left_to_owner(home.home, name);
    if (!left) {
        stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput, .message = left.error(), .recoverable = false });
        return 1;
    }
    out["entered_by"] = *left ? "owner" : "xlings";
    EventStream quiet;
    if (*left) {
        out["effective"] = {{"enters", false}, {"missing", nlohmann::json::array()}};
    } else if (!file) {
        out["effective"] = {{"enters", false}, {"missing", nlohmann::json::array({
            {{"dimension", "policy"}, {"reason", file.error()}, {"fix", "xlings self update"}}})}};
    } else {
        out["effective"] = sandbox::preview(name, pol, quiet);
    }
    if (auto live = xlings::subos::sessions::find(home, name)) out["session"] = luban::subos::session::to_json(*live);
    // What it is to this machine (part 2 §3.4): a view, or a root -- its
    // generation, what it would boot, whether it is the host.
    {
        const auto declared_kind = subos_root::read_kind(home.home, name);
        const auto declared_role = subos_root::read_role(home.home, name);
        if (!declared_kind || !declared_role) {
            stream.emit(ErrorEvent{ .code = ErrorCode::InvalidInput,
                .message = !declared_kind ? declared_kind.error() : declared_role.error(),
                .recoverable = false });
            return 1;
        }
        const auto kind = *declared_kind;
        const auto role = *declared_role;
        nlohmann::json root{{"kind", std::string(luban::subos::roles::to_string(kind))}, {"host", role.host},
                            {"boot_entry", role.boot_entry}};
        if (kind == luban::subos::roles::Kind::Rootfs) {
            const auto dir = home.instance(name);
            if (auto g = luban::subos::rootfs::current(dir)) {
                root["generation"] = *g;
                if (auto info = luban::subos::rootfs::info(dir, *g)) {
                    root["links"] = info->links;
                    root["conflicts"] = nlohmann::json::array();
                    for (auto& c : info->conflicts)
                        root["conflicts"].push_back({{"path", c.rel}, {"kept", c.kept}, {"dropped", c.dropped}});
                }
            }
            root["generations"] = luban::subos::rootfs::generations(dir);
            root["tree"] = subos_root::tree_of(home.home, name).string();
        }
        out["root"] = std::move(root);
    }
    // Who it is to the outside, and what a sandbox sharing this kernel cannot
    // hide -- said, not implied (Luban design §C2, §C5).
    if (pol.identity == luban::subos::policy::Identity::Neutral) {
        nlohmann::json id;
        std::error_code ec;
        if (fs::exists(home.persona_file(name), ec)) {
            if (auto persona = luban::subos::persona::read_or_make(home, name)) {
                id["hostname"] = persona->hostname;
                if (!persona->tz_zone.empty())
                    id["tz_resolved"] = {{"zone", persona->tz_zone}, {"proxy", persona->tz_proxy}};
            } else {
                id["persona_error"] = persona.error();
            }
        }
        id["tz"] = !pol.tz.empty() ? pol.tz : pol.net == luban::subos::policy::Net::Proxy ? std::string("proxy") : std::string("UTC");
        id["exposed"] = nlohmann::json::array({"the kernel version (uname)", "the CPU model (/proc/cpuinfo)",
                                               "the host paths of what is bound in (/proc/self/mountinfo)"});
        id["route"] = "a machine view runs it on a kernel of its own";
        out["identity"] = std::move(id);
    }
    // The clipboard, said (it is the first thing a TUI misses in a private
    // environment): the host's through the broker when granted (wl-copy,
    // wl-paste, xclip, xsel inside reach it), else copying through the
    // terminal (OSC 52); the whole display is never needed for it.
    {
        const bool display = pol.grants.contains("display");
        out["clipboard"] = {{"copy", pol.grants.contains("clipboard") || display ? "host" : "terminal (OSC 52)"},
                            {"paste", pol.grants.contains("clipboard-paste") || display ? "host" : "terminal (bracketed paste)"},
                            {"grant", std::format("xlings subos config {} --allow clipboard,clipboard-paste", name)}};
    }
    if (json) {
        std::println(std::cout, "{}", out.dump());
        return 0;
    }
    // How it is held and by whom it is entered; what it is; what it asks for, by the words
    // `subos config` takes.
    const auto& eff = out["effective"];
    const bool all = log::get_level() == log::Level::Debug;
    auto held = nlohmann::json::array(), what = nlohmann::json::array(), next = nlohmann::json::array();
    const auto add = [](nlohmann::json& to, std::string_view label, std::string value, bool alert = false) {
        to.push_back({{"label", label}, {"value", std::move(value)}, {"alert", alert}});
    };
    if (*left) {
        add(held, "entered by", std::format("its owner, {}", owner::program()));
        next.push_back({{"command", owner::command("enter", name)}, {"why", "enter it"}});
    } else if (eff.value("enters", false)) {
        held = environment::rows(eff["boundary"]);
        next = environment::remedies(eff["boundary"]["otherwise"]);
        add(held, "entered by", all ? std::format("xlings, with {}", eff["spec"].value("backend", "?")) : std::string("xlings"));
    } else {
        add(held, "boundary", "it cannot be entered on this host", true);
        for (const auto& m : eff["missing"]) held.push_back(environment::lacking(m.value("dimension", ""), m));
        next = environment::remedies(eff["missing"]);
    }
    if (const auto& r = out["root"]; r.value("kind", "view") == "rootfs") {
        add(what, "root", std::format("generation {} of {}{}{}", r.value("generation", 0), r["generations"].size(),
                                      r.value("host", false) ? ", the running host" : "", r.value("boot_entry", false) ? ", a boot entry" : ""));
        add(what, "tree", r.value("tree", ""));
        for (const auto& c : r.value("conflicts", nlohmann::json::array()))
            add(what, "conflict", std::format("/{}: {} kept, {} dropped", c.value("path", ""), c.value("kept", ""), c.value("dropped", "")), true);
    }
    if (out.contains("session"))
        add(what, "session", std::format("{}, {}", out["session"].value("id", ""), out["session"].value("detached", false) ? "detached" : "attached"));
    if (out.contains("policy_error")) add(what, "policy", out["policy_error"].get<std::string>(), true);
    else add(what, "policy", out.value("policy_source", "") == "default" ? std::string("none of its own") : std::string(luban::subos::policy::to_string(pol.preset)));
    add(what, "net", std::string(luban::subos::policy::to_string(pol.net)));
    add(what, "fetch", std::string(luban::subos::policy::to_string(pol.fetch)));
    add(what, "observe", std::string(luban::subos::policy::to_string(pol.observe)));
    if (out.contains("identity")) {
        const auto& id = out["identity"];
        std::string tz = id.value("tz", "UTC");
        if (id.contains("tz_resolved")) tz += " -> " + id["tz_resolved"].value("zone", "");
        add(what, "identity", std::format("neutral: {}, {}", id.value("hostname", "its host name is made on the first entry"), tz));
        add(what, "not hidden", "the kernel version, the CPU model, the host paths of what is bound in; " + id.value("route", ""));
    } else {
        add(what, "identity", "host");
    }
    {
        const auto& cb = out["clipboard"];
        const auto whose = [&](const char* way) { return std::string(cb.value(way, "") == "host" ? "the host's" : "the terminal's"); };
        const auto copy = whose("copy"), paste = whose("paste");
        add(what, "clipboard", copy == paste ? copy : std::format("copies to {}, pastes from {}", copy, paste));
        if (all && (copy != "the host's" || paste != copy)) next.push_back({{"command", cb.value("grant", "")}, {"why", "the host's clipboard"}});
    }
    if (!all && !*left) next.push_back({{"command", std::format("xlings subos status {} --verbose", name)}, {"why", "what holds each part here"}});
    stream.emit(DataEvent{"info_panel", nlohmann::json{{"title", name}, {"fields", std::move(held)}, {"extra_fields", std::move(what)}, {"next", std::move(next)}}.dump()});
    if (all && eff.contains("gates")) stream.emit(DataEvent{"table", environment::parts(eff["gates"]).dump()});
    return 0;
}

}  // namespace xlings::subos
