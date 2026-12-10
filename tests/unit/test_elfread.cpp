// The in-process reader for PT_INTERP and DT_RUNPATH/DT_RPATH.
//
// This replaced two `patchelf` invocations per ELF (through a shell, each
// reading the whole file) with a header read. The speed was the reason; the
// EQUIVALENCE is the requirement, because `self doctor --fix` acts on what
// this returns. A faster reader that answers differently is a repair applied
// to the wrong package.
//
// Two layers of coverage, deliberately:
//
//   * Synthetic ELFs built byte by byte, which run on every platform. A
//     payload is audited wherever it is installed, so this parser has to work
//     on Windows and macOS where there is no <elf.h> and often no ELF file at
//     all to test against.
//   * A cross-check against real `patchelf` over a real store, enabled by
//     XLINGS_ELFREAD_ORACLE + XLINGS_ELFREAD_STORE. Skipped when unset, which
//     is CI; run locally it is the only test that can catch this parser being
//     self-consistently wrong.
import xlings.test.support;
import std;
import mcpplibs.xpkg;
import xlings.libs.elfread;
import xlings.platform;
import xlings.platform.target;

import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace er = xlings::elfread;
namespace tk = xlings::test;

namespace {

struct TempDir {
    std::filesystem::path root =
        std::filesystem::weakly_canonical(std::filesystem::temp_directory_path())
        / std::format("xlings-elfread-{}",
                      std::chrono::steady_clock::now().time_since_epoch().count());
    TempDir() { std::filesystem::create_directories(root); }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(root, ec); }
};

}  // namespace

Suite ElfRead__ReadsInterpreterAndRunpath{"ElfRead.ReadsInterpreterAndRunpath", [] {
    TempDir tmp;
    auto file = tk::write_elf(tmp.root / "exe", {
        .interp  = "/store/glibc/2.39/lib64/ld-linux-x86-64.so.2",
        .runpath = "/store/node/18/lib:/store/glibc/2.39/lib64",
    });

    auto info = er::read(file);
    expect(fatal(static_cast<bool>(info.has_value())));
    expect(eq(info->interpreter, "/store/glibc/2.39/lib64/ld-linux-x86-64.so.2"));
    expect(static_cast<bool>(info->fromRunpath));
    expect(fatal(eq(info->searchPaths.size(), 2u)));
    expect(eq(info->searchPaths[0], "/store/node/18/lib"));
    expect(eq(info->searchPaths[1], "/store/glibc/2.39/lib64"));
}};

// RUNPATH wins over RPATH, and the loser is not appended.
//
// This is the behaviour `patchelf --print-rpath` has, and the audit's verdicts
// were calibrated against that reader. Concatenating the two -- the obvious
// "be thorough" mistake -- would make every binary carrying both tags report
// search paths the loader never consults.
Suite ElfRead__RunpathWinsOverRpathAndDoesNotConcatenate{"ElfRead.RunpathWinsOverRpathAndDoesNotConcatenate", [] {
    TempDir tmp;
    auto file = tk::write_elf(tmp.root / "both", {
        .interp  = "/store/glibc/2.39/lib64/ld-linux-x86-64.so.2",
        .rpath   = "/legacy/rpath",
        .runpath = "/modern/runpath",
    });

    auto info = er::read(file);
    expect(fatal(static_cast<bool>(info.has_value())));
    expect(fatal(eq(info->searchPaths.size(), 1u)));
    expect(eq(info->searchPaths[0], "/modern/runpath"));
    expect(static_cast<bool>(info->fromRunpath));
}};

Suite ElfRead__FallsBackToRpathWhenNoRunpath{"ElfRead.FallsBackToRpathWhenNoRunpath", [] {
    TempDir tmp;
    auto file = tk::write_elf(tmp.root / "legacy", {
        .interp = "/store/glibc/2.39/lib64/ld-linux-x86-64.so.2",
        .rpath  = "/legacy/a:/legacy/b",
    });

    auto info = er::read(file);
    expect(fatal(static_cast<bool>(info.has_value())));
    expect(!static_cast<bool>(info->fromRunpath));
    expect(fatal(eq(info->searchPaths.size(), 2u)));
    expect(eq(info->searchPaths[0], "/legacy/a"));
}};

// A shared library or a static executable has no PT_INTERP. The old reader
// expressed this as "patchelf exited non-zero, so the string is empty"; this
// one has to say the same thing, because the caller skips on an empty
// interpreter and a change here would silently widen or narrow the audit.
Suite ElfRead__NoInterpreterIsReadNotAnError{"ElfRead.NoInterpreterIsReadNotAnError", [] {
    TempDir tmp;
    auto file = tk::write_elf(tmp.root / "lib.so", {
        .runpath = "/store/somewhere/lib",
    });

    auto info = er::read(file);
    expect(fatal(static_cast<bool>(info.has_value()))) << "a library is readable; it just has no interpreter";
    expect(static_cast<bool>(info->interpreter.empty()));
    expect(fatal(eq(info->searchPaths.size(), 1u)));
}};

