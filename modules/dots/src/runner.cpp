module xlings.dots;

import std;

namespace xlings::dots {

namespace {

// Cacti come from the right, faster as the score rises. One that is cleared scores, one that is touched ends
// the round. The ground is the lowest row.
class Runner final : public Game {
public:
    Runner(std::uint64_t seed, Size size) : size_(size), random_(seed) {}

    void key(Key k) override {
        if ((k == Key::Space || k == Key::Up) && y_ == 0 && over_ <= 0) speed_ = 14.0;
    }

    void update(const Input& in) override {
        t_ += in.dt;
        if (over_ > 0) {
            over_ -= in.dt;
            if (over_ <= 0) reset_();
            return;
        }
        for (auto& c : cacti_) c.x -= (14.0 + score_ * 0.6) * in.dt;
        while (!cacti_.empty() && cacti_.front().x < -1) {
            cacti_.pop_front();
            best_ = std::max(best_, ++score_);
        }
        if (cacti_.empty() || cacti_.back().x < size_.width - gap_) {
            cacti_.push_back({static_cast<double>(size_.width), std::uniform_int_distribution<int>(1, 2)(random_)});
            gap_ = std::uniform_int_distribution<int>(14, 26)(random_);
        }
        y_ = std::max(0.0, y_ + speed_ * in.dt);
        speed_ -= 60.0 * in.dt;
        if (y_ == 0) speed_ = std::max(speed_, 0.0);
        const bool hit = std::ranges::any_of(cacti_, [&](const Cactus& c) {
            const auto x = std::lround(c.x);
            return x >= kX && x <= kX + 3 && std::lround(y_) < c.height;
        });
        if (!hit) return;
        best_ = std::max(best_, score_);
        over_ = 1.0;
    }

    void draw(Screen& screen) const override {
        const int ground = size_.height - 1;
        for (int x = 0; x < size_.width; x += 3) screen.set(x, ground, Colour::Grey);
        for (const auto& c : cacti_)
            for (int h = 0; h < c.height; ++h) screen.set(c.x, ground - h, Colour::Green);
        static constexpr std::array<std::string_view, 3> kA{"..XX", "XXX.", ".X.X"}, kB{"..XX", "XXX.", "X.X."};
        const bool stride = y_ == 0 && static_cast<long>(t_ * 8) % 2;
        sprite(screen, kX, ground - 2 - std::round(y_), stride ? kB : kA, over_ > 0 ? Colour::Failed : Colour::White);
    }

    int score() const override { return score_; }
    int best() const override { return best_; }

private:
    struct Cactus { double x; int height; };
    static constexpr int kX = 3;

    void reset_() {
        cacti_.clear();
        y_ = speed_ = over_ = 0;
        score_ = 0;
        gap_ = 20;
    }

    Size size_;
    std::mt19937_64 random_;
    std::deque<Cactus> cacti_;
    double t_ = 0, y_ = 0, speed_ = 0, over_ = 0;
    int gap_ = 20, score_ = 0, best_ = 0;
};

}  // namespace

std::unique_ptr<Game> make_runner_game(std::uint64_t seed, Size size) { return std::make_unique<Runner>(seed, size); }

}  // namespace xlings::dots
