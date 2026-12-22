// The themes xlings ships, embedded for the homes a package install upgrades without a payload
// tree: an `.okb` carries images only, so the image itself syncs the files xlings owns
// (design 2026-12-16 D136/§5.5). The files are config/themes/*.json at the repository root; the
// selector-contrast contract test keeps these literals byte-identical to them.
export module xlings.core.xself.theme_resources;

import std;
import luban.platform;
import xlings.core.log;

export namespace xlings::xself::theme_resources {

struct File {
    std::string_view name;
    std::string_view content;
};

inline constexpr std::string_view mono = R"THEME({
  "_comment": "shipped by xlings as an example of the theme format. Copy it and point `xlings config --theme <path>` at your copy -- this file is replaced on upgrade. Slots left out inherit the built-in default, which is why each file states only what it changes.",
  "name": "mono",

  "_selector_note": "plain: no glyph and no accent colour. Both are things a monochrome terminal or a colour-vision-deficient reader cannot use, and not decorating is what this theme is for.",
  "selector": "plain",
  "icons": "line",

  "dark": {
    "accent":  "#E6EDF3",
    "alt":     "#E6EDF3",
    "success": "#C9D1D9",
    "warn":    "#C9D1D9",
    "error":   "#F0F6FC",
    "text":    "#F0F6FC",
    "muted":   "#8B949E",
    "border":  "#30363D",
    "surface": "#0D1117"
  },

  "light": {
    "accent":  "#1F2328",
    "alt":     "#1F2328",
    "success": "#424A53",
    "warn":    "#424A53",
    "error":   "#0E1116",
    "text":    "#0E1116",
    "muted":   "#656D76",
    "border":  "#D0D7DE",
    "surface": "#FFFFFF"
  }
}
)THEME";

inline constexpr std::string_view indigo = R"THEME({
  "_comment": "shipped by xlings as an example of the theme format. Copy it and point `xlings config --theme <path>` at your copy -- this file is replaced on upgrade. Slots left out inherit the built-in default, which is why each file states only what it changes.",
  "name": "indigo",

  "_icons_note": "block: filled dots carry the softer colours better than thin lines do.",
  "icons": "block",

  "dark": {
    "accent":  "#A5B4FC",
    "alt":     "#7DD3FC",
    "success": "#4ADE80",
    "warn":    "#FBBF24",
    "error":   "#FB7185",
    "text":    "#E7E5E4",
    "muted":   "#A8A29E",
    "border":  "#44403C",
    "surface": "#292524"
  },

  "light": {
    "accent":  "#4338CA",
    "alt":     "#0369A1",
    "success": "#15803D",
    "warn":    "#A16207",
    "error":   "#BE123C",
    "text":    "#1C1917",
    "muted":   "#57534E",
    "border":  "#D6D3D1",
    "surface": "#F5F5F4"
  }
}
)THEME";

inline constexpr std::string_view high_contrast = R"THEME({
  "_comment": "shipped by xlings as an example of the theme format. Copy it and point `xlings config --theme <path>` at your copy -- this file is replaced on upgrade. Slots left out inherit the built-in default, which is why each file states only what it changes.",
  "name": "high-contrast",

  "_selector_note": "framed: a heavy border in `accent`, selected row inverted. In sunlight or through a projector the boundary is what keeps the widget legible, and the noise it costs elsewhere is what this theme is willing to pay.",
  "selector": "framed",
  "icons": "block",

  "dark": {
    "accent":  "#00FFFF",
    "alt":     "#FF00FF",
    "success": "#00FF00",
    "warn":    "#FFFF00",
    "error":   "#FF4444",
    "text":    "#FFFFFF",
    "muted":   "#C0C0C0",
    "border":  "#808080",
    "surface": "#000000"
  },

  "light": {
    "accent":  "#005F87",
    "alt":     "#8700AF",
    "success": "#005F00",
    "warn":    "#875F00",
    "error":   "#870000",
    "text":    "#000000",
    "muted":   "#3A3A3A",
    "border":  "#767676",
    "surface": "#FFFFFF"
  }
}
)THEME";

inline constexpr File files[] = {
    {"mono.json", mono},
    {"high-contrast.json", high_contrast},
    {"indigo.json", indigo},
};

// Writes the files xlings owns under <home>/config/themes when they are absent or differ; files a
// person placed there are left alone. Idempotent: unchanged files are not rewritten.
inline bool sync(const std::filesystem::path& home, bool quiet = false) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto dir = home / "config" / "themes";
    fs::create_directories(dir, ec);
    bool ok = true;
    for (const auto& file : files) {
        const auto target = dir / std::string(file.name);
        const std::string current = fs::exists(target, ec)
            ? luban::platform::read_file_to_string(target.string()) : std::string{};
        if (current == file.content) continue;
        try {
            luban::platform::write_file_atomic(target.string(), std::string(file.content));
            if (!quiet) log::debug("[xlings:self] shipped theme {} written", target.string());
        } catch (const std::exception& error) {
            if (!quiet)
                log::warn("[xlings:self] could not refresh the shipped theme {}: {}",
                          file.name, error.what());
            ok = false;
        }
    }
    return ok;
}

// True when a file xlings owns under <home>/config/themes is absent or differs.
inline bool stale(const std::filesystem::path& home) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const auto& file : files) {
        const auto target = home / "config" / "themes" / std::string(file.name);
        if (!fs::exists(target, ec)) return true;
        if (luban::platform::read_file_to_string(target.string()) != file.content) return true;
    }
    return false;
}

}  // namespace xlings::xself::theme_resources