Suite ElfRead__NonElfIsNullopt{"ElfRead.NonElfIsNullopt", [] {
    TempDir tmp;
    const auto file = tmp.root / "script.sh";
    std::ofstream(file) << "#!/bin/sh\necho hello\n";

    expect(!static_cast<bool>(er::is_elf(file)));
    expect(!static_cast<bool>(er::read(file).has_value()));
}};

Suite ElfRead__MissingFileIsNullopt{"ElfRead.MissingFileIsNullopt", [] {
    TempDir tmp;
    expect(!static_cast<bool>(er::read(tmp.root / "does-not-exist").has_value()));
    expect(!static_cast<bool>(er::is_elf(tmp.root / "does-not-exist")));
}};

// Truncation must not produce a plausible answer.
//
// The failure this guards is specific: reading a string field without checking
// that it is NUL-terminated inside the file yields whatever trailing bytes
// exist, which formats as a path and compares as a path and is not one.
Suite ElfRead__TruncatedFileDoesNotInventFields{"ElfRead.TruncatedFileDoesNotInventFields", [] {
    TempDir tmp;
    auto file = tk::write_elf(tmp.root / "truncated", {
        .interp  = "/store/glibc/2.39/lib64/ld-linux-x86-64.so.2",
        .runpath = "/store/node/18/lib",
    });
    const auto full = std::filesystem::file_size(file);
    std::filesystem::resize_file(file, full / 2);

    auto info = er::read(file);
    // Either "cannot read it" or "read it and found nothing" is acceptable.
    // Returning a path that is not in the file is not.
    if (info) {
        expect(static_cast<bool>(info->interpreter.empty()
                    || info->interpreter.starts_with("/store/glibc/")));
        for (const auto& p : info->searchPaths) {
            expect(static_cast<bool>(p.starts_with("/store/"))) << "invented entry: " << p;
        }
    }
}};

Suite ElfRead__DynamicWithoutStrtabYieldsNoPaths{"ElfRead.DynamicWithoutStrtabYieldsNoPaths", [] {
    TempDir tmp;
    auto file = tk::write_elf(tmp.root / "nostrtab", {
        .interp = "/store/glibc/2.39/lib64/ld-linux-x86-64.so.2",
        .omitStrtab = true,
    });

    auto info = er::read(file);
    expect(fatal(static_cast<bool>(info.has_value())));
    expect(!static_cast<bool>(info->interpreter.empty()));
    expect(static_cast<bool>(info->searchPaths.empty()));
}};

