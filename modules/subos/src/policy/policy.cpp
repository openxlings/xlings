module xlings.subos.policy;

import std;
import xlings.libs.json;

namespace xlings::subos::policy {

std::string_view to_string(Preset p) {
    switch (p) {
    case Preset::Dev:     return "dev";
    case Preset::Private: return "private";
    case Preset::Locked:  return "locked";
    default:              return "legacy";
    }
}

std::string_view to_string(Net n) {
    switch (n) {
    case Net::Nat:   return "nat";
    case Net::None:  return "none";
    case Net::Proxy: return "proxy";
    default:         return "host";
    }
}

std::string_view to_string(Fetch f) {
    switch (f) {
    case Fetch::Ask:   return "ask";
    case Fetch::Layer: return "layer";
    case Fetch::Deny:  return "deny";
    default:           return "auto";
    }
}

std::string_view to_string(Observe o) {
    switch (o) {
    case Observe::Off:      return "off";
    case Observe::Standard: return "standard";
    case Observe::Full:     return "full";
    default:                return "basic";
    }
}

std::optional<Preset> preset_from_string(std::string_view s) {
    for (auto p : {Preset::Legacy, Preset::Dev, Preset::Private, Preset::Locked})
        if (to_string(p) == s) return p;
    return std::nullopt;
}

std::optional<Net> net_from_string(std::string_view s) {
    for (auto n : {Net::Host, Net::Nat, Net::None, Net::Proxy})
        if (to_string(n) == s) return n;
    return std::nullopt;
}

std::optional<Fetch> fetch_from_string(std::string_view s) {
    for (auto f : {Fetch::Auto, Fetch::Ask, Fetch::Layer, Fetch::Deny})
        if (to_string(f) == s) return f;
    return std::nullopt;
}

std::optional<Observe> observe_from_string(std::string_view s) {
    for (auto o : {Observe::Off, Observe::Basic, Observe::Standard, Observe::Full})
        if (to_string(o) == s) return o;
    return std::nullopt;
}

Policy legacy() {
    Policy p;
    p.preset = Preset::Legacy;
    p.env_pass.assign(kDevEnvPass.begin(), kDevEnvPass.end());
    for (auto g : kGrants)
        if (std::ranges::find(kExplicitGrants, g) == kExplicitGrants.end()) p.grants_allowed.insert(std::string(g));
    return p;
}

bool env_name_matches(std::string_view name, std::span<const std::string> patterns) {
    for (const auto& p : patterns) {
        if (!p.empty() && p.back() == '*') {
            if (name.starts_with(std::string_view(p).substr(0, p.size() - 1))) return true;
        } else if (name == p) {
            return true;
        }
    }
    return false;
}

}  // namespace xlings::subos::policy

