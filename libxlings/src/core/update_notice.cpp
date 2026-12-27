module xlings.core.update_notice;

import std;
import xlings.core.version_order;

namespace xlings::update_notice {

namespace {
std::mutex& mu_() { static std::mutex m; return m; }
std::optional<std::string>& slot_() { static std::optional<std::string> v; return v; }
std::vector<Advisory>& advised_() { static std::vector<Advisory> v; return v; }
}  // namespace

void offer(std::string version) {
    std::scoped_lock lock(mu_());
    slot_() = std::move(version);
}

std::optional<std::string> pending() {
    std::scoped_lock lock(mu_());
    return slot_();
}

void advise(std::vector<Advisory> advisories) {
    std::scoped_lock lock(mu_());
    for (auto& a : advisories)
        if (std::ranges::none_of(advised_(), [&](const Advisory& b) { return b.id == a.id; }))
            advised_().push_back(std::move(a));
}

std::vector<Advisory> advisories() {
    std::scoped_lock lock(mu_());
    return advised_();
}

void withdraw() {
    std::scoped_lock lock(mu_());
    slot_().reset();
    advised_().clear();
}

bool notice_due(std::string_view said, std::chrono::sys_days today, bool asked) {
    if (asked) return true;
    if (const auto at = said.find('@'); at != std::string_view::npos) said = said.substr(at + 1);
    if (said.size() != 10 || said[4] != '-' || said[7] != '-') return true;
    int y = 0;
    unsigned m = 0, d = 0;
    std::from_chars(said.data(), said.data() + 4, y);
    std::from_chars(said.data() + 5, said.data() + 7, m);
    std::from_chars(said.data() + 8, said.data() + 10, d);
    const std::chrono::year_month_day last{std::chrono::year(y), std::chrono::month(m), std::chrono::day(d)};
    return !last.ok() || today - std::chrono::sys_days(last) >= std::chrono::days(7);
}

bool in_range(std::string_view version, std::string_view range) {
    bool any = false;
    std::size_t i = 0;
    while (i < range.size()) {
        while (i < range.size() && (range[i] == ' ' || range[i] == ',')) ++i;
        std::size_t j = i;
        while (j < range.size() && range[j] != ' ' && range[j] != ',') ++j;
        auto word = range.substr(i, j - i);
        i = j;
        if (word.empty()) continue;
        any = true;
        std::string_view op = "=";
        for (std::string_view o : {">=", "<=", ">", "<", "="})
            if (word.starts_with(o)) { op = o; word.remove_prefix(o.size()); break; }
        const auto c = version_order::compare(version, word);
        const bool ok = op == ">=" ? c != std::strong_ordering::less
                      : op == "<=" ? c != std::strong_ordering::greater
                      : op == ">"  ? c == std::strong_ordering::greater
                      : op == "<"  ? c == std::strong_ordering::less
                                   : c == std::strong_ordering::equal;
        if (!ok) return false;
    }
    return any;
}

}  // namespace xlings::update_notice