// The libraries it names, in the order the loader loads them (a Luban
// system's self-check resolves each, design 2026-10-16 L §11).
Suite ElfRead__NeededIsEveryLibraryInOrder{"ElfRead.NeededIsEveryLibraryInOrder", [] {
    const auto dir = std::filesystem::temp_directory_path() / std::format("elfread-needed-{}", mcpplibs::mtest::seed());
    std::filesystem::create_directories(dir);
    const auto file = tk::write_elf(dir / "prog", {.interp = "/lib64/ld-linux-x86-64.so.2", .runpath = "$ORIGIN/../lib",
                                                     .needed = {"libz.so.1", "libc.so.6"}});
    const auto info = er::read(file);
    expect(fatal(static_cast<bool>(info)));
    expect(eq(info->needed, (std::vector<std::string>{"libz.so.1", "libc.so.6"})));
    expect(eq(info->searchPaths, (std::vector<std::string>{"$ORIGIN/../lib"})));
    const auto none = er::read(tk::write_elf(dir / "static", {.interp = "/lib/ld-musl-x86_64.so.1"}));
    expect(fatal(static_cast<bool>(none)));
    expect(static_cast<bool>(none->needed.empty()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}};

// The machine a file is for, and the one table that names it (design
// 2026-11-27 §5.1): every architecture this client is built for is in
// libxpkg's table, and on Linux this test binary's own header names the host.
Suite ElfRead__ReadsTheMachineAndTheClassAndTheTableNamesThem{"ElfRead.ReadsTheMachineAndTheClassAndTheTableNamesThem", tag{"area:xim"}, clause{"ARCH-IDENTITY"}, [] {
    namespace xp = mcpplibs::xpkg;
    TempDir tmp;
    auto arm = er::read(tk::write_elf(tmp.root / "arm", {.machine = 183}));
    expect(fatal(static_cast<bool>(arm.has_value())));
    expect(eq(arm->machine, 183));
    expect(eq(arm->bits, 64));
    const auto* id = xp::find_arch_by_elf(arm->machine, arm->bits);
    expect(fatal(ne(id, nullptr)));
    expect(eq(id->name, "aarch64"));

    // A 32-bit header (ELFCLASS32, EM_ARM) with no program headers.
    std::string header(52, '\0');
    header[0] = 0x7f; header[1] = 'E'; header[2] = 'L'; header[3] = 'F';
    header[4] = 1; header[5] = 1; header[6] = 1; header[18] = 40;
    std::ofstream(tmp.root / "arm32", std::ios::binary) << header;
    auto arm32 = er::read(tmp.root / "arm32");
    expect(fatal(static_cast<bool>(arm32.has_value())));
    expect(eq(arm32->bits, 32));
    id = xp::find_arch_by_elf(arm32->machine, arm32->bits);
    expect(fatal(ne(id, nullptr)));
    expect(eq(id->name, "arm"));

    // Every spelling platform::build_arch() has.
    for (std::string_view arch : {"x86_64", "aarch64", "arm64", "x86"})
        expect(ne(xp::find_arch(arch), nullptr)) << arch;
    expect(ne(xp::find_arch(xlings::platform::build_arch()), nullptr));
    if constexpr (mcpplibs::os::is_linux) {
        auto self = er::read(xlings::platform::get_executable_path());
        expect(fatal(static_cast<bool>(self.has_value())));
        const auto* host = xp::find_arch_by_elf(self->machine, self->bits);
        expect(fatal(ne(host, nullptr)));
        expect(eq(std::string(host->name), xp::normalize_arch(xlings::platform::build_arch())));
    }
}};

// ── the oracle ───────────────────────────────────────────────────────
//
// Runs only when pointed at a real patchelf and a real store. That is not a
// weakened test: the synthetic cases above prove the parser reads what this
// test file wrote, which cannot catch the two of them agreeing on a wrong
// model of ELF. Only a second, independent implementation over files neither
// of them produced can.
//
//   XLINGS_ELFREAD_ORACLE=/path/to/patchelf \
//   XLINGS_ELFREAD_STORE=$HOME/.xlings/data/xpkgs \
//     mcpp test
Suite ElfRead__AgreesWithPatchelfOverARealStore{"ElfRead.AgreesWithPatchelfOverARealStore", [] {
    const char* oracle = std::getenv("XLINGS_ELFREAD_ORACLE");
    const char* store  = std::getenv("XLINGS_ELFREAD_STORE");
    if (!oracle || !store) {
        skip((std::ostringstream{} << "set XLINGS_ELFREAD_ORACLE and XLINGS_ELFREAD_STORE "
                        "to cross-check against real patchelf").str());
    }

    const auto trim = [](std::string v) {
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back();
        return v;
    };
    const auto ask = [&](std::string_view flag, const std::string& path) {
        auto [rc, out] = xlings::platform::run_command_capture(
            std::format("\"{}\" {} \"{}\"", oracle, flag, path));
        if (rc != 0) return std::string{};
        std::string value;
        for (const auto lineView : std::views::split(out, '\n')) {
            auto line = trim(std::string(lineView.begin(), lineView.end()));
            if (line.empty() || line.front() == '[') continue;
            value = std::move(line);
        }
        return value;
    };

    // A bounded sample: the point is agreement on real files, and a full store
    // is tens of thousands of patchelf invocations -- the very cost this
    // change removed.
    constexpr int kSample = 300;
    int checked = 0;
    int withInterp = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(
             store, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator() && checked < kSample;
         it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec) || it->is_symlink(ec)) continue;
        if (!er::is_elf(it->path())) continue;

        const auto path = it->path().string();
        auto info = er::read(it->path());
        expect(fatal(static_cast<bool>(info.has_value()))) << "elfread refused a real ELF: " << path;

        expect(eq(info->interpreter, ask("--print-interpreter", path)))
            << "interpreter disagreement on " << path;

        std::string joined;
        for (const auto& p : info->searchPaths) {
            if (!joined.empty()) joined += ':';
            joined += p;
        }
        expect(eq(joined, ask("--print-rpath", path)))
            << "rpath disagreement on " << path;

        if (!info->interpreter.empty()) ++withInterp;
        ++checked;
    }

    expect(gt(checked, 0)) << "no ELF found under " << store;
    expect(gt(withInterp, 0))
        << "sampled " << checked << " ELFs and none had an interpreter — "
           "the comparison never exercised the interesting path";
}};
