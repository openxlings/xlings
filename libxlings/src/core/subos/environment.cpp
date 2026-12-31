module xlings.core.subos.environment;

import std;
import nlohmann.json;
import luban.journal;
import luban.subos.boundary;
import luban.subos.home_view;
import luban.subos.instance;
import xlings.core.config;
import xlings.core.owner_commands;
import xlings.core.subos.root;
import luban.subos.roles;
import xlings.core.view.present;
import xlings.runtime;

namespace xlings::subos::environment {

namespace bd = luban::subos::boundary;

std::expected<bool, std::string> left_to_owner(const fs::path& home, std::string_view instance) {
    const luban::subos::HomeView view{home};
    auto stated = luban::subos::instance::read(view, instance, "xlings", "xlings self update").and_then(luban::subos::instance::entered_by);
    if (!stated) return std::unexpected(std::format("{}: {}", view.instance_file(instance).string(), stated.error()));
    return *stated == luban::subos::instance::Enters::Owner;
}

namespace {

// The names of the directories of `at`, in order; what cannot be read has none.
std::vector<std::string> names_in_(const fs::path& at) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(at, ec))
        if (std::error_code no; entry.is_directory(no)) names.push_back(entry.path().filename().string());
    std::ranges::sort(names);
    return names;
}

}  // namespace

std::vector<std::string> systems_kept(const fs::path& home) {
    std::set<std::string> names;
    const luban::subos::HomeView own{home};
    const auto has_an_entry = [&](const std::string& name) { std::error_code ec; return fs::is_directory(own.instance(name), ec); };
    for (const auto& domain : names_in_(home / "domains")) {
        const luban::subos::HomeView view{home / "domains" / domain / "private"};
        for (auto& name : names_in_(view.subos_root()))
            if (!has_an_entry(name) && subos_root::read_kind(view.home, name) == luban::subos::roles::Kind::Rootfs) names.insert(std::move(name));
    }
    return names | std::ranges::to<std::vector>();
}

std::optional<ErrorEvent> kept_by_owner(const fs::path& home, std::string_view name, std::string_view verb, std::string_view inside) {
    if (!std::ranges::contains(systems_kept(home), name)) return std::nullopt;
    const auto there = owner::command(verb, name, inside.empty() ? "" : std::format(" -- {}", inside));
    return ErrorEvent{.code = ErrorCode::NotFound, .message = std::format("'{}' is a system, and systems are {}'s: nothing was done", name, owner::program()),
                      .recoverable = true, .hint = there, .summary = std::format("{} is a system, which {} keeps", name, owner::program()),
                      .next = {{there, verb != "enter" ? "with " + std::string(owner::program()) : inside.empty() ? "go into it" : "the same, in it"}}};
}

ErrorEvent absent(const fs::path& home, std::string_view name, std::string_view inside) {
    if (auto kept = kept_by_owner(home, name, "enter", inside)) return *std::move(kept);
    std::string names;
    for (const auto& one : names_in_(luban::subos::HomeView{home}.subos_root()))
        if (one != "current") names += (names.empty() ? "" : ", ") + one;
    ErrorEvent missing{.code = ErrorCode::NotFound, .message = std::format("subos '{}' not found", name), .recoverable = true,
                       .hint = names.empty() ? std::format("create it first: xlings subos new {}", name) : "there are: " + names,
                       .summary = std::format("no SubOS is named {}", name), .next = {{std::format("xlings subos new {}", name), "create it"}}};
    if (!names.empty()) missing.facts.emplace_back("SubOSes", names);
    return missing;
}

std::string said(const Held& held) {
    std::string what;
    for (std::size_t i = 0; i < held.by_kernel.size(); ++i)
        what += (i == 0 ? "" : i + 1 == held.by_kernel.size() ? " and " : ", ") + held.by_kernel[i];
    switch (held.boundary) {
    case bd::Boundary::Separate: return "separate, a kernel of its own";
    case bd::Boundary::Kernel:   return "kernel, which holds its " + what;
    default:                     return what.empty() ? "agreed: nothing stops a program from leaving it" : "agreed: the kernel holds its " + what + " alone";
    }
}

namespace {

// A held environment as `bd::to_json` wrote it, read back for the words of it.
Held read_(const nlohmann::json& held) {
    Held out;
    const auto word = held.value("boundary", "");
    out.boundary = word == "kernel" ? bd::Boundary::Kernel : word == "separate" ? bd::Boundary::Separate : bd::Boundary::Agreed;
    out.by_kernel = held.value("held", std::vector<std::string>{});
    return out;
}

// A remedy a person types as it stands; the others are advice (`install passt (e.g. ...)`).
bool is_command_(std::string_view fix) {
    return fix.starts_with("xlings ") || fix.starts_with(std::string(owner::program()) + " ");
}

}  // namespace

nlohmann::json rows(const nlohmann::json& held) {
    auto out = nlohmann::json::array({{{"label", "boundary"}, {"value", said(read_(held))}, {"highlight", true}}});
    for (const auto& u : held.value("otherwise", nlohmann::json::array()))
        out.push_back(lacking(u.value("dimension", ""), u));
    return out;
}

nlohmann::json lacking(std::string_view label, const nlohmann::json& unmet) {
    nlohmann::json row{{"label", label}, {"value", unmet.value("reason", "")}, {"alert", true}};
    if (const auto fix = unmet.value("fix", ""); !fix.empty() && !is_command_(fix)) row["remark"] = fix;
    return row;
}

nlohmann::json remedies(const nlohmann::json& otherwise) {
    auto out = nlohmann::json::array();
    std::set<std::string> said;
    for (const auto& u : otherwise)
        if (const auto fix = u.value("fix", ""); is_command_(fix) && said.insert(fix).second)
            out.push_back({{"command", fix}, {"why", u.value("dimension", "")}});
    return out;
}

nlohmann::json parts(const nlohmann::json& gates) {
    static const std::map<std::string, std::string, std::less<>> kParts{
        {"FsGate", "files"}, {"ProcessScope", "programs"}, {"NetGate", "network"}, {"DeviceGate", "devices"}, {"IdentityShim", "identity"},
        {"ExecTracer", "observed commands"}, {"SessionHost", "sessions"}, {"RootfsRuntime", "a system's root"}};
    nlohmann::json table{{"headers", {"PART", "HELD", "BY"}}, {"rows", nlohmann::json::array()}};
    for (const auto& gate : gates) {
        const auto name = gate.value("gate", ""), enforced = gate.value("enforced", ""), route = gate.value("route", "");
        const auto known = kParts.find(name);
        const bool supported = gate.value("supported", false);
        auto by = gate.value("reason", "");
        if (!supported && !route.empty()) by += (by.empty() ? "" : "; ") + route;
        table["rows"].push_back({known == kParts.end() ? name : known->second, !supported ? "no" : enforced == "kernel" ? "kernel" : "agreed", by});
    }
    return table;
}

void record(const Start& start) {
    auto fields = bd::to_json(start.held);
    fields["instance"] = start.instance;
    fields["start"] = start.kind;
    fields["entered_by"] = "xlings";
    fields["backend"] = start.backend;
    if (!start.subject.empty()) fields["subject"] = start.subject;
    if (!start.asked.empty()) fields["asked"] = start.asked;
    if (!start.shell.empty()) fields["shell"] = start.shell;
    if (const int content = view::present::current(luban::subos::HomeView{Config::paths().homeDir}.instance(start.instance)); content > 0)
        fields["content"] = content;
    luban::journal::ops::event("environment", std::move(fields));
}

}  // namespace xlings::subos::environment
