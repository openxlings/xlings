module xlings.core.xvm.runner;

import std;
import xlings.core.xvm.types;
import xlings.core.xvm.db;
import xlings.core.xvm.owner;
import xlings.core.semver;
import xlings.core.system;
import luban.platform.target;
import mcpplibs.xpkg.format;

namespace xlings::xvm::runner {

namespace {

// The built-in rows of the format table: a format, and the package that runs it.
constexpr std::array<std::pair<std::string_view, std::string_view>, 1> kBuiltIn{{
    {"ok", "xim:okrun"},
}};

std::string bare_package_(std::string_view package) {
    const auto colon = package.find(':');
    return std::string(colon == std::string_view::npos ? package : package.substr(colon + 1));
}

// Whether a package named as written (`okrun`, `xim:okrun`) is the canonical one.
bool names_(std::string_view written, std::string_view canonical) {
    if (written == canonical) return true;
    return written.find(':') == std::string_view::npos && bare_package_(canonical) == written;
}

// An installed runner of a format: a registration whose package declares `runs` for it.
struct Installed {
    std::string package;
    std::string target;
    std::string versionKey;
    std::string version;
    const RunsCommand* command;
};

std::string package_of_(const VData& data) {
    if (data.bindingGroup && !data.bindingGroup->provider.empty()) return data.bindingGroup->provider;
    if (auto coordinate = coordinate_from_payload_path(data.path))
        return coordinate->ns.empty() ? coordinate->package : coordinate->ns + ":" + coordinate->package;
    return {};
}

std::vector<Installed> installed_(const VersionDB& db, std::string_view format) {
    std::vector<Installed> out;
    for (const auto& [target, info] : db)
        for (const auto& [key, data] : info.versions) {
            const auto it = data.runs.find(std::string(format));
            if (it == data.runs.end() || data.path.empty()) continue;
            out.push_back({package_of_(data), target, key, strip_namespace(key), &it->second});
        }
    return out;
}

bool meets_(const Installed& runner, const Condition& c) {
    if (!c.package.empty() && !names_(c.package, runner.package)) return false;
    if (!c.exact.empty()) return runner.version == c.exact;
    if (c.range.empty()) return true;
    const auto range = semver::parse_range(c.range);
    const auto version = semver::parse(runner.version);
    return range && version && semver::satisfies(*version, *range);
}

Choice choose_(const Installed& runner, std::string why) {
    return Choice{runner.package, runner.target, runner.versionKey, runner.version, *runner.command, std::move(why)};
}

std::string said_(const Installed& runner) { return runner.package + "@" + runner.version; }

}  // namespace

std::string host_format() {
    const auto& host = luban::platform::host();
    const std::string system = host.os == "macosx" ? "macos" : host.os;
    const std::string arch = host.arch == "arm64" ? "aarch64" : host.arch;
    return system + "-" + arch;
}

bool native(std::string_view format, const std::map<std::string, std::string>& configured) {
    namespace xf = mcpplibs::xpkg::format;
    if (format.empty() || format == xf::kNative) return true;
    const auto name = xf::canonical(format);
    if (std::ranges::contains(formats_started_here(), name)) return true;
    return std::ranges::any_of(configured, [&](const auto& row) { return row.second == xf::kNative && xf::canonical(row.first) == name; });
}

// One grammar for a package and its constraint, the one `deps` uses (spec §4.8): `name`,
// `name@<constraint>` -- an exact version (three parts or more), a prefix, `^`, `~`, comparisons
// joined by a space -- and, as before the `@` was required, `name<op><version>`.
std::optional<Condition> parse_condition(std::string_view runner) {
    while (!runner.empty() && runner.front() == ' ') runner.remove_prefix(1);
    while (!runner.empty() && runner.back() == ' ') runner.remove_suffix(1);
    Condition c{.text = std::string(runner)};
    if (runner.empty()) return c;
    if (const auto at = runner.find('@'); at != std::string_view::npos) {
        c.package = std::string(runner.substr(0, at));
        const auto constraint = runner.substr(at + 1);
        if (c.package.empty() || constraint.empty() || c.package.find_first_of(" \t") != std::string::npos) return std::nullopt;
        const auto version = semver::parse(constraint);
        const bool plain = constraint.find_first_of("<>=^~* ") == std::string_view::npos;
        if (plain && version && version->components >= 3) {
            c.exact = std::string(constraint);
        } else {
            c.range = std::string(constraint);
            if (!semver::parse_range(c.range)) return std::nullopt;
        }
        return c;
    }
    const auto op = runner.find_first_of("<>=^~");
    c.package = std::string(runner.substr(0, op));
    if (op != std::string_view::npos) {
        c.range = std::string(runner.substr(op));
        if (!semver::parse_range(c.range)) return std::nullopt;
    }
    if (c.package.empty() || c.package.find_first_of(" \t") != std::string::npos) return std::nullopt;
    return c;
}

std::expected<std::optional<Choice>, Refusal> resolve(const VersionDB& db, const Workspace& active,
                                                     const std::map<std::string, std::string>& configured,
                                                     std::string_view format, std::string_view condition) {
    if (native(format, configured)) return std::optional<Choice>{};
    const auto parsed = parse_condition(condition);
    if (!parsed)
        return std::unexpected(Refusal{std::format("its runner '{}' is not a package and a version condition", condition), {}});
    const auto& want = *parsed;
    const auto runners = installed_(db, format);

    // A program that names an exact version gets it, whatever the scope says.
    if (!want.exact.empty()) {
        for (const auto& r : runners)
            if (meets_(r, want)) return std::optional<Choice>{choose_(r, "the program names it")};
        return std::unexpected(Refusal{std::format("it runs with {}, which is not installed", want.text),
                                       std::format("xlings install {}", want.text)});
    }

    // The candidate: the scope's configuration, else the built-in row, else the active declared runner.
    std::optional<Installed> candidate;
    std::string why;
    std::string named;   // the package a configuration or a built-in row names
    if (const auto it = configured.find(std::string(format)); it != configured.end()) {
        const auto chosen = parse_condition(it->second);
        if (!chosen || chosen->package.empty())
            return std::unexpected(Refusal{std::format("the scope's runner for {} ('{}') is not a package and a version",
                                                       format, it->second), {}});
        named = chosen->text;
        for (const auto& r : runners)
            if (meets_(r, *chosen) && (!candidate || semver::compare(r.version, candidate->version) > 0)) candidate = r;
        why = "the scope's configuration";
        if (!candidate)
            return std::unexpected(Refusal{std::format("the scope runs {} with {}, which is not installed", format, named),
                                           std::format("xlings install {}", named)});
    } else {
        const auto row = std::ranges::find(kBuiltIn, format, &std::pair<std::string_view, std::string_view>::first);
        const auto activeOf = [&](const Installed& r) {
            const auto a = active.find(r.target);
            return a != active.end() && (a->second == r.versionKey || strip_namespace(a->second) == r.version);
        };
        if (row != kBuiltIn.end()) named = std::string(row->second);
        for (const auto& r : runners) {
            if (row != kBuiltIn.end() && !names_(row->second, r.package)) continue;
            if (activeOf(r)) { candidate = r; break; }
        }
        // The built-in row's package, installed and not active anywhere here: its highest version.
        if (!candidate && row != kBuiltIn.end())
            for (const auto& r : runners)
                if (names_(row->second, r.package) && (!candidate || semver::compare(r.version, candidate->version) > 0))
                    candidate = r;
        why = row != kBuiltIn.end() ? "the built-in row" : "the active runner";
    }
    if (candidate && meets_(*candidate, Condition{.range = want.range})) {
        if (want.package.empty() || names_(want.package, candidate->package))
            return std::optional<Choice>{choose_(*candidate, why)};
    }

    // The condition decides: the highest installed version that meets it.
    if (!want.package.empty() || !want.range.empty()) {
        std::optional<Installed> best;
        for (const auto& r : runners)
            if (meets_(r, want) && (!best || semver::compare(r.version, best->version) > 0)) best = r;
        if (best) return std::optional<Choice>{choose_(*best, std::format("the highest installed that meets {}", want.text))};
        const auto install = want.package.empty() ? named : want.text;
        return std::unexpected(Refusal{
            candidate ? std::format("it needs {}, and {} is {}", want.text, format, said_(*candidate))
                      : std::format("it needs {}, which is not installed", want.text),
            install.empty() ? std::string() : std::format("xlings install {}", install)});
    }
    if (!named.empty())
        return std::unexpected(Refusal{std::format("{} runs with {}, which is not installed here", format, named),
                                       std::format("xlings install {}", named)});
    return std::unexpected(Refusal{std::format("no installed package runs {}", format), {}});
}

bool entry_okrun_meets(std::string_view condition, std::string_view version) {
    const auto parsed = parse_condition(std::string(condition));
    if (!parsed) return false;
    const auto& c = *parsed;
    if (!c.package.empty() && bare_package_(c.package) != "okrun") return false;
    if (!c.exact.empty()) return c.exact == version;
    if (c.range.empty()) return true;
    const auto v = semver::parse(std::string(version));
    const auto r = semver::parse_range(c.range);
    return v && r && semver::satisfies(*v, *r);
}

bool entry_runs_ok(const std::map<std::string, std::string>& configured, std::string_view condition,
                   std::string_view version) {
    const auto it = configured.find("ok");
    if (it != configured.end() && !entry_okrun_meets(it->second, version)) return false;
    return entry_okrun_meets(condition, version);
}

RunsCommand entry_okrun_command() {
    return RunsCommand{"okrun", {"${program}", "--argv0=${argv0}", "--", "${file}"}};
}

VersionDB without(const VersionDB& db, std::string_view package, std::string_view version) {
    VersionDB out = db;
    for (auto& [target, info] : out)
        std::erase_if(info.versions, [&](const auto& entry) {
            return !entry.second.runs.empty() && strip_namespace(entry.first) == version
                && names_(package, package_of_(entry.second));
        });
    return out;
}

std::vector<std::string> command_line(const RunsCommand& command, std::string_view program,
                                      std::string_view file, std::string_view argv0) {
    std::vector<std::string> out;
    for (auto word : command.command) {
        for (auto [key, value] : {std::pair<std::string_view, std::string_view>{"${program}", program},
                                  {"${file}", file}, {"${argv0}", argv0}}) {
            for (auto at = word.find(key); at != std::string::npos; at = word.find(key, at + value.size()))
                word.replace(at, key.size(), value);
        }
        out.push_back(std::move(word));
    }
    return out;
}

}  // namespace xlings::xvm::runner
