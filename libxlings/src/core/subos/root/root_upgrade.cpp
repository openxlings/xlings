// `subos` commands over a root's life (design part 2): upgrade along its edition,
// rollback to a generation, its self-check, a boot's record, and what differs.
module xlings.core.subos;

import std;
import mcpplibs.os;
import xlings.core.config;
import xlings.core.home;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer;
import xlings.core.home.domain_producer_source;
import xlings.core.subos.store_closure;
import nlohmann.json;
import xlings.core.log;
import luban.platform;
import luban.platform.stream;
import xlings.core.profile;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import luban.okelf;
import xlings.core.subos.root;
import luban.subos.home_view;
import luban.subos.policy_store;
import luban.subos.policy;
import luban.subos.rootfs;
import luban.subos.root_etc;
import luban.subos.root_check;
import luban.subos.door;
import luban.subos.roles;
import luban.subos.boot;
import luban.journal;
import xlings.core.subos.ports;
import xlings.core.xself;
import xlings.core.xim.extract;
import xlings.core.xim.commands;
import xlings.core.xim.catalog;
import luban.subos.image;
import luban.platform.target;
import luban.subos.tools;
import luban.subos.caps;
import luban.subos.edition;
import xlings.core.version_order;
import xlings.core.confirm;
import :root_shared;