namespace xlings::subos::policy {

namespace {

int rank(Net n) {
    switch (n) {
    case Net::Host:  return 0;
    case Net::Nat:   return 1;
    case Net::Proxy: return 2;
    case Net::None:  return 3;
    }
    return 0;
}

int rank(Fetch f) {
    switch (f) {
    case Fetch::Auto:  return 0;
    case Fetch::Layer: return 1;
    case Fetch::Ask:   return 2;
    case Fetch::Deny:  return 3;
    }
    return 0;
}

int rank(Observe o) {
    switch (o) {
    case Observe::Off:      return 0;
    case Observe::Basic:    return 1;
    case Observe::Standard: return 2;
    case Observe::Full:     return 3;
    }
    return 0;
}

bool free_key(std::string_view k) { return k == "comment" || k.starts_with("x-"); }

std::expected<std::vector<std::string>, std::string> string_list(const nlohmann::json& j,
                                                                 std::string_view where) {
    if (!j.is_array()) return std::unexpected(std::format("{} must be a list of strings", where));
    std::vector<std::string> out;
    for (auto& e : j) {
        if (!e.is_string()) return std::unexpected(std::format("{} must be a list of strings", where));
        out.push_back(e.get<std::string>());
    }
    return out;
}

}  // namespace

std::string_view to_string(Action a) {
    switch (a) {
    case Action::Allow: return "allow";
    case Action::Ask:   return "ask";
    default:            return "deny";
    }
}

bool glob_match(std::string_view pat, std::string_view text) {
    std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
    while (t < text.size()) {
        if (p < pat.size() && (pat[p] == '?' || pat[p] == text[t])) { ++p; ++t; }
        else if (p < pat.size() && pat[p] == '*') { star = p++; mark = t; }
        else if (star != std::string_view::npos) { p = star + 1; t = ++mark; }
        else return false;
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

std::optional<std::uint64_t> parse_size(std::string_view text) {
    std::uint64_t mult = 1;
    auto upper = std::string(text);
    for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    std::string_view v(upper);
    for (auto [suffix, m] : std::initializer_list<std::pair<std::string_view, std::uint64_t>>{
             {"TB", 1ull << 40}, {"GB", 1ull << 30}, {"MB", 1ull << 20}, {"KB", 1ull << 10},
             {"T", 1ull << 40}, {"G", 1ull << 30}, {"M", 1ull << 20}, {"K", 1ull << 10}, {"B", 1}}) {
        if (v.ends_with(suffix)) { mult = m; v.remove_suffix(suffix.size()); break; }
    }
    std::uint64_t n = 0;
    auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), n);
    if (ec != std::errc{} || ptr != v.data() + v.size() || v.empty()) return std::nullopt;
    return n * mult;
}

Policy preset(Preset which) {
    Policy p = legacy();
    p.preset = which;
    p.extends = std::string(to_string(which));
    switch (which) {
    case Preset::Legacy:
    case Preset::Dev:
        break;
    case Preset::Private:
        p.net = Net::Nat;
        p.fetch = Fetch::Ask;
        p.index_update = Fetch::Ask;
        p.observe = Observe::Standard;
        p.identity = Identity::Neutral;   // tz unchosen: the proxy's exit, else UTC
        p.env_pass.assign({"http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY",
                           "no_proxy", "NO_PROXY", "all_proxy", "ALL_PROXY"});
        p.env_explicit_any = false;
        for (auto d : {"fs", "pid", "net"}) p.needs[d] = Need::Must;
        break;
    case Preset::Locked:
        p.net = Net::None;
        p.fetch = Fetch::Deny;
        p.index_update = Fetch::Deny;
        p.observe = Observe::Full;
        p.identity = Identity::Neutral;   // tz unchosen: UTC (no network to ask)
        p.env_pass.clear();
        p.env_explicit_any = false;
        p.grants_allowed.clear();
        p.mounts_ro_default = true;
        p.disable_userns = true;
        for (auto d : {"fs", "pid", "net", "identity", "terminal"}) p.needs[d] = Need::Must;
        break;
    }
    return p;
}

namespace {

struct ClientVersion {
    std::array<std::uint64_t, 4> parts{};
    std::vector<std::string> prerelease;
};

std::expected<ClientVersion, std::string> client_version(std::string_view text) {
    const auto original = text;
    auto invalid = [&]() -> std::expected<ClientVersion, std::string> {
        return std::unexpected(std::format("invalid client version '{}'", original));
    };
    ClientVersion result;
    const auto suffix = text.find_first_of("-+");
    const auto core = text.substr(0, suffix);
    auto rest = core;
    int count = 0;
    while (!rest.empty()) {
        if (count == 4) return invalid();
        const auto dot = rest.find('.');
        const auto part = rest.substr(0, dot);
        if (part.empty() || (part.size() > 1 && part[0] == '0')) return invalid();
        std::uint64_t number = 0;
        auto parsed = std::from_chars(part.data(), part.data() + part.size(), number);
        if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size()) return invalid();
        result.parts[count++] = number;
        if (dot == std::string_view::npos) break;
        rest.remove_prefix(dot + 1);
        if (rest.empty()) return invalid();
    }
    if (count != 3 && count != 4) return invalid();
    if (count == 4) {
        const auto& v = result.parts;
        if (suffix != std::string_view::npos || v[0] < 1000 || v[0] > 9999
            || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31) return invalid();
        const auto date = std::chrono::year(static_cast<int>(v[0]))
                        / std::chrono::month(static_cast<unsigned>(v[1]))
                        / std::chrono::day(static_cast<unsigned>(v[2]));
        if (!date.ok()) return invalid();
        return result;
    }
    if (suffix == std::string_view::npos) return result;
    auto tail = text.substr(suffix);
    auto identifiers = [&](std::string_view list, bool prerelease) {
        if (list.empty()) return false;
        while (!list.empty()) {
            const auto dot = list.find('.');
            const auto id = list.substr(0, dot);
            if (id.empty()) return false;
            bool numeric = true;
            for (const char c : id) {
                const bool digit = c >= '0' && c <= '9';
                if (!digit && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '-')
                    return false;
                numeric = numeric && digit;
            }
            if (prerelease && numeric && id.size() > 1 && id[0] == '0') return false;
            if (prerelease) result.prerelease.emplace_back(id);
            if (dot == std::string_view::npos) break;
            list.remove_prefix(dot + 1);
            if (list.empty()) return false;
        }
        return true;
    };
    if (tail[0] == '-') {
        tail.remove_prefix(1);
        const auto plus = tail.find('+');
        if (!identifiers(tail.substr(0, plus), true)) return invalid();
        if (plus == std::string_view::npos) return result;
        tail.remove_prefix(plus);
    }
    if (tail.empty() || tail[0] != '+' || !identifiers(tail.substr(1), false)) return invalid();
    return result;
}

}  // namespace

