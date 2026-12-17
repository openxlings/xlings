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