namespace xlings::subos {

using namespace rootcmd_;

namespace {
namespace rf = luban::subos::rootfs;
namespace bt = luban::subos::boot;
}  // namespace

// ── upgrade ──────────────────────────────────────────────────────────
//
// `subos upgrade <name> [--to <version>] [--dry-run] [-y]` (Luban OS design
// part 2 §3.3): an environment made from an edition moves to a newer version
// of it. One new generation (rollback undoes the packages); the packages the
// user moved stay theirs; the ones the edition dropped stay installed; the
// edition's policy is applied only when it allows nothing more than the one
// in force -- a looser one is the owner's explicit `subos config`.

namespace {

std::optional<EditionChain> chain_of_(const std::string& ref, EventStream& stream) {
    EditionChain c;
    std::map<std::string, std::string> by_key;
    std::vector<std::string> order;
    std::vector<nlohmann::json> manifests;
    for (std::string from = ref; !from.empty();) {
        if (c.templates.size() > 8) {
            error_(stream, "the `from` chain is longer than 8: a cycle?");
            return std::nullopt;
        }
        const auto dir = resolve_base_package_(from, stream);
        if (dir.empty()) return std::nullopt;
        std::string resolved = from;
        if (from.find('@') == std::string::npos) resolved += "@" + dir.filename().string();
        c.templates.push_back({resolved, dir});
        manifests.push_back(read_json_(dir / ".xlings.json"));
        from = manifests.back().value("from", std::string());
    }
    for (auto it = manifests.rbegin(); it != manifests.rend(); ++it)   // bottom first
        for (auto& p : it->value("packages", nlohmann::json::array())) {
            if (!p.is_string()) continue;
            const auto key = package_key_(p.get<std::string>());
            if (!by_key.contains(key)) order.push_back(key);
            by_key[key] = p.get<std::string>();
        }
    for (auto& k : order) c.packages.push_back(by_key[k]);
    for (const auto& m : manifests)
        if (auto p = m.find("policy"); p != m.end() && p->is_string()) { c.policy = p->get<std::string>(); break; }
    return c;
}

}  // namespace

// `subos new <name> --from <ref> --dry-run` (design 2026-10-18 §5.3): what a
// system made from `ref` would be -- each layer of its `from` chain with the
// index it resolves in and its manifest as written (a `luban` object
// included), the packages merged, the policy -- read from the templates (small
// xpkgs, installed when missing), nothing made. A program reads it as data
// (`subos_plan`); a person reads the layers.
int plan_from_(const std::string& ref, EventStream& stream) {
    auto chain = chain_of_(ref, stream);
    if (!chain) return 1;
    nlohmann::json layers = nlohmann::json::array();
    for (const auto& [resolved, dir] : chain->templates)
        layers.push_back({{"ref", resolved}, {"index", xim::index_repo_of(resolved).value_or("")},
                          {"manifest", read_json_(dir / ".xlings.json")}});
    nlohmann::json plan{{"layers", layers}, {"packages", chain->packages}};
    if (!chain->policy.empty()) plan["policy"] = chain->policy;
    stream.emit(DataEvent{"subos_plan", plan.dump()});
    for (const auto& l : layers)
        log::info("{}{}", l.value("ref", std::string{}),
                  l.value("index", std::string{}).empty() ? std::string{} : "  (" + l.value("index", std::string{}) + ")");
    log::info("{} package(s){}; nothing was made", chain->packages.size(),
              chain->policy.empty() ? std::string{} : ", policy " + chain->policy);
    return 0;
}

int install_edition_(const Upgrade& up, EventStream& stream) {
    const xim::ScopedSubosOverride here(up.name);
    std::vector<std::string> moving, others;
    for (const auto& s : up.plan.upgrade) (xim::version_in_use(s.key).serves ? moving : others).push_back(s.to);
    for (const auto& s : up.plan.add) others.push_back(s.to);
    if (!moving.empty())
        if (const int rc = xim::cmd_install_step(moving, up.name, stream, /*plumbing=*/false, /*use=*/true); rc != 0) return rc;
    return others.empty() ? 0 : xim::cmd_install_step(others, up.name, stream, /*plumbing=*/false);
}

std::expected<Upgrade, int> plan_upgrade_(const std::string& name, const std::string& to, bool dry, EventStream& stream) {
    const auto home = home_dir_();
    const auto refused = [&](std::string why, std::string hint = {}) {
        error_(stream, std::move(why), std::move(hint));
        return std::unexpected(1);
    };
    const auto now = luban::subos::edition::read(read_json_(luban::subos::HomeView{home}.instance_file(name)));
    if (!now)
        return refused(std::format("'{}' has no edition to upgrade from: it was not made from one, or was made "
                                   "before xlings recorded it (2026.10.11.1)", name),
                       std::format("xlings install <package> --subos {} updates a package; a new SubOS from the "
                                   "edition has the newest of everything", name));
    const auto key = luban::subos::edition::split(now->ref).first;
    // The newest of the edition, or the version asked for -- or another
    // package that replaces it (`--to ns:name[@version]`; design 2026-10-18
    // §15.1). The index is whatever this home has: `xlings update` refreshes it.
    const bool successor = to.find(':') != std::string::npos;
    auto chain = chain_of_(to.empty() ? key : successor ? to : key + "@" + to, stream);
    if (!chain) return std::unexpected(1);
    const auto& top = chain->templates.front();
    const auto manifest = read_json_(top.payload / ".xlings.json");
    if (successor && luban::subos::edition::split(to).first != key) {
        // Only a package that says it replaces this one, in the same index: a
        // package elsewhere cannot take another's systems over.
        bool named = false;
        if (const auto r = manifest.find("replaces"); r != manifest.end()) {
            if (r->is_string()) named = r->get<std::string>() == key;
            else if (r->is_array()) named = std::ranges::any_of(*r, [&](const auto& v) { return v.is_string() && v.template get<std::string>() == key; });
        }
        const auto old_index = xim::index_repo_of(key), new_index = xim::index_repo_of(to);
        if (!named || !old_index || old_index != new_index)
            return refused(!named ? std::format("{} does not replace {}: its manifest names no `replaces` of it", top.ref, key)
                                  : std::format("{} replaces {} from another index: a replacement is honoured within one index",
                                                top.ref, key),
                           std::format("xlings subos upgrade {} (its own newest)", name));
    }
    if (const auto cannot = root_abi_refusal_(manifest)) return refused(std::format("{} cannot run here: {}", top.ref, *cannot));
    if (const auto m = manifest.value("min_client", std::string()); !m.empty()) {
        const auto order = luban::subos::policy::compare_client_versions(Info::VERSION, m);
        if (!order || *order < 0) return refused(std::format("{} needs xlings >= {}, this is {}", top.ref, m, Info::VERSION), "xlings self update");
    }
    // An unpinned package (an agent) follows the index's newest: compared
    // as that version, so one already at it is not an upgrade.
    std::vector<std::string> declared;
    for (const auto& spec : chain->packages) {
        if (spec.find('@') == std::string::npos)
            if (auto v = xim::index_version_of(spec, xim::CatalogAccess::LocalOnly)) {
                declared.push_back(spec + "@" + *v);
                continue;
            }
        declared.push_back(spec);
    }
    Upgrade up{.name = name, .now = *now, .record = *now, .configured = configured_keys_(home, name)};
    // A record from before the edition kept what it brought (2026.10.22.3):
    // the versions older than the one it last brought are taken for what it
    // brought before -- editions move forward, and every upgrade left the
    // version it moved from installed.
    if (!up.record.brought) {
        up.record.brought.emplace();
        for (const auto& c : up.configured) {
            const auto [ck, cv] = luban::subos::edition::split(c);
            const auto r = up.record.packages.find(ck);
            if (r != up.record.packages.end() && !r->second.empty() && !cv.empty()
                && version_order::compare(cv, r->second) < 0)
                (*up.record.brought)[ck].push_back(cv);
        }
    }
    up.plan = luban::subos::edition::plan(up.record, declared, up.configured);

    // The policy: applied when it allows nothing more than the one in force.
    if (!chain->policy.empty() && chain->policy != now->policy) {
        auto current = luban::subos::policy_store::read(luban::subos::HomeView{home}, name);
        auto next = select_policy_package_(chain->policy, /*upgrade=*/false);
        if (!next) { error_(stream, next.error().second); return std::unexpected(next.error().first); }
        const auto base = current && *current ? **current : luban::subos::policy::legacy();
        up.loosened = luban::subos::policy::loosened(base, *next);
        up.applies_policy = up.loosened.empty();
    }
    up.chain = std::move(*chain);

    // The plan is data, rendered by the frontend (xlings' terminal, luban):
    // a system in a prefix domain answers through a relay that carries
    // events, so text printed here would never reach its terminal.
    nlohmann::json data{{"name", name}, {"from", now->ref}, {"to", up.ref()}, {"dry_run", dry}, {"up_to_date", up.nothing()}};
    auto& rows = data["upgrade"] = nlohmann::json::array();
    for (const auto& s : up.plan.upgrade)
        rows.push_back({{"key", s.key}, {"from", s.from},
                        {"to", luban::subos::edition::split(s.to).second.empty() ? "newest" : luban::subos::edition::split(s.to).second}});
    auto& added = data["add"] = nlohmann::json::array();
    for (const auto& s : up.plan.add) added.push_back(s.to);
    auto& kept = data["keep"] = nlohmann::json::array();
    for (const auto& s : up.plan.kept) kept.push_back({{"key", s.key}, {"from", s.from}, {"edition", s.to}});
    for (const auto& k : up.plan.dropped) kept.push_back({{"key", k}, {"dropped", true}});
    if (!up.chain.policy.empty() && up.chain.policy != now->policy)
        data["policy"] = {{"from", now->policy}, {"to", up.chain.policy}, {"applied", up.applies_policy}, {"loosened", up.loosened}};
    stream.emit(DataEvent{"subos_upgrade_plan", data.dump()});
    return up;
}

int make_upgrade_(const Upgrade& up, EventStream& stream, const UsageError& usageError) {
    const auto home = home_dir_();
    const auto& name = up.name;
    const auto dir = luban::subos::HomeView{home}.instance(name);
    const auto file = luban::subos::HomeView{home}.instance_file(name);
    auto instance = read_json_(file);
    if (const auto now = luban::subos::edition::read(instance); !now || now->ref != up.now.ref || configured_keys_(home, name) != up.configured) {
        error_(stream, std::format("'{}' was changed meanwhile; nothing of the upgrade was made", name), std::format("xlings subos upgrade {}", name));
        return 1;
    }
    // The templates' files under usr/ (the factory /etc and the rest an
    // edition ships): derived data, the edition's, so the new one's replace
    // them; the top's win. Nothing outside usr/ is touched -- home/ and the
    // machine's state are the user's. The manifest keys an edition owns
    // follow it; the scope's own keys (workspace, configured, subos_info) stay.
    std::error_code ec;
    for (const auto& [_, payload] : up.chain.templates | std::views::reverse) {
        for (fs::recursive_directory_iterator it(payload, ec), end; !ec && it != end; it.increment(ec)) {
            const auto rel = it->path().lexically_relative(payload);
            if (rel.empty() || *rel.begin() != "usr") continue;
            std::error_code sec;
            if (it->is_directory(sec) && !it->is_symlink(sec)) { fs::create_directories(dir / rel, sec); continue; }
            (void)mcpplibs::os::fs::copy_tree(it->path(), dir / rel);
        }
    }
    auto manifest = read_json_(dir / ".xlings.json");
    const auto next = read_json_(up.chain.templates.front().payload / ".xlings.json");
    for (const auto* k : {"subos_kind", "from", "packages", "abi", "boot", "policy", "min_client", "replaces"}) {
        if (next.contains(k)) manifest[k] = next[k];
        else manifest.erase(k);
    }
    // Whatever else the template declares (a `luban` object, a
    // distribution's own), as it writes it: xlings keeps what it does not
    // read. What is the instance's own is not the template's to replace.
    for (auto it = next.begin(); it != next.end(); ++it)
        if (it.key() != "workspace" && it.key() != "subos_info" && it.key() != "configured") manifest[it.key()] = it.value();
    if (auto w = write_json_(dir / ".xlings.json", manifest); !w) { error_(stream, w.error(), {}, ErrorCode::Internal); return 1; }

    if (const int rc = install_edition_(up, stream); rc != 0) return rc;
    if (up.applies_policy) {
        std::vector<std::string> words{"xlings", "subos", "config", name, "--sandbox", up.chain.policy};
        std::vector<char*> args;
        for (auto& w : words) args.push_back(w.data());
        args.push_back(nullptr);
        if (auto r = run_config_(static_cast<int>(words.size()), args.data(), stream, usageError); r != 0) return r;
    }
    // The record: what the edition brought now, as installed.
    luban::subos::edition::Record record{.ref = up.ref(), .chain = {}, .packages = {},
                                         .policy = up.applies_policy || up.now.policy.empty() ? up.chain.policy : up.now.policy,
                                         .brought = up.record.brought};
    // What it moved on from stays installed: the edition's, not the user's.
    for (const auto& s : up.plan.upgrade) {
        auto& before = (*record.brought)[s.key];
        if (!s.from.empty() && std::ranges::find(before, s.from) == before.end()) before.push_back(s.from);
    }
    for (const auto& [ref, _] : up.chain.templates | std::views::drop(1)) {
        record.chain.push_back(ref);
        record.chain_index.push_back(xim::index_repo_of(ref).value_or(""));
    }
    record.index = xim::index_repo_of(record.ref).value_or(up.now.index);
    const auto configured = configured_keys_(home, name);
    for (const auto& spec : up.chain.packages) {
        const auto k = luban::subos::edition::split(spec).first;
        const auto is_it = [&](const luban::subos::edition::Step& s) { return s.key == k; };
        // The user's version of a package they moved is theirs: the record
        // keeps what the edition last brought.
        if (std::ranges::any_of(up.plan.kept, is_it)) {
            record.packages[k] = up.now.packages.contains(k) ? up.now.packages.at(k) : std::string();
            continue;
        }
        std::string brought;
        for (const auto& steps : {std::cref(up.plan.upgrade), std::cref(up.plan.add)})
            if (const auto it = std::ranges::find_if(steps.get(), is_it); it != steps.get().end()) brought = luban::subos::edition::split(it->to).second;
        // One without a version is the newest there is now; one that did not move is the one it was.
        if (brought.empty() && up.now.packages.contains(k)) brought = up.now.packages.at(k);
        if (brought.empty())
            for (const auto& c : configured) {
                const auto [ck, cv] = luban::subos::edition::split(c);
                if (ck == k && (brought.empty() || version_order::compare(cv, brought) > 0)) brought = cv;
            }
        record.packages[k] = std::move(brought);
    }
    instance = read_json_(file);
    instance["edition"] = luban::subos::edition::to_json(record);
    if (auto w = write_json_(file, instance); !w) { error_(stream, w.error(), {}, ErrorCode::Internal); return 1; }
    return 0;
}

int run_upgrade_(int argc, char* argv[], EventStream& stream, const UsageError& usageError, bool yes) {
    std::string name, to;
    bool dry = false;
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--to" && i + 1 < argc) to = argv[++i];
        else if (a == "--dry-run") dry = true;
        else if (!a.empty() && a[0] != '-' && name.empty()) name = a;
        else { usageError("unknown option for `xlings subos upgrade`: " + a); return 1; }
    }
    if (name.empty()) { usageError("usage: xlings subos upgrade <name> [--to <version>|<ns:name[@version]>] [--dry-run] [-y]"); return 1; }
    if (!present_(name, stream)) return 1;
    if (!role_allows_(luban::subos::roles::Op::Packages, name, stream)) return 1;
    const auto planned = plan_upgrade_(name, to, dry, stream);
    if (!planned) return planned.error();
    if (planned->nothing() || dry) return 0;
    auto asked = confirm::ask(stream, "subos_upgrade", std::format("upgrade '{}'?", name), yes, "-y");
    if (asked.outcome == confirm::Outcome::Declined) return 0;
    if (asked.outcome == confirm::Outcome::NobodyToAsk) {
        stream.emit(ErrorEvent{.code = ErrorCode::InvalidInput,
            .message = std::format("upgrading '{}' needs confirmation; nothing changed", name),
            .recoverable = true, .hint = std::format("xlings subos upgrade {} -y", name)});
        return 2;
    }

