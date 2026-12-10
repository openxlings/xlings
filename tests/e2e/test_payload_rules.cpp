// The cases of docs/specs/payload-rules.md §5 through the index's check,
// `xlings __payload-check`: rule M on a payload's static surface against the
// architecture an entry lists it under, on any host; rule P on its search
// paths, .pc and .la files (design 2026-11-27 §8.2, K2).
import xlings.test.support;
import std;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

namespace {

constexpr std::uint16_t kX86_64 = 62, kAarch64 = 183;

nlohmann::json check(const tk::Home& home, const fs::path& payload, std::string_view arch, int& exit_code) {
    const auto r = home.xlings({"__payload-check", payload.string(), "--arch", std::string(arch), "--json"});
    exit_code = r.exit_code;
    return nlohmann::json::parse(r.out, nullptr, false);
}

}  // namespace

Suite PayloadRules__TheIndexCheckFindsRuleMAndRulePAsTheSpecSays{"PayloadRules.TheIndexCheckFindsRuleMAndRulePAsTheSpecSays", tag{"area:xim"}, clause{"PAYLOAD-RULES-CHECK"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("payload-rules");
    int rc = -1;

    // An x86_64 program: holds for x86_64, rule M for aarch64.
    const auto one = home.root() / "one";
    tk::write_elf(one / "bin" / "tool", { .machine = kX86_64 });
    auto j = check(home, one, "x86_64", rc);
    expect(eq(rc, 0)) << j.dump();
    expect(static_cast<bool>(j.value("ok", false)));
    j = check(home, one, "aarch64", rc);
    expect(eq(rc, 1)) << j.dump();
    expect(fatal(eq(j["M"].size(), 1u))) << j.dump();
    expect(ne(j["M"][0].value("file", "").find("tool"), std::string::npos));
    expect(eq(j["M"][0].value("machine", ""), "x86_64"));
    expect(eq(j["P"].value("files", -1), 0));

    // An x86 (32-bit) program: an x86_64 machine runs it, an aarch64 one does not.
    const auto x86 = home.root() / "x86";
    {
        // The ELF32 header alone (no program headers) -- what rule M reads.
        std::string h(52, '\0');
        h[0] = '\x7f'; h[1] = 'E'; h[2] = 'L'; h[3] = 'F';
        h[4] = 1;   // ELFCLASS32
        h[5] = 1;   // little-endian
        h[6] = 1;   // EV_CURRENT
        h[16] = 2;  // ET_EXEC
        h[18] = 3;  // EM_386
        h[20] = 1;  // e_version
        h[40] = 52; // e_ehsize
        tk::write_file(x86 / "bin" / "extlinux", h);
    }
    j = check(home, x86, "x86_64", rc);
    expect(eq(rc, 0)) << j.dump();
    j = check(home, x86, "aarch64", rc);
    expect(eq(rc, 1)) << j.dump();
    expect(fatal(eq(j["M"].size(), 1u))) << j.dump();
    expect(eq(j["M"][0].value("machine", ""), "x86"));

    // Off the surface: firmware under share/, a library below a library directory.
    const auto two = home.root() / "two";
    tk::write_elf(two / "lib" / "libx.so", { .machine = kAarch64 });
    tk::write_elf(two / "share" / "firmware.bin", { .machine = kX86_64 });
    tk::write_elf(two / "lib" / "sub" / "libdeep.so", { .machine = kX86_64 });
    j = check(home, two, "aarch64", rc);
    expect(eq(rc, 0)) << j.dump();

    // Rule P: a build machine's path; $ORIGIN and the system's are fine.
    const auto three = home.root() / "three";
    tk::write_elf(three / "bin" / "built", { .runpath = std::string("/srv/ci/work/lib") });
    tk::write_elf(three / "bin" / "fine", { .runpath = std::string("$ORIGIN/../lib:/usr/lib") });
    tk::write_file(three / "lib" / "pkgconfig" / "x.pc", "prefix=/tmp/build-1/x\nLibs: -L${prefix}/lib\n");
    tk::write_file(three / "lib" / "libx.la", "libdir='D:/a/x/lib'\n");
    j = check(home, three, "x86_64", rc);
    expect(eq(rc, 1)) << j.dump();
    expect(eq(j["P"].value("files", -1), 3)) << j.dump();
    std::set<std::string> named;
    for (const auto& e : j["P"]["examples"]) named.insert(e.value("path", ""));
    expect(eq(named, (std::set<std::string>{"/srv/ci/work/lib", "/tmp/build-1/x", "D:/a/x/lib"}))) << j.dump();
    expect(static_cast<bool>(j["M"].empty()));

    // The text form names the rule; a bad call is 2.
    const auto text = home.xlings({"__payload-check", one.string(), "--arch", "aarch64"});
    expect(eq(text.exit_code, 1));
    expect(ne(text.transcript().find("rule M"), std::string::npos)) << text.transcript();
    expect(eq(home.xlings({"__payload-check", one.string(), "--arch", "pdp11"}).exit_code, 2));
    expect(eq(home.xlings({"__payload-check", (home.root() / "absent").string()}).exit_code, 2));
}};
