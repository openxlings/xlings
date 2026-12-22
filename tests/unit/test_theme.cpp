// Colours addressed by role: a theme file changes the roles it names and no other, what it gets wrong
// is reported, and every colour of text in a shipped theme can be read.
import std;
import xlings.terminal.theme;
import xlings.terminal.glyph;
import xlings.core.xself.theme_resources;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
using xlings::theme::Background;
using xlings::theme::LoadIssue;
using xlings::theme::Slot;

namespace {

bool same_(xlings::theme::Rgb a, xlings::theme::Rgb b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

xlings::theme::Rgb slot_(const xlings::theme::Theme& t, Slot s, Background bg) {
    return bg == Background::Light ? t.light[static_cast<int>(s)]
                                   : t.dark[static_cast<int>(s)];
}

}  // namespace

// ─── What is read is readable ──────────────────────────────

namespace {

double luminance_(xlings::theme::Rgb c) {
    const auto channel = [](unsigned char v) {
        const double x = v / 255.0;
        return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
}

double contrast_(xlings::theme::Rgb a, xlings::theme::Rgb b) {
    const auto [lo, hi] = std::minmax({luminance_(a), luminance_(b)});
    return (hi + 0.05) / (lo + 0.05);
}

// Every theme a home is given, and the one built in.
std::vector<xlings::theme::Theme> shipped_() {
    std::vector<xlings::theme::Theme> all{xlings::theme::builtin_default()};
    for (const auto& [name, text] : xlings::xself::theme_resources::files) {
        auto r = xlings::theme::load_from_json(text, xlings::theme::builtin_default());
        expect(r.issues.empty()) << name;
        all.push_back(std::move(r.theme));
    }
    return all;
}

}  // namespace

// 4.5:1 is WCAG AA for text. The colours are written on the terminal's own background, so they are
// measured against the usual ones, not against the theme's.
UTest Theme__EveryColourOfTextIsReadable{"Theme.EveryColourOfTextIsReadable", [] {
    constexpr xlings::theme::Rgb black{0x1E, 0x1E, 0x1E}, white{0xFF, 0xFF, 0xFF};
    for (const auto& t : shipped_())
        for (const auto s : {Slot::Accent, Slot::Alt, Slot::Success, Slot::Warn, Slot::Error, Slot::Text, Slot::Muted}) {
            expect(ge(contrast_(slot_(t, s, Background::Dark), black), 4.5)) << t.name << " dark " << xlings::theme::slot_name(s);
            expect(ge(contrast_(slot_(t, s, Background::Light), white), 4.5)) << t.name << " light " << xlings::theme::slot_name(s);
        }
}};

// Choosing a theme chooses its icons (design 2026-12-22 D202).
UTest Theme__EachShippedThemeHasItsIcons{"Theme.EachShippedThemeHasItsIcons", [] {
    using xlings::glyph::Set;
    std::map<std::string, Set> got;
    for (const auto& t : shipped_()) got[t.name] = t.icons;
    const std::map<std::string, Set> want{{"default", Set::Line}, {"indigo", Set::Block}, {"mono", Set::Line}, {"high-contrast", Set::Block}};
    expect(got == want);
    const auto odd = xlings::theme::load_from_json(R"({"name":"x","icons":"emoji"})", xlings::theme::builtin_default());
    expect(!odd.issues.empty()) << "a set nobody draws is reported";
    expect(odd.theme.icons == Set::Line);
}};

UTest Theme__EverySlotHasAName{"Theme.EverySlotHasAName", [] {
    // A slot with no name cannot be written in a theme file, so it would be
    // themeable in the type system and not in practice.
    for (int i = 0; i < xlings::theme::kSlotCount; ++i) {
        const auto s = static_cast<Slot>(i);
        const auto name = xlings::theme::slot_name(s);
        expect(!static_cast<bool>(name.empty())) << i;
        expect(eq(xlings::theme::slot_from_name(name), s)) << name;
    }
}};

// ─── Partial overlay ───────────────────────────────────────
UTest Theme__UnmentionedSlotsKeepTheBaseColour{"Theme.UnmentionedSlotsKeepTheBaseColour", [] {
    const auto& base = xlings::theme::builtin_default();
    auto r = xlings::theme::load_from_json(
        R"({"name":"mono","dark":{"accent":"#C9D1D9"}})", base);

    expect(fatal(static_cast<bool>(r.issues.empty())));
    expect(eq(r.theme.name, "mono"));
    // The one that was stated moved...
    expect(static_cast<bool>(same_(slot_(r.theme, Slot::Accent, Background::Dark),
                      xlings::theme::Rgb{0xC9, 0xD1, 0xD9})));
    // ...and everything else is untouched. This is why there is no `extends`:
    // "not mentioned" already means "inherit".
    expect(static_cast<bool>(same_(slot_(r.theme, Slot::Error, Background::Dark),
                      slot_(base, Slot::Error, Background::Dark))));
}};

UTest Theme__DarkAndLightFallBackIndependently{"Theme.DarkAndLightFallBackIndependently", [] {
    const auto& base = xlings::theme::builtin_default();
    auto r = xlings::theme::load_from_json(
        R"({"dark":{"accent":"#000000"}})", base);

    expect(fatal(static_cast<bool>(r.issues.empty())));
    // A theme that only states `dark` has said nothing about light terminals.
    // Mirroring the value into `light` would hand the user a scheme its author
    // never looked at.
    expect(static_cast<bool>(same_(slot_(r.theme, Slot::Accent, Background::Light),
                      slot_(base, Slot::Accent, Background::Light))));
}};

UTest Theme__ShortHexFormExpands{"Theme.ShortHexFormExpands", [] {
    auto r = xlings::theme::load_from_json(
        R"({"dark":{"accent":"#abc"}})", xlings::theme::builtin_default());
    expect(fatal(static_cast<bool>(r.issues.empty())));
    expect(static_cast<bool>(same_(slot_(r.theme, Slot::Accent, Background::Dark),
                      xlings::theme::Rgb{0xAA, 0xBB, 0xCC})));
}};

// ─── Nothing fails silently ────────────────────────────────
UTest Theme__UnknownSlotIsReportedWithASuggestion{"Theme.UnknownSlotIsReportedWithASuggestion", [] {
    auto r = xlings::theme::load_from_json(
        R"({"dark":{"acent":"#000000"}})", xlings::theme::builtin_default());

    // Silently ignoring it is indistinguishable from a theme that does not do
    // much -- and the user would never find the typo.
    expect(fatal(eq(r.issues.size(), 1u)));
    expect(eq(r.issues[0].kind, LoadIssue::Kind::UnknownSlot));
    expect(eq(r.issues[0].suggestion, "accent"));
}};

UTest Theme__WildlyWrongNameGetsNoSuggestionRatherThanANonsenseOne{"Theme.WildlyWrongNameGetsNoSuggestionRatherThanANonsenseOne", [] {
    auto r = xlings::theme::load_from_json(
        R"({"dark":{"zzzzzzzzzz":"#000000"}})", xlings::theme::builtin_default());
    expect(fatal(eq(r.issues.size(), 1u)));
    // A suggestion six edits away teaches the reader to stop reading
    // suggestions. The subos "did you mean" has no threshold and does exactly
    // that.
    expect(static_cast<bool>(r.issues[0].suggestion.empty()));
}};

UTest Theme__BadColourIsReportedAndLeavesTheSlotAlone{"Theme.BadColourIsReportedAndLeavesTheSlotAlone", [] {
    const auto& base = xlings::theme::builtin_default();
    for (auto* bad : { R"({"dark":{"accent":"C9D1D9"}})",     // no '#'
                       R"({"dark":{"accent":"#12345"}})",     // wrong length
                       R"({"dark":{"accent":"#gggggg"}})",    // not hex
                       R"({"dark":{"accent":42}})" }) {       // not a string
        auto r = xlings::theme::load_from_json(bad, base);
        expect(fatal(eq(r.issues.size(), 1u))) << bad;
        expect(eq(r.issues[0].kind, LoadIssue::Kind::BadColor)) << bad;
        expect(static_cast<bool>(same_(slot_(r.theme, Slot::Accent, Background::Dark),
                          slot_(xlings::theme::builtin_default(), Slot::Accent, Background::Dark)))) << bad;
    }
}};

UTest Theme__BadJsonIsReportedAndYieldsAUsableTheme{"Theme.BadJsonIsReportedAndYieldsAUsableTheme", [] {
    auto r = xlings::theme::load_from_json("{not json", xlings::theme::builtin_default());
    expect(fatal(eq(r.issues.size(), 1u)));
    expect(eq(r.issues[0].kind, LoadIssue::Kind::BadJson));
    // Still complete: the caller renders SOMETHING while reporting the problem.
    expect(static_cast<bool>(same_(slot_(r.theme, Slot::Accent, Background::Dark),
                      slot_(xlings::theme::builtin_default(), Slot::Accent, Background::Dark))));
}};

// ─── The active theme actually reaches the colour lookup ───
UTest Theme__SettingAThemeChangesWhatColorReturns{"Theme.SettingAThemeChangesWhatColorReturns", [] {
    const auto saved = xlings::theme::current();
    auto r = xlings::theme::load_from_json(
        R"({"dark":{"accent":"#010203"},"light":{"accent":"#040506"}})",
        xlings::theme::builtin_default());
    xlings::theme::set_current(r.theme);

    // If this failed, `xlings config --theme x` would be another setting that
    // is stored, echoed, and changes nothing.
    auto d = xlings::theme::color(Slot::Accent, Background::Dark);
    auto l = xlings::theme::color(Slot::Accent, Background::Light);
    expect(static_cast<bool>(same_(d, xlings::theme::Rgb{1, 2, 3})));
    expect(static_cast<bool>(same_(l, xlings::theme::Rgb{4, 5, 6})));

    xlings::theme::set_current(saved);
}};
