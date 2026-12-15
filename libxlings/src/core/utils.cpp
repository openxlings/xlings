module xlings.core.utils;

import std;
import luban.platform;

namespace xlings::utils {

namespace {

std::optional<std::string> env_lookup_(std::string_view name) {
    const std::string key(name);
    if (const char* value = std::getenv(key.c_str()); value != nullptr) return std::string(value);
    if (!luban::platform::on_windows()) return std::nullopt;
    for (const auto& [candidate, value] : luban::platform::environment()) {
        if (candidate.size() != name.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < candidate.size(); ++i) {
            const auto upper = [](char c) {
                return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            };
            if (upper(candidate[i]) != upper(name[i])) { same = false; break; }
        }
        if (same) return value;
    }
    return std::nullopt;
}

}  // namespace

[[nodiscard]] std::string get_env_or_default(std::string_view name, std::string_view defaultValue) {
    if (auto value = env_lookup_(name)) return *value;
    return std::string{defaultValue};
}

[[nodiscard]] bool env_is_set(const std::string& name) {
    return env_lookup_(name).has_value();
}

[[nodiscard]] std::optional<std::string> env_value(std::string_view name) {
    return env_lookup_(name);
}

[[nodiscard]] std::string native_path_string(const std::filesystem::path& path) {
    auto text = path.string();
    if (luban::platform::on_windows()) {
        for (char& c : text)
            if (c == '/') c = '\\';
    }
    return text;
}

[[nodiscard]] std::string strip_ansi(const std::string& str) {
    std::string cleaned;
    cleaned.reserve(str.size());

    for (std::size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '\x1b' && i + 1 < str.size() && str[i + 1] == '[') {
            i += 2;
            while (i < str.size() && str[i] != 'm') {
                ++i;
            }
        } else {
            cleaned.push_back(str[i]);
        }
    }

    return cleaned;
}

[[nodiscard]] std::string trim_string(const std::string& str) {
    auto cleaned = strip_ansi(str);

    auto start = std::ranges::find_if_not(cleaned,
        [](unsigned char ch) { return std::isspace(ch); });
    auto endIt = std::ranges::find_if_not(cleaned | std::views::reverse,
        [](unsigned char ch) { return std::isspace(ch); }).base();

    return std::string(start, endIt);
}

[[nodiscard]] std::vector<std::string> split_string(const std::string& str, char delimiter) {
    std::vector<std::string> result;
    auto view = str | std::views::split(delimiter);
    for (const auto& part : view) {
        result.push_back(std::string(part.begin(), part.end()));
    }
    return result;
}


std::string ask_input(const std::string& prompt, const std::string& defaultValue) {
    std::string displayDefault = defaultValue.empty() ? "(empty)" : defaultValue;
    std::print("{} [{}]: ", prompt, displayDefault);
    std::cout.flush();

    std::string input;
    if (!std::getline(std::cin, input)) return defaultValue;

    return input.empty() ? defaultValue : input;
}

void print_separator(const std::string& title) {
    std::println("\n=== {} ===", title);
}

}