std::expected<int, std::string> compare_client_versions(std::string_view lhs, std::string_view rhs) {
    const auto left = client_version(lhs), right = client_version(rhs);
    if (!left) return std::unexpected(left.error());
    if (!right) return std::unexpected(right.error());
    if (left->parts != right->parts) return left->parts < right->parts ? -1 : 1;
    if (left->prerelease.empty() != right->prerelease.empty())
        return left->prerelease.empty() ? 1 : -1;
    const auto numeric = [](std::string_view value) {
        return std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; });
    };
    const auto& a = left->prerelease;
    const auto& b = right->prerelease;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        if (a[i] == b[i]) continue;
        const bool an = numeric(a[i]), bn = numeric(b[i]);
        if (an != bn) return an ? -1 : 1;
        if (an && a[i].size() != b[i].size()) return a[i].size() < b[i].size() ? -1 : 1;
        return a[i] < b[i] ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

std::expected<void, std::string> check_client(const Policy& p, std::string_view version) {
    if (p.min_client.empty()) return {};
    const auto order = compare_client_versions(version, p.min_client);
    if (!order) return std::unexpected("E_POLICY_CLIENT: " + order.error());
    if (*order < 0)
        return std::unexpected(std::format(
            "E_POLICY_CLIENT: policy requires xlings >= {}, client is {}; "
            "upgrade the entry with `xlings self update` before entering", p.min_client, version));
    return {};
}

