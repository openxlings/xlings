// The platform a release is for, in what xlings records and resolves (xpkg §4.10; design 2027-01-01).
//
// A release is a package, a platform and a version. The platform of the machine's own system is the one every record had
// before there was another, and is written nowhere: its releases are `23.1.3`. A release of another platform says it
// after the version, where a version has what is no part of its order (semver's build metadata): `23.1.3+openkal`. That
// one word is its version in a record, in a selection and in a coordinate, and the directory of its payload, so that
// what reads versions and directories reads it as it is, in a client of any age; what a person writes is the version and
// the platform (`--platform openkal`, `{ version = "23.1", platform = "openkal" }`).
export module xlings.core.platforms;

import std;
import mcpplibs.xpkg;
import mcpplibs.xpkg.platform;
import xlings.core.system;

export namespace xlings::platforms {

// The platform of the machine's own system (of the home's, where it is for another machine).
[[nodiscard]] std::string own();

// Whether a name is of a platform that is not the machine's own; empty is the own.
[[nodiscard]] bool foreign(std::string_view platform);

// A platform by the name a recipe's table has: `host` and nothing are the machine's own.
[[nodiscard]] std::string named(std::string_view platform);

// What a version says: `23.1.3+openkal` is openkal's, `23.1+linux` a request of linux alone, `23.1.3` names none. What
// follows the last `+` and is no platform is the version's own (`25.0.4+7`).
struct Version {
    std::string platform;   // as a recipe's table has it; empty where none is named
    std::string version;    // or a constraint; empty where a platform alone is asked for (`+openkal`)
    bool operator==(const Version&) const = default;
};
[[nodiscard]] Version split(std::string_view text);
// The two parts as they are written: the word may be `host`.
[[nodiscard]] std::string_view bare(std::string_view text);
[[nodiscard]] std::string_view word(std::string_view text);
[[nodiscard]] std::string with(std::string_view version, std::string_view word);   // the version alone for no word

// A target for a command with `--platform`: `xim:llvm@23` of openkal is `xim:llvm@23+openkal`.
[[nodiscard]] std::string stated(const std::string& target, std::string_view platform);

// The same target without a platform.
[[nodiscard]] std::string unstated(const std::string& target);

// The versions of one program as a list shows them: where one of them is of another platform, each says its own.
[[nodiscard]] std::vector<std::string> told_apart(std::vector<std::string> keys);

// A release's version in a record: without the platform where it is the machine's own, or none.
[[nodiscard]] std::string key(std::string_view platform, std::string_view version);

// A version as a record has it, for a request that is to mean that release and no other platform's: the machine's own
// platform is named too (`23.1.3+linux`).
[[nodiscard]] std::string exact(std::string_view key);

// A text as a person reads and writes it, with the platform beside the version: `xim:jq@1.9.0+openkal` is
// `xim:jq@1.9.0 · openkal`, and `jq@1.9.0 --platform openkal` in a command of xlings. Every line, screen and diagnostic
// is said this way where it is shown, so that the word of a record is in records alone. A path stays as it is.
[[nodiscard]] std::string said(std::string_view text);

// What a table of constraints by platform (`{ linux = "1", openkal = "2", default = "1" }`) says where packages are taken
// from `order`: the constraint of the first platform it has, stated as that one's where it is not the machine's own; else
// its `default`. No order is the one nobody stated.
[[nodiscard]] std::optional<std::string> constraint(const std::function<std::optional<std::string>(std::string_view key)>& of,
                                                    std::span<const std::string> order = {});

// The platforms packages are taken from on one machine, as the rows of a lock name them (`linux-x86_64`, then
// `openkal-x86_64`): what a lock keeps for an image holds on every system of that processor.
class Here {
public:
    Here() = default;
    // A machine by its name, where nothing else is stated: its own platform, then images.
    template <typename Machine> requires std::convertible_to<Machine, std::string_view>
    Here(const Machine& machine) : Here(std::string_view(machine), std::span<const std::string>{}) {}
    Here(std::string_view machine, std::span<const std::string> order);

    [[nodiscard]] const std::string& machine() const { return machine_; }
    [[nodiscard]] std::span<const std::string> rows() const { return rows_; }   // the first one first
    [[nodiscard]] bool has(std::string_view row) const { return std::ranges::contains(rows_, row); }
    // The row of a platform's releases, and the version one of its rows holds, as a record has it.
    [[nodiscard]] std::string row_of(std::string_view platform) const;
    [[nodiscard]] std::string key(std::string_view row, std::string_view version) const;
    [[nodiscard]] std::vector<std::string> platforms() const;

private:
    std::string              machine_;
    std::vector<std::string> rows_;
};

}  // namespace xlings::platforms

module :private;

