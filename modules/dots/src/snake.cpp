module xlings.dots;

import std;

namespace xlings::dots {

namespace {

using Cell = std::pair<int, int>;

// It takes the shortest free path to its food. A part that begins drops a food in its colour, and what grows
// after that meal keeps the colour, so the body records the parts the work has reached.
class Snake final : public Animation {
public:
    Snake(std::uint64_t seed, Size size) : size_(size), random_(seed) {
        reset_();
        food_ = place_();
    }

    void part(Colour c) override { meals_.push_back({place_(), c}); }

    void update(const Input& in) override {
        failed_ = in.failed;
        length_ = 4 + static_cast<std::size_t>(in.fraction * 30);
        due_ += in.dt;
        if (failed_ || due_ < (in.finished > 0 ? 0.05 : 0.25)) return;
        due_ = 0;
        auto step = towards_(meals_.empty() ? food_ : meals_.front().first);
        if (!step) step = anywhere_();
        if (!step) { reset_(); return; }
        body_.push_front(*step);
        if (!meals_.empty() && *step == meals_.front().first) {
            eaten_ = meals_.front().second;
            meals_.pop_front();
        } else if (*step == food_) {
            food_ = place_();
        }
        colours_.push_front(eaten_);
        while (body_.size() > length_) body_.pop_back();
        while (colours_.size() > body_.size()) colours_.pop_back();
    }

    void draw(Screen& screen) const override {
        screen.set(food_.first, food_.second, Colour::Dark);
        for (const auto& [cell, colour] : meals_) screen.set(cell.first, cell.second, colour);
        for (std::size_t i = 0; i < body_.size(); ++i)
            screen.set(body_[i].first, body_[i].second, failed_ ? Colour::Failed : i == 0 ? Colour::BrightGreen : i < colours_.size() ? colours_[i] : Colour::Grey);
    }

private:
    Cell place_() {
        std::vector<Cell> free;
        for (int at = 0; at < size_.width * size_.height; ++at)
            if (const Cell c{at / size_.height, at % size_.height}; !std::ranges::contains(body_, c)) free.push_back(c);
        if (free.empty()) return {0, 0};
        return free[std::uniform_int_distribution<std::size_t>(0, free.size() - 1)(random_)];
    }

    Cell moved_(Cell c, Cell by) const { return {(c.first + by.first + size_.width) % size_.width, c.second + by.second}; }

    std::optional<Cell> towards_(Cell target) const {
        const Cell head = body_.front();
        const std::set<Cell> blocked(body_.begin(), body_.end() - 1);
        std::map<Cell, Cell> from{{head, head}};
        std::deque<Cell> open{head};
        while (!open.empty() && open.front() != target) {
            const Cell at = open.front();
            open.pop_front();
            for (const Cell by : {Cell{1, 0}, Cell{-1, 0}, Cell{0, 1}, Cell{0, -1}}) {
                const Cell next = moved_(at, by);
                if (next.second < 0 || next.second >= size_.height || from.contains(next) || blocked.contains(next)) continue;
                from.emplace(next, at);
                open.push_back(next);
            }
        }
        if (!from.contains(target) || target == head) return std::nullopt;
        Cell step = target;
        while (from.at(step) != head) step = from.at(step);
        return step;
    }

    std::optional<Cell> anywhere_() const {
        const std::set<Cell> blocked(body_.begin(), body_.end() - 1);
        for (const Cell by : {Cell{1, 0}, Cell{0, 1}, Cell{0, -1}, Cell{-1, 0}})
            if (const Cell next = moved_(body_.front(), by); next.second >= 0 && next.second < size_.height && !blocked.contains(next)) return next;
        return std::nullopt;
    }

    void reset_() {
        body_ = {{6, 1}, {5, 1}, {4, 1}, {3, 1}};
        colours_.assign(4, Colour::Grey);
    }