std::expected<Policy, std::string> from_json(const nlohmann::json& doc) {
    if (!doc.is_object()) return std::unexpected("policy: not a JSON object");
    auto unknown = [](std::string_view where) {
        return std::unexpected(std::format(
            "policy: unknown field '{}' -- this version of xlings does not know it, and an "
            "isolation setting it cannot enforce is refused rather than ignored", where));
    };
    auto bad = [](std::string_view where, std::string_view value) {
        return std::unexpected(std::format("policy: {} = '{}' is not a value this version knows",
                                           where, value));
    };

    Policy p = preset(Preset::Dev);
    if (auto it = doc.find("extends"); it != doc.end()) {
        if (!it->is_string()) return std::unexpected("policy: extends must be a string");
        const auto ext = it->get<std::string>();
        if (is_package_ref(ext)) {
            // Selected from a package: the copy below is the policy; `resolved`
            // says where it came from and which preset that package built on.
            auto r = doc.find("resolved");
            if (r == doc.end() || !r->is_object() || !r->contains("from") || !r->contains("sha256"))
                return std::unexpected(std::format(
                    "policy: extends = '{}' without `resolved` -- select the package with "
                    "`xlings subos config <name> --sandbox {}`", ext, ext));
            auto base = preset_from_string(r->value("base", "dev"));
            if (!base || *base == Preset::Legacy) return bad("resolved.base", r->value("base", ""));
            p = preset(*base);
            p.extends = ext;
            p.package = Policy::Package{ r->value("from", ""), r->value("sha256", "") };
        } else {
            auto base = preset_from_string(ext);
            if (!base || *base == Preset::Legacy) return bad("extends", ext);
            p = preset(*base);
        }
    }
    for (auto it = doc.begin(); it != doc.end(); ++it) {
        const auto& key = it.key();
        if (key == "extends" || key == "resolved" || free_key(key)) continue;
        const auto& v = it.value();
        if (key == "min_client") {
            if (!v.is_string()) return std::unexpected("policy: min_client must be a version string");
            p.min_client = v.get<std::string>();
            if (auto valid = client_version(p.min_client); !valid)
                return std::unexpected("policy: min_client: " + valid.error());
        } else if (key == "isolation") {
            if (!v.is_object()) return std::unexpected("policy: isolation must be an object");
            for (auto f = v.begin(); f != v.end(); ++f) {
                const auto& k = f.key();
                const auto& fv = f.value();
                const auto where = "isolation." + k;
                if (free_key(k)) continue;
                if (k == "net") {
                    auto n = fv.is_string() ? net_from_string(fv.get<std::string>()) : std::nullopt;
                    if (!n) return bad(where, fv.dump());
                    p.net = *n;
                } else if (k == "proxy") {
                    if (!fv.is_string()) return bad(where, fv.dump());
                    p.proxy = fv.get<std::string>();
                } else if (k == "identity") {
                    if (fv.is_string()) {
                        if (fv == "host") p.identity = Identity::Host;
                        else if (fv == "neutral") p.identity = Identity::Neutral;
                        else return bad(where, fv.dump());
                    } else if (fv.is_object()) {
                        p.identity = Identity::Neutral;
                        for (auto g = fv.begin(); g != fv.end(); ++g) {
                            if (g.key() == "tz" && g.value().is_string()) p.tz = g.value().get<std::string>();
                            else if (g.key() == "geo_lookup" && g.value().is_string())
                                p.geo_lookup = g.value().get<std::string>();
                            else if (!free_key(g.key())) return unknown(where + "." + g.key());
                        }
                    } else {
                        return bad(where, fv.dump());
                    }
                } else if (k == "grants" || k == "grants_allowed") {
                    auto list = string_list(fv, where);
                    if (!list) return std::unexpected(list.error());
                    std::set<std::string, std::less<>> set;
                    for (auto& g : *list) {
                        if (std::ranges::find(kGrants, std::string_view(g)) == kGrants.end())
                            return bad(where, g);
                        set.insert(g);
                    }
                    (k == "grants" ? p.grants : p.grants_allowed) = std::move(set);
                } else if (k == "env_pass") {
                    auto list = string_list(fv, where);
                    if (!list) return std::unexpected(list.error());
                    p.env_pass = std::move(*list);
                } else if (k == "disable_userns" || k == "no_degrade") {
                    if (!fv.is_boolean()) return bad(where, fv.dump());
                    (k == "disable_userns" ? p.disable_userns : p.no_degrade) = fv.get<bool>();
                } else if (k == "needs") {
                    if (!fv.is_object()) return bad(where, fv.dump());
                    for (auto g = fv.begin(); g != fv.end(); ++g) {
                        if (g.value() == "must") p.needs[g.key()] = Need::Must;
                        else if (g.value() == "should") p.needs[g.key()] = Need::Should;
                        else return bad(where + "." + g.key(), g.value().dump());
                    }
                } else {
                    return unknown(where);
                }
            }
        } else if (key == "mounts") {
            if (!v.is_array()) return std::unexpected("policy: mounts must be a list");
            p.mounts.clear();
            for (auto& m : v) {
                if (!m.is_object() || !m.contains("src") || !m["src"].is_string())
                    return std::unexpected("policy: each mount needs a src");
                Mount mount{ .src = m["src"].get<std::string>(),
                             .dst = m.value("dst", std::string{}),
                             .rw = !p.mounts_ro_default };
                for (auto f = m.begin(); f != m.end(); ++f) {
                    if (f.key() == "src" || f.key() == "dst" || free_key(f.key())) continue;
                    if (f.key() != "mode") return unknown("mounts[]." + f.key());
                    if (f.value() == "ro") mount.rw = false;
                    else if (f.value() == "rw") mount.rw = true;
                    else return bad("mounts[].mode", f.value().dump());
                }
                p.mounts.push_back(std::move(mount));
            }
        } else if (key == "permissions") {
            if (!v.is_object()) return std::unexpected("policy: permissions must be an object");
            for (auto f = v.begin(); f != v.end(); ++f) {
                const auto& k = f.key();
                const auto& fv = f.value();
                if (free_key(k)) continue;
                if (k == "index_update") {
                    auto a = fv.is_string() ? fetch_from_string(fv.get<std::string>()) : std::nullopt;
                    if (!a) return bad("permissions.index_update", fv.dump());
                    p.index_update = *a;
                } else if (k == "fetch") {
                    if (fv.is_string()) {
                        auto a = fetch_from_string(fv.get<std::string>());
                        if (!a) return bad("permissions.fetch", fv.dump());
                        p.fetch = *a;
                        continue;
                    }
                    if (!fv.is_object()) return bad("permissions.fetch", fv.dump());
                    for (auto g = fv.begin(); g != fv.end(); ++g) {
                        if (free_key(g.key())) continue;
                        if (g.key() == "default") {
                            auto a = g.value().is_string() ? fetch_from_string(g.value().get<std::string>())
                                                           : std::nullopt;
                            if (!a) return bad("permissions.fetch.default", g.value().dump());
                            p.fetch = *a;
                        } else if (g.key() == "rules") {
                            if (!g.value().is_array()) return bad("permissions.fetch.rules", "not a list");
                            p.fetch_rules.clear();
                            for (auto& r : g.value()) {
                                if (!r.is_object()) return bad("permissions.fetch.rules[]", r.dump());
                                Policy::Rule rule;
                                for (auto h = r.begin(); h != r.end(); ++h) {
                                    const auto& rk = h.key();
                                    if (free_key(rk)) continue;
                                    if (rk == "match" && h.value().is_string()) rule.match = h.value().get<std::string>();
                                    else if (rk == "index" && h.value().is_string()) rule.index = h.value().get<std::string>();
                                    else if (rk == "size_gt" && h.value().is_string()) {
                                        auto sz = parse_size(h.value().get<std::string>());
                                        if (!sz) return bad("permissions.fetch.rules[].size_gt", h.value().dump());
                                        rule.size_gt = *sz;
                                    } else if (rk == "action" && h.value().is_string()) {
                                        auto a = fetch_from_string(h.value().get<std::string>());
                                        if (!a) return bad("permissions.fetch.rules[].action", h.value().dump());
                                        rule.action = *a;
                                    } else return unknown("permissions.fetch.rules[]." + rk);
                                }
                                p.fetch_rules.push_back(std::move(rule));
                            }
                        } else return unknown("permissions.fetch." + g.key());
                    }
                } else {
                    return unknown("permissions." + k);
                }
            }
        } else if (key == "observe") {
            if (!v.is_object()) return std::unexpected("policy: observe must be an object");
            for (auto f = v.begin(); f != v.end(); ++f) {
                if (free_key(f.key()) || f.key() == "retention" || f.key() == "redact") continue;
                if (f.key() != "level") return unknown("observe." + f.key());
                auto o = f.value().is_string() ? observe_from_string(f.value().get<std::string>())
                                               : std::nullopt;
                if (!o) return bad("observe.level", f.value().dump());
                p.observe = *o;
            }
        } else {
            return unknown(key);
        }
    }
    if (auto why = not_enforced(p)) return std::unexpected("policy: " + *why);
    return p;
}

