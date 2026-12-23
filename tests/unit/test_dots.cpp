// The screen of dots, its animations and its games (xlings.dots): what a command shows beside its progress,
// and what mcpp's status row plays. Everything here is pure: a seed and a sequence of inputs give the frames.
import std;
import xlings.dots;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace xlings::dots;

namespace {

constexpr std::array<Size, 2> kSizes{{{48, 4}, {48, 8}}};   // mcpp's status row, and the two rows of a download

// The characters of a line without its colours.
std::vector<char32_t> cells(std::string_view s) {
    std::vector<char32_t> out;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '\x1b') { i = s.find('m', i) + 1; continue; }
        const auto byte = [&](std::size_t n) { return static_cast<char32_t>(static_cast<unsigned char>(s[i + n])); };
        expect(eq(byte(0) & 0xF0, char32_t{0xE0})) << "not a character of three bytes at " << i;
        out.push_back((byte(0) & 0x0F) << 12 | (byte(1) & 0x3F) << 6 | (byte(2) & 0x3F));
        i += 3;
    }
    return out;
}

std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const auto& line : lines) out += line + "\n";
    return out;
}

bool any(const Screen& screen, Colour c) {
    for (int x = 0; x < screen.size().width; ++x)
        for (int y = 0; y < screen.size().height; ++y)
            if (screen.at(x, y) == c) return true;
    return false;
}

Screen shown(const Animation& a, Size size) {
    Screen screen(size);
    a.draw(screen);
    return screen;
}

// Plays `frames` frames of work that finishes `per_frame` steps a frame until the whole is done; a failure
// begins in the middle.
Screen play(Animation& a, Size size, int frames, std::size_t per_frame, bool fails = false) {
    for (int i = 0; i < frames; ++i)
        a.update({.dt = 0.1, .finished = per_frame, .fraction = std::min(1.0, (i + 1) / static_cast<double>(frames)), .failed = fails && i > frames / 2});
    return shown(a, size);
}

}  // namespace

UTest Dots__FourAnimationsAndThreeGames{"Dots.FourAnimationsAndThreeGames", [] {
    expect(std::ranges::equal(names(), std::array<std::string_view, 4>{"chomp", "snake", "stack", "ions"}));
    expect(std::ranges::equal(game_names(), std::array<std::string_view, 3>{"snake", "stack", "runner"}));
    for (const auto name : names()) expect(ne(make(name, 1), nullptr)) << name;
    for (const auto name : game_names()) expect(ne(make_game(name, 1), nullptr)) << name;
    expect(eq(make("runner", 1), nullptr));        // a game, not an animation
    expect(eq(make_game("chomp", 1), nullptr));    // an animation, not a game
    expect(eq(make("", 1), nullptr));
}};

UTest Dots__ALineIsFourRowsOfDots{"Dots.ALineIsFourRowsOfDots", [] {
    for (const auto size : kSizes) {
        Screen screen(size);
        screen.set(0, 0, Colour::White);                             // the first dot of the first character
        screen.set(size.width - 1, size.height - 1, Colour::Red);    // the last of the last
        screen.set(size.width + 50, 0, Colour::White);               // off the screen: ignored
        const auto lines = screen.lines();
        expect(fatal(eq(lines.size(), static_cast<std::size_t>(size.height / 4))));
        for (const auto& line : lines) {
            const auto drawn = cells(line);
            expect(eq(drawn.size(), static_cast<std::size_t>(size.width / 2)));
            expect(std::ranges::all_of(drawn, [](char32_t c) { return c >= 0x2800 && c <= 0x28FF; }));
            expect(!line.contains('\x1b')) << "without a paint there is no colour";
        }
        expect(eq(cells(lines.front()).front(), char32_t{0x2801}));
        expect(eq(cells(lines.back()).back(), char32_t{0x2880}));
        const auto coloured = screen.lines(sixteen);
        expect(coloured.back().contains("\x1b[91m"));
        for (const auto& line : coloured) expect(!line.contains('\x1b') || line.ends_with("\x1b[0m"));
        for (std::size_t i = 0; i < lines.size(); ++i) expect(cells(coloured[i]) == cells(lines[i])) << "colour changes no dot";
    }
}};

