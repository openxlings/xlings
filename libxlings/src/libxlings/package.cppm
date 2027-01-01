// What a package is called: `[namespace:]name[@version]`, the same text a person types after
// `xlings install`, and the platform a release of it is for. A value; nothing here reads the index.
export module libxlings.package;

import std;
import libxlings.events;

export namespace libxlings {

// A package as a person or a program names it. A value: comparing two is comparing their parts.
struct PackageRef {
    std::string ns;        // the index namespace; empty: whichever index offers the name
    std::string name;
    std::string version;   // empty: the newest the index offers
    // The platform it is a release for (`openkal`, or a system: `linux`, `macosx`, `windows`); empty: by the order of the
    // scope in a request, and the system's own of what is installed. Feature `platforms`.
    std::string platform {};

    bool operator==(const PackageRef&) const = default;

    // `ns:name@version`, each part only when present, and `+platform` after the version where it is stated.
    [[nodiscard]] std::string text() const;
    // `ns:name` or `name`.
    [[nodiscard]] std::string coordinate() const;
};

// `[ns:]name[@version[+platform]]`. An empty name, or text with more than one `@`, is `libxlings.invalid_ref`.
[[nodiscard]] Result<PackageRef> parse_package_ref(std::string_view text);

}  // namespace libxlings