std::optional<std::string> not_enforced(const Policy& p) {
    (void)p;
    return std::nullopt;
}

bool fetches_into_layer(const Policy& p) {
    bool layer = p.fetch == Fetch::Layer || p.index_update == Fetch::Layer;
    for (const auto& r : p.fetch_rules) layer = layer || r.action == Fetch::Layer;
    return layer;
}

bool is_package_ref(std::string_view extends) {
    return extends.find(':') != std::string_view::npos;
}

std::expected<Policy, std::string> from_package(const nlohmann::json& doc, std::string_view ref,
                                                Policy::Package resolved) {
    if (!doc.is_object()) return std::unexpected("not a JSON object");
    if (doc.contains("resolved")) return std::unexpected("a package's policy carries no `resolved`");
    if (auto it = doc.find("extends"); it != doc.end() && it->is_string()
        && is_package_ref(it->get<std::string>()))
        return std::unexpected(std::format(
            "it extends another package ({}); a package extends a built-in preset or nothing",
            it->get<std::string>()));
    auto p = from_json(doc);
    if (!p) return p;
    p->extends = std::string(ref);
    p->package = std::move(resolved);
    return p;
}

nlohmann::json to_json(const Policy& p) {
    nlohmann::json j;
    if (!p.min_client.empty()) j["min_client"] = p.min_client;
    j["extends"] = p.extends.empty() ? std::string(to_string(p.preset)) : p.extends;
    if (p.package)
        j["resolved"] = {{"from", p.package->from}, {"sha256", p.package->sha256},
                         {"base", std::string(to_string(p.preset))}};
    nlohmann::json iso;
    iso["net"] = std::string(to_string(p.net));
    if (!p.proxy.empty()) iso["proxy"] = p.proxy;
    if (p.identity == Identity::Neutral) {
        // A zone is written only when one was chosen: an unchosen one follows
        // the network (the proxy's exit, or UTC), and writing "UTC" here would
        // turn that default into a choice nobody made.
        iso["identity"] = nlohmann::json::object();
        if (!p.tz.empty()) iso["identity"]["tz"] = p.tz;
        if (!p.geo_lookup.empty()) iso["identity"]["geo_lookup"] = p.geo_lookup;
    } else {
        iso["identity"] = "host";
    }
    iso["grants"] = std::vector<std::string>(p.grants.begin(), p.grants.end());
    iso["grants_allowed"] = std::vector<std::string>(p.grants_allowed.begin(), p.grants_allowed.end());
    iso["env_pass"] = p.env_pass;
    iso["disable_userns"] = p.disable_userns;
    iso["no_degrade"] = p.no_degrade;
    if (!p.needs.empty()) {
        nlohmann::json needs = nlohmann::json::object();
        for (auto& [d, n] : p.needs) needs[d] = n == Need::Must ? "must" : "should";
        iso["needs"] = needs;
    }
    j["isolation"] = iso;
    j["mounts"] = nlohmann::json::array();
    for (auto& m : p.mounts) {
        nlohmann::json e{{"src", m.src}, {"mode", m.rw ? "rw" : "ro"}};
        if (!m.dst.empty()) e["dst"] = m.dst;
        j["mounts"].push_back(e);
    }
    nlohmann::json fetch{{"default", std::string(to_string(p.fetch))}};
    if (!p.fetch_rules.empty()) {
        fetch["rules"] = nlohmann::json::array();
        for (auto& r : p.fetch_rules) {
            nlohmann::json e{{"match", r.match}, {"action", std::string(to_string(r.action))}};
            if (!r.index.empty()) e["index"] = r.index;
            if (r.size_gt) e["size_gt"] = std::to_string(r.size_gt);
            fetch["rules"].push_back(e);
        }
    }
    j["permissions"] = {{"fetch", fetch}, {"index_update", std::string(to_string(p.index_update))}};
    j["observe"] = {{"level", std::string(to_string(p.observe))}};
    return j;
}

