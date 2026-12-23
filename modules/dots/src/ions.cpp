module xlings.dots;

import std;

namespace xlings::dots {

namespace {

// An emitter on the right edge scans the rows and fires as steps finish. What it fires flies left and ends
// at the deposit, whose area is the fraction exactly, each dot in the colour of the part that was begun last
// when it was laid. The ions show the pace, the deposit the progress.
class Ions final : public Animation {
public:
    Ions(std::uint64_t seed, Size size) : size_(size), middle_((size.height - 1) / 2.0), random_(seed), muzzle_(middle_) {}

    void part(Colour c) override { current_ = c; }

    void update(const Input& in) override {
        t_ += in.dt;
        failed_ = in.failed;
        const auto target = static_cast<std::size_t>(in.fraction * (size_.width - 4) * size_.height);
        while (deposit_.size() < target) deposit_.push_back(current_);
        muzzle_ = middle_ + middle_ * std::sin(t_ * 3);
        flash_ = std::max(0.0, flash_ - in.dt);
        if (in.finished > 0 && !failed_) fire_(std::min<std::size_t>(3, 1 + in.finished / 20));
        const auto front = static_cast<double>(deposit_.size() / static_cast<std::size_t>(size_.height));
        for (auto& ion : flying_) ion.x -= 2.5 * in.dt * 10;
        std::erase_if(flying_, [&](const Ion& ion) { return ion.x <= front + 1; });
    }

    void draw(Screen& screen) const override {
        const int rows = size_.height, right = size_.width - 1;
        for (std::size_t i = 0; i < deposit_.size(); ++i) {
            const bool breach = failed_ && i + static_cast<std::size_t>(rows) >= deposit_.size();
            screen.set(static_cast<double>(i / static_cast<std::size_t>(rows)), rows - 1 - static_cast<int>(i % static_cast<std::size_t>(rows)),
                       breach ? Colour::Failed : deposit_[i]);
        }
        for (const auto& ion : flying_) screen.set(ion.x, std::clamp(ion.y, 0.0, rows - 1.0), ion.colour);
        for (int y = 0; y < rows; ++y) screen.set(right, y, Colour::Blue);
        for (int i = 0; i < rows / 4; ++i)
            screen.set(right - 1, std::clamp(std::round(muzzle_) + i, 0.0, rows - 1.0), failed_ ? Colour::Failed : flash_ > 0 ? Colour::White : Colour::Blue);
    }

private:
    struct Ion { double x, y; Colour colour; };

    void fire_(std::size_t n) {
        std::uniform_real_distribution<double> jitter(-0.6, 0.6);
        for (std::size_t i = 0; i < n; ++i)
            flying_.push_back({size_.width - 3.0, muzzle_ + jitter(random_), current_ == Colour::Grey ? Colour::White : current_});
        flash_ = 0.15;
    }

    Size size_;
    double middle_;
    std::mt19937_64 random_;
    std::vector<Colour> deposit_;
    std::vector<Ion> flying_;
    Colour current_ = Colour::Grey;
    double t_ = 0, muzzle_, flash_ = 0;
    bool failed_ = false;
};

}  // namespace

std::unique_ptr<Animation> make_ions(std::uint64_t seed, Size size) { return std::make_unique<Ions>(seed, size); }

}  // namespace xlings::dots