    Size size_;
    std::mt19937_64 random_;
    std::deque<Cell> body_;
    std::deque<Colour> colours_;
    std::deque<std::pair<Cell, Colour>> meals_;
    Cell food_{0, 0};
    Colour eaten_ = Colour::Grey;
    std::size_t length_ = 4;
    double due_ = 0;
    bool failed_ = false;
};

// Eight cells a second, open at the left and right, walled above and below. A wall or the body ends the
// round; the screen shows it for a second.
class SnakeGame final : public Game {
public:
    SnakeGame(std::uint64_t seed, Size size) : size_(size), random_(seed) { reset_(); }

    void part(Colour c) override { meals_.push_back({place_(), c}); }

    void key(Key k) override {
        const Cell want = k == Key::Up ? Cell{0, -1} : k == Key::Down ? Cell{0, 1} : k == Key::Left ? Cell{-1, 0} : k == Key::Right ? Cell{1, 0} : heading_;
        if (want.first != -heading_.first || want.second != -heading_.second) next_ = want;
    }

    void update(const Input& in) override {
        if (over_ > 0) {
            over_ -= in.dt;
            if (over_ <= 0) reset_();
            return;
        }
        due_ += in.dt;
        while (due_ >= kPeriod && over_ <= 0) {
            due_ -= kPeriod;
            step_();
        }
    }

    void draw(Screen& screen) const override {
        screen.set(food_.first, food_.second, Colour::Grey);
        for (const auto& [cell, colour] : meals_) screen.set(cell.first, cell.second, colour);
        for (std::size_t i = 0; i < body_.size(); ++i)
            screen.set(body_[i].first, body_[i].second, over_ > 0 ? Colour::Failed : i == 0 ? Colour::BrightGreen : i < colours_.size() ? colours_[i] : Colour::Green);
    }

    int score() const override { return score_; }
    int best() const override { return best_; }

private:
    static constexpr double kPeriod = 0.125;

    void reset_() {
        body_ = {{6, 1}, {5, 1}, {4, 1}, {3, 1}};
        colours_.assign(4, Colour::Green);
        heading_ = next_ = {1, 0};
        score_ = 0;
        over_ = due_ = 0;
        food_ = place_();
    }

    Cell place_() {
        std::vector<Cell> free;
        for (int at = 0; at < size_.width * size_.height; ++at)
            if (const Cell c{at / size_.height, at % size_.height}; !std::ranges::contains(body_, c)) free.push_back(c);
        if (free.empty()) return {0, 0};
        return free[std::uniform_int_distribution<std::size_t>(0, free.size() - 1)(random_)];
    }

    void step_() {
        heading_ = next_;
        const Cell head{(body_.front().first + heading_.first + size_.width) % size_.width, body_.front().second + heading_.second};
        const bool wall = head.second < 0 || head.second >= size_.height;
        if (wall || std::ranges::contains(body_.begin(), body_.end() - 1, head)) {
            best_ = std::max(best_, score_);
            over_ = 1.0;
            return;
        }
        body_.push_front(head);
        Colour grown = colours_.empty() ? Colour::Green : colours_.front();
        const bool meal = !meals_.empty() && head == meals_.front().first, food = !meal && head == food_;
        if (meal) {
            grown = meals_.front().second;
            meals_.pop_front();
        }
        if (food) food_ = place_();
        colours_.push_front(grown);
        if (!meal && !food) {
            body_.pop_back();
            colours_.pop_back();
            return;
        }
        ++score_;
        best_ = std::max(best_, score_);
    }

    Size size_;
    std::mt19937_64 random_;
    std::deque<Cell> body_;
    std::deque<Colour> colours_;
    std::deque<std::pair<Cell, Colour>> meals_;
    Cell food_{0, 0}, heading_{1, 0}, next_{1, 0};
    double due_ = 0, over_ = 0;
    int score_ = 0, best_ = 0;
};

}  // namespace

std::unique_ptr<Animation> make_snake(std::uint64_t seed, Size size) { return std::make_unique<Snake>(seed, size); }
std::unique_ptr<Game> make_snake_game(std::uint64_t seed, Size size) { return std::make_unique<SnakeGame>(seed, size); }

}  // namespace xlings::dots