UTest Dots__ASeedAndItsInputsGiveTheFrames{"Dots.ASeedAndItsInputsGiveTheFrames", [] {
    for (const auto size : kSizes)
        for (const auto name : names()) {
            const auto a = make(name, 42, size), b = make(name, 42, size);
            expect(eq(joined(play(*a, size, 60, 5).lines(sixteen)), joined(play(*b, size, 60, 5).lines(sixteen)))) << name;
        }
}};

UTest Dots__AFailureIsShown{"Dots.AFailureIsShown", [] {
    for (const auto size : kSizes)
        for (const auto name : names()) {
            const auto well = make(name, 7, size), failing = make(name, 7, size);
            expect(!any(play(*well, size, 40, 3), Colour::Failed)) << name;
            expect(any(play(*failing, size, 40, 3, /*fails=*/true), Colour::Failed)) << name << " at " << size.height;
        }
}};

UTest Dots__TheSnakeCarriesTheColourOfWhatItAte{"Dots.TheSnakeCarriesTheColourOfWhatItAte", [] {
    const auto snake = make("snake", 3);
    for (int i = 0; i < 2; ++i) snake->part(Colour::Cyan);
    expect(any(play(*snake, {}, 200, 2), Colour::Cyan));
}};

// The picture is the progress: where the deposit ends and where the chomper stands is the fraction.
UTest Dots__ThePictureIsTheFraction{"Dots.ThePictureIsTheFraction", [] {
    constexpr int kEmitter = 4;
    for (const auto size : kSizes) {
        const auto ions = make("ions", 5, size);
        ions->update({.dt = 0.1, .fraction = 0.5});
        const auto deposit = shown(*ions, size);
        int lit = 0;
        for (int x = 0; x < size.width - kEmitter; ++x)
            for (int y = 0; y < size.height; ++y) lit += deposit.at(x, y) != Colour::None ? 1 : 0;
        const int half = (size.width - kEmitter) * size.height / 2;
        expect(ge(lit, half) && le(lit, half + 4)) << lit << " of " << half << ", and what is in flight";

        const auto chomp = make("chomp", 1, size);
        chomp->update({.fraction = 1.0});
        const auto eaten = shown(*chomp, size);
        for (int y = 0; y < size.height; ++y) expect(ne(eaten.at(size.width - 1, y), Colour::Grey)) << "a pellet is left at the end";
        expect(any(eaten, Colour::Yellow));
    }
}};

// ─── Every frame returns ───────────────────────────────────

namespace {

// A frame is drawn under the lock of the terminal: one that does not return hangs the command after its work
// is done. The stack did, in about 3% of the runs that chose it. It is stated over seeds and sequences of
// inputs; a frame that never returns cannot be joined, so the watchdog ends the program.
void returns_within(std::chrono::seconds limit, std::string_view what, std::function<void()> body) {
    auto done = std::make_shared<std::promise<void>>();
    const auto finished = done->get_future();
    std::thread([body = std::move(body), done] { body(); done->set_value(); }).detach();
    if (finished.wait_for(limit) == std::future_status::ready) return;
    expect(false) << what << " did not return within " << limit.count() << " s";
    std::cout.flush();
    std::_Exit(1);
}

// Work of 240 steps that ends in bursts at ten frames a second, then 120 frames more; one run in eight fails.
void play_run(Animation& a, std::uint64_t seed) {
    constexpr std::size_t kSteps = 240;
    std::mt19937_64 rnd(seed);
    std::size_t done = 0;
    int tail = 120;
    for (int frame = 0; done < kSteps || tail-- > 0; ++frame) {
        const auto before = done;
        done = std::min<std::size_t>(kSteps, done + (rnd() % 7 == 0 ? rnd() % 12 : rnd() % 2));
        a.update({.dt = 0.1, .finished = done - before, .fraction = static_cast<double>(done) / kSteps, .failed = seed % 8 == 7 && done * 2 > kSteps});
        if (frame % 16 == 0) a.part(static_cast<Colour>(1 + rnd() % 12));
    }
}

void play_round(Game& g, std::uint64_t seed) {
    constexpr std::array kKeys{Key::Up, Key::Down, Key::Left, Key::Right, Key::Space};
    std::mt19937_64 rnd(seed);
    for (int frame = 0; frame < 400; ++frame) {
        if (rnd() % 3 == 0) g.key(kKeys[rnd() % kKeys.size()]);
        g.update({.dt = 0.05, .failed = frame > 300 && seed % 4 == 3});
    }
}

}  // namespace

