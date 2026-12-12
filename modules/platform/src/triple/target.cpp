module xlings.platform.target;

import std;
import mcpplibs.os;

namespace xlings::platform {

const Target& build() {
    static const Target value{std::string(build_os()), std::string(build_arch())};
    return value;
}

const Target& host() {
    static const Target value = [] {
        Target target{std::string(build_os()), std::string(build_arch())};
        // The machine's own: a translated program (Rosetta 2, WoW64) is told the machine's.
        const std::string machine = mcpplibs::os::machine::arch();
        if (machine == "aarch64" || machine == "arm64") {
            target.arch = build_os() == "macosx" ? "arm64" : "aarch64";
        } else if (machine == "x86_64" || machine == "amd64") {
            target.arch = "x86_64";
        } else if (machine == "riscv64") {
            target.arch = "riscv64";
        } else if (machine == "i386" || machine == "i686" || machine == "x86") {
            target.arch = "x86";
        }
        return target;
    }();
    return value;
}

bool is_emulated() { return build().arch != host().arch; }

}


// ── out-of-line class members ──────────────────────────────────

namespace xlings::platform {

std::string Target::str() const { return os + "-" + arch; }

} // namespace xlings::platform
