module xlings.dots;

import std;

namespace xlings::dots {

namespace {

using Cell = std::pair<int, int>;
using Shape = std::vector<Cell>;

// The seven pieces, each with its turns and its colour.
struct Kind { std::vector<Shape> turns; Colour colour; };

const std::vector<Kind>& kinds_() {
    static const std::vector<Kind> kinds{
        {{{{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {{0, 0}, {0, 1}, {0, 2}, {0, 3}}}, Colour::BrightCyan},
        {{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}}, Colour::Yellow},
        {{{{0, 0}, {1, 0}, {2, 0}, {1, 1}}, {{0, 0}, {0, 1}, {0, 2}, {1, 1}}, {{1, 0}, {0, 1}, {1, 1}, {2, 1}}, {{1, 0}, {1, 1}, {1, 2}, {0, 1}}}, Colour::Magenta},
        {{{{1, 0}, {2, 0}, {0, 1}, {1, 1}}, {{0, 0}, {0, 1}, {1, 1}, {1, 2}}}, Colour::BrightGreen},
        {{{{0, 0}, {1, 0}, {1, 1}, {2, 1}}, {{1, 0}, {1, 1}, {0, 1}, {0, 2}}}, Colour::Red},
        {{{{0, 0}, {0, 1}, {0, 2}, {1, 2}}, {{0, 0}, {1, 0}, {2, 0}, {0, 1}}, {{0, 0}, {1, 0}, {1, 1}, {1, 2}}, {{2, 0}, {0, 1}, {1, 1}, {2, 1}}}, Colour::White},
        {{{{1, 0}, {1, 1}, {1, 2}, {0, 2}}, {{0, 0}, {0, 1}, {1, 1}, {2, 1}}, {{0, 0}, {1, 0}, {0, 1}, {0, 2}}, {{0, 0}, {1, 0}, {2, 0}, {2, 1}}}, Colour::Blue},
    };
    return kinds;
}

// Tetris on its side: pieces fall to the left and rest where they leave the fewest holes. At most three are in
// flight, and a burst of progress settles at once, so that the filled part follows the fraction within four
// pieces.
//
// EVERY LOOP THAT FILLS EITHER GROWS THE STACK OR ENDS. A stack keeps holes, so it can reach the right edge
// with fewer cells than the fraction asks for. A piece that has no place on the screen is therefore not made,
// and one that adds no cell ends the loop; a full stack stays as it is.
class Stack final : public Animation {
public:
    Stack(std::uint64_t seed, Size size) : size_(size), random_(seed) {}

    void update(const Input& in) override {
        failed_ = in.failed;
        if (!failed_) fill_(static_cast<std::size_t>(in.fraction * (size_.width - 6) * size_.height));
        const double by = (5.0 + std::min(6.0, static_cast<double>(in.finished) * 0.5)) * in.dt * 10;
        for (auto it = flying_.begin(); it != flying_.end();) {
            it->x = std::max(static_cast<double>(it->land), it->x - by);
            if (it->x > it->land) { ++it; continue; }
            settle_(*it);
            it = flying_.erase(it);
        }
    }

    void draw(Screen& screen) const override {
        for (const auto& [cell, colour] : cells_) screen.set(cell.first, cell.second, failed_ ? Colour::Failed : colour);
        for (const auto& p : flying_)
            for (const auto& [dx, dy] : p.shape) screen.set(p.x + dx, dy, p.colour);
    }

private:
    struct Piece { Shape shape; Colour colour; double x; int land; };

    void fill_(std::size_t target) {
        while (cells_.size() + 4 * flying_.size() + 16 <= target) {
            const auto piece = next_();
            const auto before = cells_.size();
            if (piece) settle_(*piece);
            if (cells_.size() == before) break;
        }
        while (flying_.size() < 3 && cells_.size() + 4 * (flying_.size() + 1) <= target) {
            auto piece = next_();
            if (!piece) break;
            flying_.push_back(std::move(*piece));
        }
    }

    bool taken_(Cell c) const {
        return cells_.contains(c) || std::ranges::any_of(flying_, [&](const Piece& p) { return std::ranges::contains(p.shape, Cell{c.first - p.land, c.second}); });
    }

    // Where a shape that slides in from the right comes to rest; none when a cell of it would be off the screen.
    std::optional<int> landing_(const Shape& s) const {
        int x = size_.width;
        const auto free = [&](int at) { return std::ranges::none_of(s, [&](Cell c) { return taken_({at + c.first, c.second}); }); };
        while (x > 0 && free(x - 1)) --x;
        if (std::ranges::any_of(s, [&](Cell c) { return x + c.first >= size_.width; })) return std::nullopt;
        return x;
    }

    // How bad a place is: the holes behind the shape, then how far it reaches.
    int cost_(const Shape& s, int land) const {
        const int least = land + std::ranges::min(s | std::views::keys), reach = land + std::ranges::max(s | std::views::keys);
        int holes = 0;
        for (const auto& [dx, dy] : s)
            for (int x = least; x < land + dx; ++x) holes += !taken_({x, dy}) && !std::ranges::contains(s, Cell{x - land, dy}) ? 1 : 0;
        return holes * 4 + reach;
    }

    // The next piece at its best place; none when no turn and row of its kind has one.
    std::optional<Piece> next_() {
        const auto& kind = kinds_()[std::uniform_int_distribution<std::size_t>(0, kinds_().size() - 1)(random_)];
        std::optional<std::pair<int, Piece>> best;
        const auto consider = [&](const Shape& turn, int down) {
            Shape s = turn;
            for (auto& cell : s) cell.second += down;
            const auto land = landing_(s);
            if (!land) return;
            const int cost = cost_(s, *land);
            if (!best || cost < best->first) best = {cost, Piece{std::move(s), kind.colour, static_cast<double>(size_.width), *land}};
        };
        for (const auto& turn : kind.turns)
            for (int down = 0; down + std::ranges::max(turn | std::views::values) < size_.height; ++down) consider(turn, down);
        if (!best) return std::nullopt;
        return std::move(best->second);
    }

    void settle_(const Piece& p) {
        for (const auto& [dx, dy] : p.shape) cells_[{p.land + dx, dy}] = p.colour;
    }

    Size size_;
    std::mt19937_64 random_;
    std::map<Cell, Colour> cells_;
    std::vector<Piece> flying_;
    bool failed_ = false;
};

// A piece enters at the right and falls one column every half second, faster as the score rises. A column
// filled from top to bottom goes, and scores one. A piece that cannot enter ends the round.
class StackGame final : public Game {
public:
    StackGame(std::uint64_t seed, Size size) : size_(size), random_(seed) { enter_(); }

    void key(Key k) override {
        if (over_ > 0 || !piece_) return;
        auto& p = *piece_;
        switch (k) {
            case Key::Up:    if (fits_(p.turn, p.x, p.y - 1)) --p.y; break;
            case Key::Down:  if (fits_(p.turn, p.x, p.y + 1)) ++p.y; break;
            case Key::Left:  while (fits_(p.turn, p.x - 1, p.y)) --p.x; lock_(); break;
            case Key::Right:
            case Key::Space: turn_(); break;
        }
    }

    void update(const Input& in) override {
        if (over_ > 0) {
            over_ -= in.dt;
            if (over_ <= 0) { cells_.clear(); score_ = 0; enter_(); }
            return;
        }
        due_ += in.dt;
        const double fall = std::max(0.1, 0.5 - 0.03 * score_);
        while (due_ >= fall && piece_) {
            due_ -= fall;
            if (fits_(piece_->turn, piece_->x - 1, piece_->y)) --piece_->x;
            else lock_();
        }
    }

    void draw(Screen& screen) const override {
        for (const auto& [cell, colour] : cells_) screen.set(cell.first, cell.second, over_ > 0 ? Colour::Failed : colour);
        if (!piece_) return;
        for (const auto& [dx, dy] : kinds_()[piece_->kind].turns[piece_->turn]) screen.set(piece_->x + dx, piece_->y + dy, kinds_()[piece_->kind].colour);
    }

    int score() const override { return score_; }
    int best() const override { return best_; }

private:
    struct Piece { std::size_t kind, turn; int x, y; };

    // Turned, and nudged back onto the board where the turn would leave it.
    void turn_() {
        auto& p = *piece_;
        const auto next = (p.turn + 1) % kinds_()[p.kind].turns.size();
        for (const int dy : {0, -1, 1, -2})
            if (fits_(next, p.x, p.y + dy)) { p.turn = next; p.y += dy; return; }
    }

    bool fits_(std::size_t turn, int x, int y) const {
        return std::ranges::all_of(kinds_()[piece_->kind].turns[turn], [&](Cell c) {
            const Cell at{x + c.first, y + c.second};
            return at.first >= 0 && at.first < size_.width && at.second >= 0 && at.second < size_.height && !cells_.contains(at);
        });
    }

    void enter_() {
        const auto kind = std::uniform_int_distribution<std::size_t>(0, kinds_().size() - 1)(random_);
        piece_ = Piece{kind, 0, size_.width - 4, 1};
        if (!fits_(0, piece_->x, piece_->y)) piece_->y = 0;
        if (fits_(0, piece_->x, piece_->y)) return;
        best_ = std::max(best_, score_);
        over_ = 1.0;
    }

    void lock_() {
        if (!piece_) return;
        for (const auto& [dx, dy] : kinds_()[piece_->kind].turns[piece_->turn]) cells_[{piece_->x + dx, piece_->y + dy}] = kinds_()[piece_->kind].colour;
        for (int x = size_.width - 1; x >= 0; --x) {
            const auto filled = std::ranges::count_if(cells_ | std::views::keys, [x](Cell c) { return c.first == x; });
            if (filled == size_.height) clear_(x);
        }
        best_ = std::max(best_, score_);
        enter_();
    }

    // The columns to the right close the gap.
    void clear_(int x) {
        std::map<Cell, Colour> left;
        for (const auto& [cell, colour] : cells_)
            if (cell.first != x) left[{cell.first > x ? cell.first - 1 : cell.first, cell.second}] = colour;
        cells_ = std::move(left);
        ++score_;
    }

    Size size_;
    std::mt19937_64 random_;
    std::map<Cell, Colour> cells_;
    std::optional<Piece> piece_;
    double due_ = 0, over_ = 0;
    int score_ = 0, best_ = 0;
};

}  // namespace

std::unique_ptr<Animation> make_stack(std::uint64_t seed, Size size) { return std::make_unique<Stack>(seed, size); }
std::unique_ptr<Game> make_stack_game(std::uint64_t seed, Size size) { return std::make_unique<StackGame>(seed, size); }

}  // namespace xlings::dots
