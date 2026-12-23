module xlings.dots;

import std;

namespace xlings::dots {

namespace {

// Drawn in four rows, and in seven where the screen has eight.
struct Look {
    int size, gap, pellet, every;   // of a figure; between the two; the pellets' row and spacing
    std::array<Rows, 2> ghost;
    std::array<Rows, 3> chomper;    // shut, half open, open
};

constexpr std::array<std::string_view, 4> kGhostA4{".XX.", "XXXX", "XXXX", "X.X."}, kGhostB4{".XX.", "XXXX", "XXXX", ".X.X"};
constexpr std::array<std::string_view, 4> kShut4{".XX.", "XXXX", "XXXX", ".XX."}, kOpen4{".XXX", "XX..", "XX..", ".XXX"};
constexpr std::array<std::string_view, 7> kGhostA7{"..XXX..", ".XXXXX.", "X..X..X", "X..X..X", "XXXXXXX", "XXXXXXX", "X.X.X.X"};
constexpr std::array<std::string_view, 7> kGhostB7{"..XXX..", ".XXXXX.", "X..X..X", "X..X..X", "XXXXXXX", "XXXXXXX", ".X.X.X."};
constexpr std::array<std::string_view, 7> kShut7{"..XXX..", ".XXXXX.", "XXXXXXX", "XXXXXXX", "XXXXXXX", ".XXXXX.", "..XXX.."};
constexpr std::array<std::string_view, 7> kHalf7{"..XXX..", ".XXXXX.", "XXXXXXX", "XXXX...", "XXXXXXX", ".XXXXX.", "..XXX.."};
constexpr std::array<std::string_view, 7> kOpen7{"..XXX..", ".XXXXX.", "XXXXX..", "XXX....", "XXXXX..", ".XXXXX.", "..XXX.."};

Look drawn_for_(Size size) {
    if (size.height >= 8) return {7, 4, 3, 4, {kGhostA7, kGhostB7}, {kShut7, kHalf7, kOpen7}};
    return {4, 3, 2, 2, {kGhostA4, kGhostB4}, {kShut4, kOpen4, kOpen4}};
}

// The chomper's place is the fraction, the pellets ahead of it the work left; a ghost follows, and has
// caught it once something failed. It chomps as steps finish, and slowly without.
class Chomp final : public Animation {
public:
    explicit Chomp(Size size) : size_(size), look_(drawn_for_(size)) {}

    void update(const Input& in) override {
        t_ += in.dt;
        failed_ = in.failed;
        x_ = in.fraction * (size_.width - look_.size - 1);
        if (in.finished > 0) shut_ = !shut_;
        else if (static_cast<long>(t_ * 2) % 2) shut_ = false;
    }

    void draw(Screen& screen) const override {
        for (int x = static_cast<int>(x_) + look_.size + 1; x < size_.width; x += look_.every) screen.set(x, look_.pellet, Colour::Grey);
        const auto stride = static_cast<std::size_t>(t_ * 4) % 2;
        const double behind = failed_ ? look_.size - 1 : look_.size + look_.gap;
        sprite(screen, x_ - behind, 0, look_.ghost[stride], Colour::BrightCyan);
        const std::size_t mouth = shut_ || failed_ ? 0 : static_cast<long>(t_ * 10) % 2 ? 1 : 2;
        sprite(screen, x_, 0, look_.chomper[mouth], failed_ ? Colour::Failed : Colour::Yellow);
    }

private:
    Size size_;
    Look look_;
    double t_ = 0, x_ = 0;
    bool shut_ = false, failed_ = false;
};

}  // namespace

std::unique_ptr<Animation> make_chomp(Size size) { return std::make_unique<Chomp>(size); }

}  // namespace xlings::dots