nlohmann::json to_handed(const Policy& p) {
    nlohmann::json j = {
        {"preset", std::string(to_string(p.preset))}, {"net", std::string(to_string(p.net))},
        {"proxy", p.proxy}, {"fetch", std::string(to_string(p.fetch))},
        {"index_update", std::string(to_string(p.index_update))},
        {"observe", std::string(to_string(p.observe))},
        {"identity", p.identity == Identity::Neutral ? "neutral" : "host"}, {"tz", p.tz},
        {"geo_lookup", p.geo_lookup}, {"env_pass", p.env_pass}, {"env_inherit", p.env_inherit},
        {"env_explicit_any", p.env_explicit_any},
        {"grants", std::vector<std::string>(p.grants.begin(), p.grants.end())},
        {"grants_allowed", std::vector<std::string>(p.grants_allowed.begin(), p.grants_allowed.end())},
        {"disable_userns", p.disable_userns}, {"no_degrade", p.no_degrade},
        {"mounts_ro_default", p.mounts_ro_default}, {"extends", p.extends},
        {"min_client", p.min_client}};
    j["needs"] = nlohmann::json::object();
    for (const auto& [d, n] : p.needs) j["needs"][d] = n == Need::Must ? "must" : "should";
    j["mounts"] = nlohmann::json::array();
    for (const auto& m : p.mounts)
        j["mounts"].push_back({{"src", m.src}, {"dst", m.dst}, {"rw", m.rw}, {"mode_given", m.mode_given}});
    j["fetch_rules"] = nlohmann::json::array();
    for (const auto& r : p.fetch_rules)
        j["fetch_rules"].push_back({{"match", r.match}, {"index", r.index}, {"size_gt", r.size_gt},
                                    {"action", std::string(to_string(r.action))}});
    if (p.package) j["package"] = {{"from", p.package->from}, {"sha256", p.package->sha256}};
    return j;
}

std::expected<Policy, std::string> from_handed(const nlohmann::json& j) {
    const auto bad = [](std::string_view what) {
        return std::unexpected(std::format("a handed policy: {} is not a value this client knows", what));
    };
    try {
        Policy p;
        auto preset = preset_from_string(j.at("preset").get<std::string>());
        auto net = net_from_string(j.at("net").get<std::string>());
        auto fetch = fetch_from_string(j.at("fetch").get<std::string>());
        auto index_update = fetch_from_string(j.at("index_update").get<std::string>());
        auto observe = observe_from_string(j.at("observe").get<std::string>());
        if (!preset) return bad("preset");
        if (!net) return bad("net");
        if (!fetch || !index_update) return bad("fetch");
        if (!observe) return bad("observe");
        p.preset = *preset;
        p.net = *net;
        p.fetch = *fetch;
        p.index_update = *index_update;
        p.observe = *observe;
        p.proxy = j.at("proxy").get<std::string>();
        p.identity = j.at("identity").get<std::string>() == "neutral" ? Identity::Neutral : Identity::Host;
        p.tz = j.at("tz").get<std::string>();
        p.geo_lookup = j.at("geo_lookup").get<std::string>();
        p.env_pass = j.at("env_pass").get<std::vector<std::string>>();
        p.env_inherit = j.at("env_inherit").get<bool>();
        p.env_explicit_any = j.at("env_explicit_any").get<bool>();
        for (const auto& g : j.at("grants")) p.grants.insert(g.get<std::string>());
        for (const auto& g : j.at("grants_allowed")) p.grants_allowed.insert(g.get<std::string>());
        p.disable_userns = j.at("disable_userns").get<bool>();
        p.no_degrade = j.at("no_degrade").get<bool>();
        p.mounts_ro_default = j.at("mounts_ro_default").get<bool>();
        p.extends = j.at("extends").get<std::string>();
        p.min_client = j.at("min_client").get<std::string>();
        const auto& needs = j.at("needs");
        for (auto it = needs.begin(); it != needs.end(); ++it)
            p.needs[it.key()] = it.value() == "must" ? Need::Must : Need::Should;
        for (const auto& m : j.at("mounts"))
            p.mounts.push_back({m.at("src").get<std::string>(), m.at("dst").get<std::string>(),
                                m.at("rw").get<bool>(), m.at("mode_given").get<bool>()});
        for (const auto& r : j.at("fetch_rules")) {
            auto action = fetch_from_string(r.at("action").get<std::string>());
            if (!action) return bad("fetch_rules.action");
            p.fetch_rules.push_back({r.at("match").get<std::string>(), r.at("index").get<std::string>(),
                                     r.at("size_gt").get<std::uint64_t>(), *action});
        }
        if (auto it = j.find("package"); it != j.end())
            p.package = Policy::Package{it->at("from").get<std::string>(), it->at("sha256").get<std::string>()};
        return p;
    } catch (const std::exception& e) {
        return std::unexpected(std::string("a handed policy: ") + e.what());
    }
}

