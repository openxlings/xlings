// What a package is called: `[namespace:]name[@version]`, the same text a person types after
// `xlings install`. A value; nothing here reads the index.
export module libxlings.package;

import std;
import libxlings.events;

export namespace libxlings {

// A package as a person or a program names it. A value: comparing two is comparing their three parts.
struct PackageRef {
    std::string ns;        // the index namespace; empty: whichever index offers the name
    std::string name;
    std::string version;   // empty: the newest the index offers

    bool operator==(const PackageRef&) const = default;

    // `ns:name@version`, each part only when present.
    [[nodiscard]] std::string text() const;
    // `ns:name` or `name`.
    [[nodiscard]] std::string coordinate() const;
};

// `[ns:]name[@version]`. An empty name, or text with more than one `@`, is `libxlings.invalid_ref`.
[[nodiscard]] Result<PackageRef> parse_package_ref(std::string_view text);

}  // namespace libxlings