namespace xlings::platforms {

namespace xp = mcpplibs::xpkg::platform;

namespace {
std::string_view system_of(std::string_view row) { return row.substr(0, row.find('-')); }
}  // namespace

std::string own() { return current_system().os; }

bool foreign(std::string_view platform) { return !platform.empty() && platform != xp::kHost && platform != own(); }

std::string named(std::string_view platform) { return foreign(platform) ? std::string(platform) : own(); }

std::string_view word(std::string_view text) {
    const auto at = text.rfind('+');
    if (at == text.npos) return {};
    const auto last = text.substr(at + 1);
    return last == xp::kHost || xp::known(last) ? last : std::string_view{};
}

std::string_view bare(std::string_view text) {
    const auto last = word(text);
    return last.empty() ? text : text.substr(0, text.size() - last.size() - 1);
}

Version split(std::string_view text) {
    const auto last = word(text);
    return {last.empty() ? std::string{} : named(last), std::string(bare(text))};
}

std::string with(std::string_view version, std::string_view word) {
    return word.empty() ? std::string(version) : std::format("{}+{}", version, word);
}

std::string stated(const std::string& target, std::string_view platform) {
    const auto at = target.find('@');
    return std::format("{}@{}", target.substr(0, at), with(at == target.npos ? std::string_view{} : bare(std::string_view(target).substr(at + 1)), platform));
}

std::string unstated(const std::string& target) {
    const auto at = target.find('@');
    if (at == target.npos) return target;
    const auto version = bare(std::string_view(target).substr(at + 1));
    return version.empty() ? target.substr(0, at) : std::format("{}@{}", target.substr(0, at), version);
}

std::vector<std::string> told_apart(std::vector<std::string> keys) {
    if (std::ranges::any_of(keys, [](const std::string& key) { return !word(key).empty(); }))
        for (auto& key : keys) key = exact(key);
    return keys;
}

std::string key(std::string_view platform, std::string_view version) {
    return foreign(platform) ? with(version, platform) : std::string(version);
}

std::string exact(std::string_view key) {
    const auto of = split(key);
    return with(of.version, named(of.platform));
}

namespace {
// The platform whose name stands at `at` and ends there, as one word.
std::string_view platform_at_(std::string_view text, std::size_t at) {
    const auto goes_on = [&](std::size_t end) {
        const auto part = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '/' || c == '\\'; };
        return end < text.size() && (part(text[end]) || (text[end] == '.' && end + 1 < text.size() && part(text[end + 1])));
    };
    for (const auto name : xp::names())
        if (text.substr(at).starts_with(name) && !goes_on(at + name.size())) return text.substr(at, name.size());
    const std::string_view host = xp::kHost;
    return text.substr(at).starts_with(host) && !goes_on(at + host.size()) ? text.substr(at, host.size()) : std::string_view{};
}

// Whether what follows `line` is an argument of a command of xlings that stands in it: `to switch: xlings use jq `.
bool in_a_command_(std::string_view line) {
    constexpr std::string_view program = "xlings ";
    const auto at = line.rfind(program);
    if (at == line.npos) return false;
    const auto words = line.substr(at + program.size());
    return !words.empty() && std::isalpha(static_cast<unsigned char>(words.front())) && words.contains(' ')
        && words.find_first_of("`'\";(") == words.npos && !words.contains(": ");
}
}  // namespace

std::string said(std::string_view text) {
    std::string out;
    std::size_t from = 0;
    for (auto plus = text.find('+'); plus != text.npos; plus = text.find('+', plus + 1)) {
        const auto platform = platform_at_(text, plus + 1);
        if (platform.empty()) continue;
        const auto before = text.substr(0, plus).find_last_of(" \t\n\"'`,;()[]{}");
        const auto begin = before == text.npos ? 0 : before + 1;
        const auto token = text.substr(begin, plus - begin);
        if (token.find_first_of("/\\") != token.npos) continue;
        const auto line = text.substr(0, begin).rfind('\n');
        const auto start = line == text.npos ? 0 : line + 1;
        out += text.substr(from, plus - from);
        if (token.ends_with('@')) out.pop_back();
        if (in_a_command_(text.substr(start, begin - start))) out += std::format("{}--platform {}", token.empty() ? "" : " ", platform);
        else out += token.empty() ? std::string(platform) : std::format(" · {}", platform);
        from = plus + 1 + platform.size();
    }
    out += text.substr(from);
    return out;
}

std::optional<std::string> constraint(const std::function<std::optional<std::string>(std::string_view)>& of,
                                      std::span<const std::string> order) {
    const std::vector<std::string> otherwise{own(), std::string(xp::kOpenkal)};
    for (const auto& platform : order.empty() ? std::span<const std::string>(otherwise) : order)
        if (const auto text = of(platform)) return key(platform, *text);
    return of("default");
}

Here::Here(std::string_view machine, std::span<const std::string> order) : machine_(machine) {
    for (const auto& platform : order)
        if (auto row = row_of(platform); !has(row)) rows_.push_back(std::move(row));
    if (rows_.empty()) rows_ = {machine_};
    if (order.empty() && system_of(machine_) != xp::kOpenkal) rows_.push_back(row_of(xp::kOpenkal));
}

std::string Here::row_of(std::string_view platform) const {
    const auto system = system_of(machine_);
    if (platform.empty() || platform == xp::kHost || platform == system) return machine_;
    return std::format("{}-{}", platform, mcpplibs::xpkg::normalize_arch(machine_.substr(std::min(machine_.size(), system.size() + 1))));
}

std::string Here::key(std::string_view row, std::string_view version) const {
    return row == machine_ ? std::string(version) : with(version, system_of(row));
}

std::vector<std::string> Here::platforms() const {
    return rows_ | std::views::transform([](const std::string& row) { return std::string(system_of(row)); }) | std::ranges::to<std::vector>();
}

}  // namespace xlings::platforms