    const auto home = home_dir_();
    const auto kind = subos_root::read_kind(home, name);
    if (!kind) { error_(stream, kind.error()); return 1; }
    if (*kind == luban::subos::roles::Kind::Rootfs) {
        // A system moves by one generation, made whole and then put in effect: what fails leaves it as it was.
        if (const int rc = upgrade_system_(*planned, stream, usageError); rc != 0) {
            log::info("'{}' is as it was. What was fetched stays: `xlings subos upgrade {}` goes on with it", name, name);
            return rc;
        }
    } else if (const int rc = make_upgrade_(*planned, stream, usageError); rc != 0) {
        log::info("'{}' is partly upgraded: `xlings subos upgrade {}` again finishes it", name, name);
        return rc;
    }
    luban::journal::append(luban::subos::HomeView{home}.logs_dir(name) / "events.ndjson", luban::journal::Event{
        .kind = luban::journal::Kind::Lifecycle,
        .fields = {{"event", "upgrade"}, {"instance", name}, {"from", planned->now.ref}, {"to", planned->ref()}}});
    log::info("'{}' is {}", name, planned->ref());
    return 0;
}

// ── diff ─────────────────────────────────────────────────────────────

int run_diff_(int argc, char* argv[], EventStream& stream, const UsageError& usageError) {
    if (argc < 5) { usageError("usage: xlings subos diff <a> <b>"); return 1; }
    const std::string a = argv[3], b = argv[4];
    auto wa = workspace_of_(a), wb = workspace_of_(b);
    if (!wa || !wb) { stream.emit(environment::absent(home_dir_(), !wa ? a : b)); return 1; }
    nlohmann::json rows = nlohmann::json::array();
    std::set<std::string> names;
    for (auto& [t, _] : wa->active) names.insert(t);
    for (auto& [t, _] : wb->active) names.insert(t);
    for (auto& t : names) {
        auto ia = wa->active.find(t), ib = wb->active.find(t);
        const std::string va = ia == wa->active.end() ? "" : ia->second;
        const std::string vb = ib == wb->active.end() ? "" : ib->second;
        if (va == vb) continue;
        const char* mark = va.empty() ? "+" : vb.empty() ? "-" : "~";
        rows.push_back({{"target", t}, {a, va}, {b, vb}});
        log::println("{} {:<24} {:<14} {}", mark, t, va.empty() ? "-" : va, vb.empty() ? "-" : vb);
    }
    stream.emit(DataEvent{"subos_diff", rows.dump()});
    if (rows.empty()) log::info("'{}' and '{}' have the same packages", a, b);
    return 0;
}

}  // namespace xlings::subos