std::expected<Policy, std::string> apply(Policy p, const Overrides& o) {
    if (o.proxy) {
        if (p.net == Net::Proxy && !p.proxy.empty() && *o.proxy != p.proxy)
            return std::unexpected("--proxy cannot replace this instance's declared proxy; its owner may use subos config");
        p.proxy = *o.proxy;
    }
    if (o.net) {
        if (rank(*o.net) < rank(p.net))
            return std::unexpected(std::format("--net {} would loosen this instance's policy (net {})",
                                               to_string(*o.net), to_string(p.net)));
        p.net = *o.net;
    }
    if (o.fetch) {
        if (rank(*o.fetch) < rank(p.fetch))
            return std::unexpected(std::format("--fetch {} would loosen this instance's policy (fetch {})",
                                               to_string(*o.fetch), to_string(p.fetch)));
        p.fetch = *o.fetch;
    }
    if (o.observe && rank(*o.observe) > rank(p.observe)) p.observe = *o.observe;
    for (const auto& g : o.allow) {
        if (std::ranges::find(kGrants, std::string_view(g)) == kGrants.end())
            return std::unexpected(std::format("--allow {}: not a grant (one of: display, audio, "
                                               "camera, gpu, ssh-agent, dbus, host-loopback)", g));
        if (!p.grants.contains(g) && !p.grants_allowed.contains(g))
            return std::unexpected(std::format("--allow {}: this instance's policy does not allow "
                                               "granting it (grants_allowed)", g));
        p.grants.insert(g);
    }
    for (auto m : o.mounts) {
        if (!m.mode_given && p.mounts_ro_default) m.rw = false;
        if (m.rw && p.mounts_ro_default && p.preset == Preset::Locked)
            return std::unexpected(std::format("--mount {}: a locked instance maps read-only", m.src));
        p.mounts.push_back(m);
    }
    if (o.no_degrade) p.no_degrade = true;
    if (auto why = not_enforced(p)) return std::unexpected(*why);
    return p;
}

std::vector<std::string> loosened(const Policy& from, const Policy& to) {
    std::vector<std::string> out;
    if (rank(to.net) < rank(from.net))
        out.push_back(std::format("net {} -> {}", to_string(from.net), to_string(to.net)));
    if (rank(to.fetch) < rank(from.fetch))
        out.push_back(std::format("fetch {} -> {}", to_string(from.fetch), to_string(to.fetch)));
    if (rank(to.index_update) < rank(from.index_update))
        out.push_back(std::format("index_update {} -> {}", to_string(from.index_update), to_string(to.index_update)));
    if (rank(to.observe) < rank(from.observe))
        out.push_back(std::format("observe {} -> {}", to_string(from.observe), to_string(to.observe)));
    if (from.identity == Identity::Neutral && to.identity == Identity::Host) out.push_back("identity neutral -> host");
    for (const auto& [dim, need] : from.needs) {
        auto it = to.needs.find(dim);
        if (need == Need::Must && (it == to.needs.end() || it->second != Need::Must))
            out.push_back(std::format("needs.{} must -> should", dim));
    }
    for (const auto& e : to.env_pass)
        if (std::ranges::find(from.env_pass, e) == from.env_pass.end()) out.push_back("env_pass + " + e);
    if (to.env_inherit && !from.env_inherit) out.push_back("env_inherit");
    if (to.env_explicit_any && !from.env_explicit_any) out.push_back("env_explicit_any");
    for (const auto& m : to.mounts) {
        auto same = std::ranges::find_if(from.mounts, [&](const Mount& f) { return f.src == m.src && f.dst == m.dst; });
        if (same == from.mounts.end()) out.push_back("mount + " + m.src);
        else if (m.rw && !same->rw) out.push_back("mount " + m.src + " ro -> rw");
    }
    for (const auto& g : to.grants) if (!from.grants.contains(g)) out.push_back("grant + " + g);
    for (const auto& g : to.grants_allowed) if (!from.grants_allowed.contains(g)) out.push_back("grants_allowed + " + g);
    if (from.disable_userns && !to.disable_userns) out.push_back("nested user namespaces allowed");
    if (from.no_degrade && !to.no_degrade) out.push_back("no_degrade off");
    if (from.mounts_ro_default && !to.mounts_ro_default) out.push_back("mounts read-write by default");
    // Fetch rules are ordered: any change to them is not provably tighter.
    auto rules_equal = [](const std::vector<Policy::Rule>& a, const std::vector<Policy::Rule>& b) {
        return std::ranges::equal(a, b, [](const Policy::Rule& x, const Policy::Rule& y) {
            return x.match == y.match && x.index == y.index && x.size_gt == y.size_gt && x.action == y.action;
        });
    };
    if (!rules_equal(from.fetch_rules, to.fetch_rules)) out.push_back("fetch rules changed");
    return out;
}

