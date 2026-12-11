// cursorkit (luban/kits/cursor): the Luban pointer theme's text, the shapes
// drawn at any size, Xcursor files, and the shake that says someone is
// looking for the pointer (design 2026-10-20 WuXian §8).
import xlings.test.support;
import std;
import cursorkit;
import opensal;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace ck = cursorkit;
namespace tk = xlings::test;
namespace fs = std::filesystem;

namespace {

// The theme the window carries: the file it embeds, read whole (cursorkit's parser skips the two
// lines that make it a C++ raw string).
const ck::Theme& theme() {
    static const ck::Theme t = [] {
        const auto file = fs::path(std::source_location::current().file_name()).parent_path()
                          / "../../os/window/cursors/luban.path";
        auto parsed = ck::parse(tk::read_file(file));
        if (!parsed) throw std::runtime_error(parsed.error());
        return std::move(*parsed);
    }();
    return t;
}

double alpha_share(const ck::Image& img) {
    double sum = 0;
    for (const auto v : img.argb) sum += (v >> 24) / 255.0;
    return sum / (double(img.width) * img.height);
}

std::uint32_t at(const ck::Image& img, int x, int y) { return img.argb[static_cast<std::size_t>(y * img.width + x)]; }

}  // namespace

UTest Cursorkit__TheLubanThemeDrawsEveryShapeOpensalNamesAndItsAliasesNameThem{"Cursorkit.TheLubanThemeDrawsEveryShapeOpensalNamesAndItsAliasesNameThem", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-THEME"}, [] {
    const auto& t = theme();
    for (const auto name : opensal::kCursors) {
        if (name == "none") continue;
        const auto* s = t.find(name);
        expect(fatal(ne(s, nullptr))) << name;
        expect(eq(s->name, name));
        expect(!static_cast<bool>(s->paths.empty())) << name;
    }
    expect(eq(t.shapes.size(), opensal::kCursors.size() - 1));
    expect(fatal(!static_cast<bool>(t.aliases.empty())));
    for (const auto& [alias, shape] : t.aliases) {
        expect(fatal(ne(t.find(alias), nullptr))) << alias;
        expect(eq(t.find(alias)->name, shape));
        // What a client asks for by an X name is the shape opensal draws for it.
        if (opensal::cursor_named(alias) != "default" || shape == "default") expect(eq(opensal::cursor_named(alias), shape)) << alias;
    }
}};

UTest Cursorkit__AMalformedThemeIsRefusedWithItsLine{"Cursorkit.AMalformedThemeIsRefusedWithItsLine", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-THEME"}, [] {
    auto error = [](std::string_view text) {
        const auto t = ck::parse(text);
        return t ? std::string() : t.error();
    };
    expect(eq(error("shape a 0 0\nbody M 0 0 L 4 0 L 4 4 Z\n"), ""));
    expect(eq(error("shape a 0 0\r\nbody M 0 0 L 4 0 L 4 4 Z\r\n"), ""));   // CRLF line ends (a Windows checkout)
    expect(static_cast<bool>(error("body M 0 0 L 4 0 L 4 4 Z").starts_with("line 1:")));
    expect(static_cast<bool>(error("shape a 0 0\nbody M 0 0 L x 0 L 4 4 Z").starts_with("line 2:")));
    expect(static_cast<bool>(error("shape a 0 0\nbody M 0 0 C 4 0 L 4 4 Z").starts_with("line 2:")));
    expect(static_cast<bool>(error("shape a 0 0\npaint M 0 0 L 4 0 L 4 4 Z").starts_with("line 2:")));
    expect(static_cast<bool>(error("shape a 0 0\nbody M 0 0 L 4 0 Z").starts_with("line 2:")));   // no area
    expect(static_cast<bool>(error("shape a 0 0\nbody M 0 0 L 4 0 L 4 4 Z\nshape a 1 1\nbody M 0 0 L 4 0 L 4 4 Z").starts_with("line 3:")));
    expect(ne(error("shape a 0 0\n"), ""));                                            // no paths
    expect(ne(error("shape a 0 0\nbody M 0 0 L 4 0 L 4 4 Z\nalias b c"), ""));          // names nothing
    // A C++ raw string's first and last lines, and comments, are not the theme's.
    expect(eq(error("R\"PATH(# a theme\nshape a 0 0 # the hotspot\nbody M 0 0 L 4 0 L 4 4 Z\n)PATH\""), ""));
}};

