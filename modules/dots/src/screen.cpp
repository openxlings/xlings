module xlings.dots;

import std;

namespace xlings::dots {

namespace {

constexpr std::array<std::string_view, 4> kNames{"chomp", "snake", "stack", "ions"};
constexpr std::array<std::string_view, 3> kGames{"snake", "stack", "runner"};

// The bit of the dot at (column in the character, row in the line).
constexpr std::uint8_t kBit[2][4] = {{0x01, 0x02, 0x04, 0x40}, {0x08, 0x10, 0x20, 0x80}};

int rank_(Colour c) { return c == Colour::None ? -1 : c == Colour::Grey || c == Colour::Dark ? 0 : 1; }

void append_(std::string& out, std::uint8_t bits) {
    const char32_t code = 0x2800 + bits;
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
}

}  // namespace

std::string sixteen(Colour c) {
    switch (c) {
        case Colour::Dark:        return "\x1b[2;90m";
        case Colour::Grey:        return "\x1b[90m";
        case Colour::Default:     return "\x1b[39m";
        case Colour::White:       return "\x1b[97m";
        case Colour::Cyan:        return "\x1b[36m";
        case Colour::BrightCyan:  return "\x1b[96m";
        case Colour::Magenta:     return "\x1b[95m";
        case Colour::Blue:        return "\x1b[94m";
        case Colour::Yellow:      return "\x1b[93m";
        case Colour::Failed:
        case Colour::Red:         return "\x1b[91m";
        case Colour::Green:       return "\x1b[32m";
        case Colour::BrightGreen: return "\x1b[92m";
        case Colour::None:        break;
    }
    return "\x1b[90m";
}

void Screen::set(double x, double y, Colour c) {
    const auto column = static_cast<int>(std::lround(x)), row = static_cast<int>(std::lround(y));
    if (column < 0 || column >= size_.width || row < 0 || row >= size_.height) return;
    dots_[static_cast<std::size_t>(row * size_.width + column)] = c;
}

std::vector<std::string> Screen::lines(const Paint& paint) const {
    std::vector<std::string> out;
    for (int top = 0; top < size_.height; top += 4) {
        std::string line;
        Colour open = Colour::None;
        for (int left = 0; left < size_.width; left += 2) {
            std::uint8_t bits = 0;
            Colour c = Colour::None;
            for (int dot = 0; dot < 8; ++dot) {
                const Colour d = at(left + dot / 4, top + dot % 4);
                if (d == Colour::None) continue;
                bits |= kBit[dot / 4][dot % 4];
                if (rank_(d) > rank_(c)) c = d;
            }
            if (paint && bits != 0 && c != open) {
                line += paint(c);
                open = c;
            }
            append_(line, bits);
        }
        if (open != Colour::None) line += "\x1b[0m";
        out.push_back(std::move(line));
    }
    return out;
}

void sprite(Screen& screen, double x, double y, Rows rows, Colour c) {
    for (std::size_t dy = 0; dy < rows.size(); ++dy)
        for (std::size_t dx = 0; dx < rows[dy].size(); ++dx)
            if (rows[dy][dx] == 'X') screen.set(x + static_cast<double>(dx), y + static_cast<double>(dy), c);
}

std::span<const std::string_view> names() { return kNames; }
std::span<const std::string_view> game_names() { return kGames; }

std::unique_ptr<Animation> make(std::string_view name, std::uint64_t seed, Size size) {
    if (name == "chomp") return make_chomp(size);
    if (name == "snake") return make_snake(seed, size);
    if (name == "stack") return make_stack(seed, size);
    if (name == "ions") return make_ions(seed, size);
    return nullptr;
}

std::unique_ptr<Game> make_game(std::string_view name, std::uint64_t seed, Size size) {
    if (name == "snake") return make_snake_game(seed, size);
    if (name == "stack") return make_stack_game(seed, size);
    if (name == "runner") return make_runner_game(seed, size);
    return nullptr;
}

}  // namespace xlings::dots
