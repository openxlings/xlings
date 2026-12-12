// The specification of the xpkg format xlings publishes (docs/specs/xpkg.md)
// is the one of the libxpkg it builds with, byte for byte (design 2026-11-27
// §9.9): the text is changed in libxpkg and brought here with the version.
import xlings.test.support;
import std;
import mcpplibs.xpkg.conformance;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;

UTest XpkgFormatDoc__TheSitesCopyIsTheSpecificationOfTheLibxpkgBuiltWith{"XpkgFormatDoc.TheSitesCopyIsTheSpecificationOfTheLibxpkgBuiltWith", tag{"area:xim"}, clause{"XPKG-API-MANIFEST"}, [] {
    const auto doc = fs::path(std::source_location::current().file_name()).parent_path().parent_path().parent_path() / "docs" / "specs" / "xpkg.md";
    std::ifstream in(doc, std::ios::binary);
    expect(fatal(static_cast<bool>(in))) << doc;
    std::ostringstream text;
    text << in.rdbuf();
    expect(static_cast<bool>(text.str() == mcpplibs::xpkg::conformance::specification()))
        << "docs/specs/xpkg.md differs from libxpkg's docs/spec/xpkg.md of the version in mcpp.toml: copy it from there";
}};
