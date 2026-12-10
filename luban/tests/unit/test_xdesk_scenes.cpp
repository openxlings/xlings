// The wallpaper engine's scenes (design 2026-10-24 §9.7): each one, stepped,
// draws a picture that is not one colour, changes with time, answers the
// pointer without failing, and draws the same from the same seed.
import xlings.test.support;
import std;
import xdesk.scenes;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace scenes = xdesk::scenes;

Suite XdeskScenes__EveryScenePaintsMovesAndIsTheSameFromItsSeed{"XdeskScenes.EveryScenePaintsMovesAndIsTheSameFromItsSeed", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-WALLPAPER"}, [] {
    expect(fatal(ge(scenes::names().size(), 10u)));
    expect(eq(scenes::names().front(), "reaction-diffusion")) << "the default first: slow and quiet";
    constexpr int W = 96, H = 54;
    for (const auto name : scenes::names()) {
        mcpplibs::mtest::test(std::format("{}", std::string(name))) = [&] {
        auto a = scenes::make(name, 7), b = scenes::make(name, 7);
        a->resize(W, H);
        b->resize(W, H);
        std::vector<std::uint32_t> pa(W * H), pb(W * H), before(W * H);
        for (int k = 0; k < 20; ++k) { a->step(0.05); b->step(0.05); }
        a->draw(before);
        a->pointer(W / 2.0, H / 2.0, true);
        b->pointer(W / 2.0, H / 2.0, true);
        a->camera(0, 0, 1);
        b->camera(0, 0, 1);
        for (int k = 0; k < 40; ++k) { a->step(0.05); b->step(0.05); }
        a->draw(pa);
        b->draw(pb);
        expect(gt(std::set<std::uint32_t>(pa.begin(), pa.end()).size(), 3u)) << "more than a colour";
        expect(ne(pa, before)) << "it moves";
        expect(eq(pa, pb)) << "the same from the same seed";
        expect(static_cast<bool>(std::ranges::all_of(pa, [](std::uint32_t p) { return (p >> 24) == 0xff; }))) << "opaque";
    };
    }
    // An unknown name is the default, not a failure.
    auto d = scenes::make("no-such-scene");
    d->resize(16, 16);
    d->step(0.1);
}};
