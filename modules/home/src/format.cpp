module xlings.home.format;

import std;
import nlohmann.json;
import luban.platform;
import luban.sha.sha256;

namespace xlings::home::format {

namespace {

std::vector<long> parts_(std::string_view v) {
    std::vector<long> out;
    if (!v.empty() && (v.front() == 'v' || v.front() == 'V')) v.remove_prefix(1);
    while (!v.empty()) {
        const auto dot = v.find('.');
        const auto part = v.substr(0, dot);
        long n = 0;
        std::from_chars(part.data(), part.data() + part.size(), n);
        out.push_back(n);
        if (dot == std::string_view::npos) break;
        v.remove_prefix(dot + 1);
    }
    return out;
}

}  // namespace

std::span<const Epoch> epochs() {
    static const std::array<Epoch, 2> value{{
        {1, "0.4.20", "packages, versions and SubOS workspaces"},
        {2, "2026.10.9.1", "SubOS policies, sessions, roots and Luban environments"},
    }};
    return value;
}

int compare_versions(std::string_view a, std::string_view b) {
    const auto x = parts_(a), y = parts_(b);
    for (std::size_t i = 0; i < std::max(x.size(), y.size()); ++i) {
        const long p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

ClientFormat client_format(std::string_view version) {
    // The layout gate arrived with layout 2.
    if (compare_versions(version, "2026.10.9.1") < 0) return {.gates = false, .knows = 1};
    int knows = 1;
    for (const auto& e : epochs())
        if (compare_versions(version, e.since) >= 0) knows = std::max(knows, e.layout);
    return {.gates = true, .knows = knows};
}

std::optional<SwitchNote> switch_note(int layout, std::string_view version) {
    const auto client = client_format(version);
    if (client.knows >= layout) return std::nullopt;
    std::string unseen;
    for (const auto& e : epochs())
        if (e.layout > client.knows && e.layout <= layout) {
            if (!unseen.empty()) unseen += "; ";
            unseen += e.brings;
        }
    SwitchNote note;
    note.read_only = client.gates;
    note.text = client.gates
        ? std::format("this home is layout {}; xlings {} knows layout {} and only reads it -- "
                      "nothing it does is saved, and it does not see: {}", layout, version, client.knows, unseen)
        : std::format("this home is layout {}; xlings {} knows layout {}: it does not see {} "
                      "(they stay as they are for a newer client)", layout, version, client.knows, unseen);
    return note;
}

namespace {

std::string utc_stamp_() {
    return std::format("{:%Y%m%dT%H%M%SZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

std::optional<std::string> read_bytes_(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// Everything a step declares, as it is now: put back exactly (a file that was absent is removed).
using Snapshot = std::vector<std::pair<fs::path, std::optional<std::string>>>;

Snapshot snapshot_(const std::vector<fs::path>& files) {
    Snapshot out;
    for (const auto& f : files) out.emplace_back(f, read_bytes_(f));
    return out;
}

void restore_(const Snapshot& snap) {
    for (const auto& [file, bytes] : snap) {
        std::error_code ec;
        if (!bytes) { fs::remove(file, ec); continue; }
        try { luban::platform::write_file_atomic(file.string(), *bytes); } catch (...) {}
    }
}

std::int64_t now_seconds_() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// When a kept upgrade was made, from its manifest (0: unreadable, oldest).
std::int64_t made_at_(const fs::path& dir) {
    const auto bytes = read_bytes_(dir / "manifest.json");
    if (!bytes) return 0;
    const auto j = nlohmann::json::parse(*bytes, nullptr, false);
    return j.is_object() && j.contains("at") && j["at"].is_number_integer() ? j["at"].get<std::int64_t>() : 0;
}

void prune_(const fs::path& home) {
    const auto now = now_seconds_();
    const auto all = backups(home);
    for (std::size_t i = 3; i < all.size(); ++i) {
        if (now - made_at_(all[i]) < std::int64_t{30} * 24 * 3600) continue;
        std::error_code ec;
        fs::remove_all(all[i], ec);
    }
}

fs::path keep_(const fs::path& home, const std::vector<fs::path>& files, const RunOptions& options) {
    const auto name = std::format("{}-to-{}-{}", options.from.empty() ? "unknown" : options.from,
                                  options.to.empty() ? "unknown" : options.to, utc_stamp_());
    const auto dir = backup_root(home) / name;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return {};
    auto manifest = nlohmann::json{{"from", options.from}, {"to", options.to}, {"at", now_seconds_()},
                                   {"files", nlohmann::json::array()}};
    for (const auto& f : files) {
        const auto rel = f.lexically_relative(home);
        if (rel.empty() || rel.begin()->string() == "..") continue;
        const auto bytes = read_bytes_(f);
        if (!bytes) continue;
        fs::create_directories((dir / rel).parent_path(), ec);
        try { luban::platform::write_file_atomic((dir / rel).string(), *bytes); } catch (...) { return {}; }
        manifest["files"].push_back({{"path", rel.generic_string()}, {"size", bytes->size()},
                                     {"sha256", luban::sha256::hex(*bytes)}});
    }
    try { luban::platform::write_file_atomic((dir / "manifest.json").string(), manifest.dump(2) + "\n"); }
    catch (...) { return {}; }
    prune_(home);
    return dir;
}

}  // namespace

fs::path backup_root(const fs::path& home) { return home / "state" / "upgrade-backups"; }

std::vector<fs::path> backups(const fs::path& home) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(backup_root(home), ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec) && fs::exists(it->path() / "manifest.json", ec)) out.push_back(it->path());
    std::ranges::sort(out, [](const fs::path& a, const fs::path& b) {
        const auto x = made_at_(a), y = made_at_(b);
        return x != y ? x > y : a.filename() > b.filename();
    });
    return out;
}

Report run(const fs::path& home, std::span<const Step> steps, const RunOptions& options) {
    Report report;
    // Each step is asked whether it is needed when its turn comes: an earlier step can make a later
    // one needed. The backup is taken once, before the first step that is needed, of what every
    // step declares (an environment file is small; what a step does not touch is kept unchanged).
    // A step that cannot say whether it is needed failed, and runs nothing.
    const auto needed = [&](const Step& step) {
        if (!step.needed) return true;
        try {
            return step.needed(home);
        } catch (const std::exception& e) {
            report.failed.emplace_back(std::string(step.name), e.what());
        } catch (...) {
            report.failed.emplace_back(std::string(step.name), "failed");
        }
        return false;
    };
    const auto writes_of = [&](const Step& step) {
        try { return step.writes ? step.writes(home) : std::vector<fs::path>{}; } catch (...) { return std::vector<fs::path>{}; }
    };
    bool kept = false;
    for (const auto& step : steps) {
        if (!needed(step)) continue;
        if (!kept) {
            kept = true;
            std::vector<fs::path> files;
            for (const auto& s : steps)
                for (auto& f : writes_of(s))
                    if (std::ranges::find(files, f) == files.end()) files.push_back(std::move(f));
            if (!files.empty()) report.backup = keep_(home, files, options);
        }
        const auto snap = snapshot_(writes_of(step));
        try {
            auto done = step.apply(home);
            if (done) {
                report.done.emplace_back(std::string(step.name), *done);
                continue;
            }
            report.failed.emplace_back(std::string(step.name), done.error());
        } catch (const std::exception& e) {
            report.failed.emplace_back(std::string(step.name), e.what());
        } catch (...) {
            report.failed.emplace_back(std::string(step.name), "failed");
        }
        restore_(snap);
    }
    return report;
}

bool told(Problem p) { return p == Problem::Reinstallable || p == Problem::Decision; }

std::string_view to_string(Problem p) {
    switch (p) {
    case Problem::Format: return "format";
    case Problem::Derived: return "derived";
    case Problem::Dangling: return "dangling";
    case Problem::Reinstallable: return "reinstallable";
    case Problem::Recipe: return "recipe";
    case Problem::Decision: return "decision";
    }
    return "format";
}

}  // namespace xlings::home::format