UTest Cursorkit__AShapeIsDrawnAtExactlyTheSizeAskedItsHotspotAndCoverageScalingWithIt{"Cursorkit.AShapeIsDrawnAtExactlyTheSizeAskedItsHotspotAndCoverageScalingWithIt", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-RENDER"}, [] {
    const auto& t = theme();
    for (const auto& s : t.shapes) {
        std::optional<double> share;
        for (const int size : {24, 30, 36, 42, 48, 60, 72}) {
            const auto img = ck::render(s, size);
            const double unit = size / ck::kGrid;
            // As big as the grid at the size asked, a shape reaching past it a little more.
            expect(ge(img.width, size)) << s.name << " " << size;
            expect(ge(img.height, size)) << s.name << " " << size;
            expect(le(img.width, size * 27 / 24 + 1)) << s.name << " " << size;
            expect(le(img.height, size * 27 / 24 + 1)) << s.name << " " << size;
            expect(eq(img.argb.size(), std::size_t(img.width) * img.height));
            expect(eq(img.hotspot_x, static_cast<int>(std::floor(s.hotspot.x * unit)))) << s.name;
            expect(eq(img.hotspot_y, static_cast<int>(std::floor(s.hotspot.y * unit)))) << s.name;
            // The same share of its grid is covered at every size: it is drawn, not resampled.
            const double covered = alpha_share(img) * img.width * img.height / (size * double(size));
            if (!share) share = covered;
            expect(near(covered, *share, 0.03)) << s.name << " " << size;
        }
    }
    // Where the arrow points it is drawn: the hotspot is on its outline, not in the air.
    const auto arrow = ck::render(*t.find("default"), 48);
    expect(gt(at(arrow, arrow.hotspot_x, arrow.hotspot_y) >> 24, 0x80u));
    // Edges are smooth: partly covered pixels at the arrow's 45-degree edge.
    int partial = 0;
    for (const auto v : arrow.argb) partial += (v >> 24) > 0 && (v >> 24) < 255;
    expect(gt(partial, 20));
}};

UTest Cursorkit__TheArrowsTailLeansTwentyFiveToThirtyDegrees{"Cursorkit.TheArrowsTailLeansTwentyFiveToThirtyDegrees", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-RENDER"}, [] {
    // By its pixels: the line through the middles of the rows below the
    // arrow's head (18.4 units down) and above the tail's end (20.9).
    for (const int size : {48, 72, 96}) {
        const auto img = ck::render(*theme().find("default"), size);
        const double unit = size / ck::kGrid;
        std::vector<std::pair<double, double>> mids;
        for (int y = 0; y < img.height; ++y) {
            if ((y + 0.5) / unit < 18.8 || (y + 0.5) / unit > 20.6) continue;
            double sum = 0, weight = 0;
            for (int x = 0; x < img.width; ++x) {
                const double w = (at(img, x, y) >> 24) / 255.0;
                sum += w * (x + 0.5);
                weight += w;
            }
            mids.push_back({y + 0.5, sum / weight});
        }
        expect(fatal(ge(mids.size(), 3u))) << size;
        // Least squares: x = a + b y.
        double sy = 0, sx = 0, syy = 0, sxy = 0;
        for (const auto& [y, x] : mids) { sy += y; sx += x; syy += y * y; sxy += x * y; }
        const double n = double(mids.size()), b = (n * sxy - sy * sx) / (n * syy - sy * sy);
        const double degrees = std::atan(b) * 180 / std::numbers::pi;
        expect(ge(degrees, 25)) << size;
        expect(le(degrees, 30)) << size;
    }
}};

UTest Cursorkit__AnXcursorFileHoldsEverySizePremultiplied{"Cursorkit.AnXcursorFileHoldsEverySizePremultiplied", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-XCURSOR"}, [] {
    const auto& s = *theme().find("pointer");
    const auto file = ck::xcursor(s, ck::kThemeSizes, {.fill = 0x80ffffff});
    auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (int k = 3; k >= 0; --k) v = v << 8 | static_cast<unsigned char>(file[at + static_cast<std::size_t>(k)]);
        return v;
    };
    expect(fatal(ge(file.size(), 16u)));
    expect(eq(file.substr(0, 4), "Xcur"));
    expect(eq(u32(4), 16u));
    expect(fatal(eq(u32(12), ck::kThemeSizes.size())));
    for (std::size_t k = 0; k < ck::kThemeSizes.size(); ++k) {
        expect(eq(u32(16 + 12 * k), 0xfffd0002u));
        expect(eq(u32(16 + 12 * k + 4), std::uint32_t(ck::kThemeSizes[k])));
        const auto pos = u32(16 + 12 * k + 8);
        const auto img = ck::render(s, ck::kThemeSizes[k], {.fill = 0x80ffffff});
        expect(eq(u32(pos), 36u));
        expect(eq(u32(pos + 8), std::uint32_t(ck::kThemeSizes[k])));
        expect(eq(u32(pos + 16), std::uint32_t(img.width)));
        expect(eq(u32(pos + 20), std::uint32_t(img.height)));
        expect(eq(u32(pos + 24), std::uint32_t(img.hotspot_x)));
        expect(eq(u32(pos + 28), std::uint32_t(img.hotspot_y)));
        expect(fatal(le(pos + 36 + img.argb.size() * 4, file.size())));
        // No channel above its alpha: premultiplied.
        for (std::size_t p = 0; p < img.argb.size(); ++p) {
            const auto v = u32(pos + 36 + 4 * p);
            expect(fatal(le((v >> 16) & 0xff, v >> 24)));
            expect(fatal(le(v & 0xff, v >> 24)));
        }
    }
}};

