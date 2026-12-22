export module xlings.ui:theme;

import std;
import ftxui;
import xlings.terminal.palette;
import xlings.terminal.theme;

export namespace xlings::ui::theme {

using ftxui::Color;
using ftxui::Decorator;

// The palette and the background detection live in `xlings.terminal.palette`,
// because `log::`, the sub-OS status lines and the y/n prompt write SGR
// directly and have to draw from the same table — see the rationale there.
// This is the ftxui-facing adapter over it.
using Background = palette::Background;

inline auto current_background() -> Background { return palette::current_background(); }
inline void set_background(Background bg)      { palette::set_background(bg); }

namespace detail {
inline auto rgb_(palette::Rgb c) -> Color { return Color::RGB(c.r, c.g, c.b); }
}

// ─── Colours, BY ROLE ──────────────────────────────────────
//
// These used to be named after the colour (`cyan()`, `dim_color()`, ...) and
// were called 119 times, against 7 calls to the semantic Decorators below. A
// theme file remapping roles would therefore have changed almost nothing --
// the abstraction existed and the call sites went around it.
//
// Renaming is the whole fix: a role is themeable, a colour is not. `accent`
// means "this is the current thing", and a theme deciding accent is orange
// moves the progress bar, the active-version marker and the panel title
// together, because they were always the same idea.
inline auto accent()  -> Color { return detail::rgb_(palette::cyan()); }
inline auto alt()     -> Color { return detail::rgb_(palette::magenta()); }
inline auto success() -> Color { return detail::rgb_(palette::green()); }
inline auto warn()    -> Color { return detail::rgb_(palette::amber()); }
inline auto error()   -> Color { return detail::rgb_(palette::red()); }
inline auto text()    -> Color { return detail::rgb_(palette::text()); }
inline auto muted()   -> Color { return detail::rgb_(palette::dim()); }

// The active theme's picker shape, forwarded like the colours above.
//
// `ui::theme` exists so the frontends never name `xlings::theme` directly --
// they get ftxui `Color`s and nothing else. Decoration is the same kind of
// question as colour, so it comes through the same door rather than making
// one widget reach across the layer.
using SelectorStyle = xlings::theme::SelectorStyle;
inline auto selector() -> SelectorStyle {
    return xlings::theme::current().selector;
}
inline auto border()  -> Color { return detail::rgb_(palette::border()); }
inline auto surface() -> Color { return detail::rgb_(palette::surface()); }

// ─── Decorator helpers ─────────────────────────────────────
//
// Moved under `style::` so the colour accessors above could take the plain
// role names. Seven call sites moved; the alternative was 119 awkward ones.
namespace style {
auto title()     -> Decorator;
auto success()   -> Decorator;
auto warning()   -> Decorator;
auto error()     -> Decorator;
auto hint()      -> Decorator;
auto highlight() -> Decorator;
auto label()     -> Decorator;
auto body()      -> Decorator;
}  // namespace style

} // namespace xlings::ui::theme