UTest Dots__EveryAnimationReturnsFromEveryFrame{"Dots.EveryAnimationReturnsFromEveryFrame", [] {
    for (const auto size : kSizes)
        for (const auto name : names())
            returns_within(std::chrono::seconds(120), name, [size, name] {
                for (std::uint64_t seed = 0; seed < 200; ++seed) play_run(*make(name, seed, size), seed);
            });
}};

UTest Dots__EveryGameReturnsFromEveryFrame{"Dots.EveryGameReturnsFromEveryFrame", [] {
    for (const auto name : game_names())
        returns_within(std::chrono::seconds(120), name, [name] {
            for (std::uint64_t seed = 0; seed < 200; ++seed) play_round(*make_game(name, seed), seed);
        });
}};

// ─── The games ─────────────────────────────────────────────

namespace {

void run(Game& g, double seconds) {
    for (double t = 0; t < seconds; t += 0.05) g.update({.dt = 0.05});
}

}  // namespace

UTest Dots__AWallEndsTheRoundOfTheSnake{"Dots.AWallEndsTheRoundOfTheSnake", [] {
    const auto g = make_game("snake", 4);
    expect(!any(shown(*g, {}), Colour::Failed));
    g->key(Key::Up);      // from row 1: row 0, then the wall
    run(*g, 0.3);
    expect(any(shown(*g, {}), Colour::Failed)) << "the snake went through the wall";
    run(*g, 1.2);         // the next round begins after a second
    expect(!any(shown(*g, {}), Colour::Failed));
    expect(eq(g->score(), 0));
}};

UTest Dots__ThePiecesOfTheStackRestAtTheLeft{"Dots.ThePiecesOfTheStackRestAtTheLeft", [] {
    const auto g = make_game("stack", 9);
    for (int i = 0; i < 400 && g->score() == 0; ++i) {
        g->key(i % 4 == 0 ? Key::Up : i % 4 == 1 ? Key::Down : Key::Space);   // over the four rows, so that columns fill
        g->key(Key::Left);
        run(*g, 0.05);
    }
    const auto screen = shown(*g, {});
    bool left = false;
    for (int y = 0; y < screen.size().height; ++y) left = left || screen.at(0, y) != Colour::None;
    expect(left) << "no piece rests against the left edge";
    expect(ge(g->best(), g->score()));
}};

UTest Dots__TheRunnerJumpsAndACactusEndsItsRound{"Dots.TheRunnerJumpsAndACactusEndsItsRound", [] {
    const auto g = make_game("runner", 2);
    bool ended = false;
    for (double t = 0; t < 6 && !ended; t += 0.05) {
        g->update({.dt = 0.05});
        ended = any(shown(*g, {}), Colour::Failed);
    }
    expect(ended) << "no cactus ever touched the runner";
    run(*g, 1.1);
    g->key(Key::Space);
    run(*g, 0.1);
    const auto screen = shown(*g, {});
    bool high = false;
    for (int x = 3; x < 7; ++x) high = high || screen.at(x, 0) == Colour::White;
    expect(high) << "the runner did not jump";
}};