UTest Cursorkit__TheThemeIsWrittenAsAnXcursorThemeItsAliasesLinks{"Cursorkit.TheThemeIsWrittenAsAnXcursorThemeItsAliasesLinks", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-XCURSOR"}, [] {
    auto home = tk::Home::isolated("cursorkit-theme");
    const auto out = home.root() / "theme";
    expect(fatal(static_cast<bool>(ck::write_theme(theme(), out, "Luban", ck::kThemeSizes, true))));
    const auto dir = out / "share" / "icons" / "Luban" / "cursors";
    for (const auto& s : theme().shapes) {
        std::ifstream in(dir / s.name, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), {});
        expect(eq(bytes, ck::xcursor(s, ck::kThemeSizes))) << s.name;
    }
    auto text = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), {});
    };
    // A link (a copy where the system makes none: Windows without links allowed).
    for (const auto& [alias, shape] : theme().aliases) {
        if (fs::is_symlink(dir / alias)) expect(eq(fs::read_symlink(dir / alias), fs::path(shape))) << alias;
        else expect(eq(text(dir / alias), ck::xcursor(*theme().find(shape), ck::kThemeSizes))) << alias;
    }
    expect(static_cast<bool>(text(out / "share" / "icons" / "Luban" / "index.theme").starts_with("[Icon Theme]\nName=Luban\n")));
    expect(eq(text(out / "share" / "icons" / "default" / "index.theme"), "[Icon Theme]\nName=Default\nInherits=Luban\n"));
    // Not asked to be the default: no default theme.
    const auto other = home.root() / "other";
    expect(fatal(static_cast<bool>(ck::write_theme(theme(), other, "Other", std::array{24}, false))));
    expect(static_cast<bool>(fs::is_regular_file(other / "share" / "icons" / "Other" / "cursors" / "default")));
    expect(!static_cast<bool>(fs::exists(other / "share" / "icons" / "default")));
}};

UTest Cursorkit__AShakeIsToldApartFromAMoveACircleAndATremor{"Cursorkit.AShakeIsToldApartFromAMoveACircleAndATremor", tag{"luban"}, tag{"area:luban"}, clause{"CURSOR-SHAKE"}, [] {
    // Back and forth 300 px, a turn every 0.1 s: shaking by the fifth stroke.
    {
        ck::Shake s;
        bool seen = false;
        for (int i = 0; i <= 60; ++i) {
            const double t = i * 0.01;
            const double x = 500 + 150 * std::sin(t * std::numbers::pi / 0.1);
            s.move(x, 300, t);
            seen = seen || s.shaking();
        }
        expect(static_cast<bool>(seen));
        // Still since: no longer shaken a moment later.
        expect(static_cast<bool>(s.shaking(0.6 + 0.05) || !s.shaking()));
        expect(!static_cast<bool>(s.shaking(0.6 + 0.5)));
        s.reset();
        expect(!static_cast<bool>(s.shaking()));
    }
    // A fast straight move, however fast: no turns.
    {
        ck::Shake s;
        for (int i = 0; i <= 60; ++i) s.move(i * 60.0, i * 10.0, i * 0.01);
        expect(!static_cast<bool>(s.shaking()));
    }
    // A tremor: many turns, a few pixels each.
    {
        ck::Shake s;
        for (int i = 0; i <= 60; ++i) s.move(500 + (i % 2 ? 3 : -3), 300, i * 0.01);
        expect(!static_cast<bool>(s.shaking()));
    }
    // Slow strokes: four turns, but over two seconds.
    {
        ck::Shake s;
        bool seen = false;
        for (int i = 0; i <= 200; ++i) {
            const double t = i * 0.01;
            s.move(500 + 150 * std::sin(t * std::numbers::pi / 0.4), 300, t);
            seen = seen || s.shaking();
        }
        expect(!static_cast<bool>(seen));
    }
    // A circle drawn quickly turns on both axes, but fewer than four times each in 0.6 s.
    {
        ck::Shake s;
        bool seen = false;
        for (int i = 0; i <= 120; ++i) {
            const double t = i * 0.01, a = t * 2 * std::numbers::pi / 0.5;
            s.move(500 + 200 * std::cos(a), 400 + 200 * std::sin(a), t);
            seen = seen || s.shaking();
        }
        expect(!static_cast<bool>(seen));
    }
}};