std::vector<std::string> diff(const Policy& a, const Policy& b) {
    // Objects are walked; a list is one value (a reordered or extended grant
    // list reads as one change, not as one line per shifted index).
    std::map<std::string, nlohmann::json> fa, fb;
    std::function<void(const nlohmann::json&, const std::string&, std::map<std::string, nlohmann::json>&)> flat =
        [&](const nlohmann::json& j, const std::string& path, std::map<std::string, nlohmann::json>& out) {
            if (j.is_object()) {
                for (auto it = j.begin(); it != j.end(); ++it) flat(it.value(), path + "/" + it.key(), out);
            } else {
                out[path] = j;
            }
        };
    flat(to_json(a), "", fa);
    flat(to_json(b), "", fb);
    std::vector<std::string> out;
    for (auto& [k, v] : fb) {
        auto it = fa.find(k);
        if (it == fa.end()) out.push_back(std::format("{}: (unset) -> {}", k, v.dump()));
        else if (it->second != v) out.push_back(std::format("{}: {} -> {}", k, it->second.dump(), v.dump()));
    }
    for (auto& [k, v] : fa)
        if (!fb.contains(k)) out.push_back(std::format("{}: {} -> (unset)", k, v.dump()));
    return out;
}

Decision decide(const Policy& p, const Op& op) {
    const auto inst = op.instance.empty() ? std::string("<name>") : op.instance;
    if (op.kind == "policy_change" || op.kind == "instance_admin") {
        if (op.from_inside)
            return {Action::Deny, "only the owner, outside the sandbox, changes this",
                    "xlings subos config " + inst};
        return {Action::Allow, "owner"};
    }
    if (op.kind == "grant") {
        if (p.grants.contains(op.target)) return {Action::Allow, "granted by the policy"};
        if (p.grants_allowed.contains(op.target) && !op.from_inside)
            return {Action::Allow, "grants_allowed"};
        return {Action::Deny, "not granted by this instance's policy",
                std::format("xlings subos config {} --allow {}", inst, op.target)};
    }
    auto to_decision = [&](Fetch f, std::string why) -> Decision {
        const auto owner = std::format("xlings install {} --subos {}", op.target, inst);
        switch (f) {
        case Fetch::Auto:  return {Action::Allow, std::move(why)};
        case Fetch::Layer: return {Action::Allow, why + " (into the instance's own layer)"};
        case Fetch::Ask:   return {Action::Ask, std::move(why), owner};
        default:           return {Action::Deny, std::move(why), owner};
        }
    };
    if (op.kind == "index_update")
        return to_decision(p.index_update, std::format("index_update = {}", to_string(p.index_update)));
    if (op.kind == "fetch") {
        for (std::size_t i = 0; i < p.fetch_rules.size(); ++i) {
            const auto& r = p.fetch_rules[i];
            if (!glob_match(r.match, op.target)) continue;
            if (!r.index.empty() && r.index != op.index) continue;
            if (r.size_gt && !(op.size > r.size_gt)) continue;
            return to_decision(r.action, std::format("fetch rule {} ({} -> {})", i + 1, r.match,
                                                     to_string(r.action)));
        }
        return to_decision(p.fetch, std::format("fetch = {}", to_string(p.fetch)));
    }
    return {Action::Deny, "unknown operation '" + op.kind + "'"};
}

}  // namespace xlings::subos::policy

namespace xlings::subos::policy {

std::expected<Mount, std::string> parse_mount(std::string_view spec, std::string_view home,
                                              std::string_view cwd) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= spec.size()) {
        auto c = spec.find(':', start);
        if (c == std::string_view::npos) c = spec.size();
        parts.emplace_back(spec.substr(start, c - start));
        start = c + 1;
    }
    if (parts.empty() || parts[0].empty() || parts.size() > 3)
        return std::unexpected(std::format("--mount {}: expected <host>[:<inside>][:ro|rw]", spec));
    Mount m;
    auto is_mode = [](const std::string& x) { return x == "ro" || x == "rw"; };
    m.src = parts[0];
    if (parts.size() == 2 && is_mode(parts[1])) {
        m.rw = parts[1] == "rw";
        m.mode_given = true;
    } else if (parts.size() >= 2) {
        m.dst = parts[1];
        if (parts.size() == 3) {
            if (!is_mode(parts[2]))
                return std::unexpected(std::format("--mount {}: the mode is ro or rw", spec));
            m.rw = parts[2] == "rw";
            m.mode_given = true;
        }
    }
    if (m.src == "~" || m.src.starts_with("~/")) m.src = std::string(home) + m.src.substr(1);
    else if (m.src.front() != '/') m.src = std::string(cwd) + "/" + m.src;
    m.src = std::filesystem::path(m.src).lexically_normal().generic_string();
    if (m.dst.starts_with("~/")) m.dst.clear();   // inside, ~ is not the host's home
    return m;
}

}  // namespace xlings::subos::policy
