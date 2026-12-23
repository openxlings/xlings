// A screen of dots: two columns of four rows to a character (U+2800..U+28FF, one column wide in every
// terminal), and the animations and games that play on it. Whoever shows them says what happened since
// the last frame and gives the colours.
export module xlings.dots;

import std;

export namespace xlings::dots {

// In dots; `width` is even and `height` a multiple of four.
struct Size {
    int width { 48 }, height { 4 };
    bool operator==(const Size&) const = default;
};

// `Failed` is apart from `Red`, which a piece of the stack may have.
enum class Colour : std::uint8_t {
    None, Dark, Grey, Default, White, Cyan, BrightCyan, Magenta, Blue, Yellow, Red, Green, BrightGreen, Failed,
};

// The escape sequence a colour begins with.
using Paint = std::function<std::string(Colour)>;
[[nodiscard]] std::string sixteen(Colour c);   // the terminal's own palette

class Screen {
public:
    explicit Screen(Size size = {}) : size_(size), dots_(static_cast<std::size_t>(size.width * size.height)) {}

    [[nodiscard]] Size size() const { return size_; }
    // Lights the dot nearest (x, y); one off the screen is ignored.
    void set(double x, double y, Colour c);
    [[nodiscard]] Colour at(int x, int y) const { return dots_[static_cast<std::size_t>(y * size_.width + x)]; }

    // A line of text for each four rows of dots. A character has one colour: its brightest dot's, grey and
    // dark counting least. Without `paint` the shapes alone remain.
    [[nodiscard]] std::vector<std::string> lines(const Paint& paint = {}) const;

private:
    Size size_;
    std::vector<Colour> dots_;
};

// What happened since the last frame.
struct Input {
    double      dt       = 0.0;     // seconds
    std::size_t finished = 0;       // steps finished
    double      fraction = 0.0;     // of the whole, 0 to 1
    bool        failed   = false;
};

// AN ANIMATION TAKES ITS TEMPO FROM THE WORK: time moves it slowly, which shows that the program is alive;
// finished steps move it further, which shows that it is busy; a failure changes it. A wait looks like one.
// Given a seed and a sequence of inputs it draws the same frames.
class Animation {
public:
    virtual ~Animation() = default;
    virtual void update(const Input& in) = 0;
    // A part of the work begins that is shown in this colour (a package).
    virtual void part(Colour) {}
    virtual void draw(Screen& screen) const = 0;
};

enum class Key { Up, Down, Left, Right, Space };

// An animation that is steered. It runs at a speed of its own: `update` reads the time only. A round that
// ends starts again at once, and the best one is kept.
class Game : public Animation {
public:
    virtual void key(Key k) = 0;
    [[nodiscard]] virtual int score() const = 0;
    [[nodiscard]] virtual int best() const = 0;
};

// chomp: a chomper stands at the fraction, the pellets ahead of it are the work left, a ghost follows.
// snake: eats a food in the colour of each part, and grows with the fraction.
// stack: Tetris on its side, its filled part the fraction.
// ions:  an emitter at the right builds the deposit at the left, which is the fraction.
[[nodiscard]] std::span<const std::string_view> names();
[[nodiscard]] std::unique_ptr<Animation> make(std::string_view name, std::uint64_t seed, Size size = {});   // null: no such name

// snake: the arrows. stack: up and down move, left drops, right or space turns. runner: space or up jumps.
[[nodiscard]] std::span<const std::string_view> game_names();
[[nodiscard]] std::unique_ptr<Game> make_game(std::string_view name, std::uint64_t seed, Size size = {});

}  // namespace xlings::dots

// This module's units only.
namespace xlings::dots {

using Rows = std::span<const std::string_view>;   // a picture: 'X' is lit

void sprite(Screen& screen, double x, double y, Rows rows, Colour c);

std::unique_ptr<Animation> make_chomp(Size size);
std::unique_ptr<Animation> make_snake(std::uint64_t seed, Size size);
std::unique_ptr<Animation> make_stack(std::uint64_t seed, Size size);
std::unique_ptr<Animation> make_ions(std::uint64_t seed, Size size);
std::unique_ptr<Game> make_snake_game(std::uint64_t seed, Size size);
std::unique_ptr<Game> make_stack_game(std::uint64_t seed, Size size);
std::unique_ptr<Game> make_runner_game(std::uint64_t seed, Size size);

}  // namespace xlings::dots
