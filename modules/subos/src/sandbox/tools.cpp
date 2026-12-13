module xlings.subos.tools;

import std;
import luban.platform;
import luban.subos.home_view;
import luban.subos.ports;

namespace xlings::subos::tools {

namespace {

// Where each tool may come from, in order. `kRootOwned` only for bwrap: what
// `self doctor --isolation --fix` installs, root's and writable by nobody
// else, with an AppArmor profile that grants it user namespaces.
struct Location {
    Source source;
    std::string_view where;   // a path (RootOwned, Host), a bin dir name (Payload)
    std::string_view file = {};   // Payload: the program in it, when not the tool's name
};
struct Entry {
    Tool tool;
    std::string_view xpkgs_dir;   // data/xpkgs/<dir>
    std::vector<Location> order;
};

// Three layers (the aarch64 design §2.1). A tool is a package of the index
// (T1): its payload first, a copy the machine happens to have after it, and
// what a missing one is told is `xlings install <package>` -- never the
// machine's package manager. Only what the operating system itself is (T0)
// has no package, and says why. What a few hundred lines can write -- the
// image formats, a file clone -- is not here at all: it is in-process (T2).
// bwrap is the one tool whose machine copies come before the payload: a
// root-owned one (or the distribution's, which its AppArmor profile lets
// make user namespaces) can do what an unprivileged payload cannot.
const std::vector<Entry>& table() {
    static const std::vector<Entry> t{
        {{"bwrap", "bwrap"}, "xim-x-bwrap",
         {{Source::RootOwned, "/usr/lib/xlings/bwrap"},
          {Source::Host, "/usr/bin/bwrap"}, {Source::Host, "/usr/local/bin/bwrap"},
          {Source::Payload, "bin"}}},
        {{"proot", "proot"}, "xim-x-proot",
         {{Source::Payload, "bin"}, {Source::Runtimedir, "proot"},
          {Source::Host, "/usr/bin/proot"}, {Source::Host, "/usr/local/bin/proot"}}},
        {{"pasta", "passt"}, "xim-x-passt",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/pasta"}, {Source::Host, "/usr/local/bin/pasta"}}},
        // The Luban host machine on a Mac (part 4 §6.6): its volume, a
        // case-sensitive APFS sparse image, made and attached by the system's
        // hdiutil; its tree unpacked by the system's tar. The machine itself is
        // luban's (`luban __vm`, Virtualization.framework, in-process).
        {{"hdiutil", "", "the operating system's (macOS)", "macos"}, "", {{Source::Host, "/usr/bin/hdiutil"}}},
        {{"tar", "", "the operating system's"}, "", {{Source::Host, "/usr/bin/tar"}, {Source::Host, "/bin/tar"}}},
        {{"mkfs.ext4", "e2fsprogs"}, "xim-x-e2fsprogs",
         {{Source::Payload, "sbin"}, {Source::Payload, "bin"},
          {Source::Host, "/usr/sbin/mkfs.ext4"}, {Source::Host, "/sbin/mkfs.ext4"},
          {Source::Host, "/usr/bin/mkfs.ext4"}}},
        // Where a proxy's exit is (identity tz = proxy, Luban design §C4):
        // asked THROUGH the proxy, so the answer names the exit and the
        // question does not leave from here.
        {{"curl", "curl"}, "xim-x-curl",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/curl"}, {Source::Host, "/usr/local/bin/curl"}}},
        // The host's clipboard, for a sandbox granted it (the broker runs
        // these outside): the display's protocol, which any build speaks.
        {{"wl-copy", "wl-clipboard"}, "xim-x-wl-clipboard",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/wl-copy"}, {Source::Host, "/usr/local/bin/wl-copy"}}},
        {{"wl-paste", "wl-clipboard"}, "xim-x-wl-clipboard",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/wl-paste"}, {Source::Host, "/usr/local/bin/wl-paste"}}},
        {{"xsel", "xsel"}, "xim-x-xsel",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/xsel"}, {Source::Host, "/usr/local/bin/xsel"}}},
        {{"pbcopy", "", "the operating system's (macOS)"}, "", {{Source::Host, "/usr/bin/pbcopy"}}},
        {{"pbpaste", "", "the operating system's (macOS)"}, "", {{Source::Host, "/usr/bin/pbpaste"}}},
        {{"clip", "", "the operating system's (Windows)"}, "", {{Source::Host, "C:\\Windows\\System32\\clip.exe"}}},
        {{"powershell", "", "the operating system's (Windows)"}, "",
         {{Source::Host, "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"}}},
        // A Luban image, made and tried (Luban design §A9, §B3.5). The image
        // formats themselves (GPT, FAT, ISO 9660 + El Torito, qcow2) are
        // written in-process; these are what boots it.
        {{"limine", "limine"}, "xim-x-limine",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/limine"}, {Source::Host, "/usr/local/bin/limine"}}},
        // One package for both emulators: static, with user networking (what
        // `luban try --proxy` needs) and its firmware in share/qemu.
        {{"qemu-system-x86_64", "qemu-system"}, "xim-x-qemu-system",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/qemu-system-x86_64"},
          {Source::Host, "/usr/local/bin/qemu-system-x86_64"}}},
        {{"qemu-system-aarch64", "qemu-system"}, "xim-x-qemu-system",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/qemu-system-aarch64"},
          {Source::Host, "/usr/local/bin/qemu-system-aarch64"}}},
        // A machine's GPU (Luban WuXian §7.5): qemu-system-x86_64 with OpenGL
        // -- virtio-gpu-gl-pci, virglrenderer, the egl-headless display -- on
        // the index's graphics stack. Only the package: a host's qemu with GL
        // would draw with the host's own libraries.
        {{"qemu-system-gl", "qemu-system-gl", {}, "linux-x86_64"}, "xim-x-qemu-system-gl",
         {{Source::Payload, "bin", "qemu-system-x86_64"}}},
        // What a payload's ELF files are relocated with (libxpkg's elfpatch,
        // design 2026-11-27 §9.3): a package (T1). On macOS the system's
        // install_name_tool (T0), from the command line tools.
        {{"patchelf", "patchelf", {}, "linux"}, "xim-x-patchelf",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/bin/patchelf"}, {Source::Host, "/usr/local/bin/patchelf"}}},
        {{"install_name_tool", "", "the operating system's (macOS command line tools: `xcode-select --install`)", "macos"}, "",
         {{Source::Host, "/usr/bin/install_name_tool"}}},
        // A machine's files over virtio-fs (design 2026-10-21 §4): the
        // vhost-user daemon, static, unprivileged.
        {{"virtiofsd", "virtiofsd", {}, "linux"}, "xim-x-virtiofsd",
         {{Source::Payload, "bin"}, {Source::Host, "/usr/libexec/virtiofsd"}, {Source::Host, "/usr/lib/qemu/virtiofsd"}}},
    };
    return t;
}

const Entry* entry(std::string_view name) {
    for (const auto& e : table()) if (e.tool.name == name) return &e;
    return nullptr;
}

// Sentinel iteration: a range-for over a directory_iterator through a BMI
// fails to link on the musl cross toolchain (see caps.cpp's history).
std::optional<fs::path> payload_bin(const fs::path& root, std::string_view dir, std::string_view bin) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return std::nullopt;
    std::vector<fs::path> versions;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != std::default_sentinel; it.increment(ec))
        versions.push_back(it->path());
    std::ranges::sort(versions);
    for (const auto& v : versions) {
        const auto candidate = v / std::string(dir) / std::string(bin);
        std::error_code fe;
        if (fs::is_regular_file(candidate, fe)) return candidate;
    }
    return std::nullopt;
}

}  // namespace

std::string_view to_string(Source s) {
    switch (s) {
    case Source::RootOwned: return "root-owned";
    case Source::Payload: return "payload";
    case Source::Runtimedir: return "runtimedir";
    // "system", as `self doctor --isolation --json` has always said it.
    case Source::Host: return "system";
    }
    return "system";
}

std::span<const Tool> known() {
    static const std::vector<Tool> tools = [] {
        std::vector<Tool> out;
        for (const auto& e : table()) out.push_back(e.tool);
        return out;
    }();
    return tools;
}

std::vector<Found> candidates(std::string_view tool, const luban::subos::HomeView& home, const luban::subos::Ports& ports) {
    std::vector<Found> out;
    const auto* e = entry(tool);
    if (!e) return out;
    std::error_code ec;
    // XLINGS_TOOLS_SEARCH=home: only what the home holds -- no root-owned
    // copy, no machine path. A test seam: a host whose own bwrap works can
    // still show what happens on one where none does.
    const char* search = std::getenv("XLINGS_TOOLS_SEARCH");
    const bool home_only = search && std::string_view(search) == "home";
    for (const auto& loc : e->order) {
        if (home_only && (loc.source == Source::RootOwned || loc.source == Source::Host)) continue;
        switch (loc.source) {
        case Source::RootOwned: {
            if constexpr (!luban::platform::is_linux) break;
            const fs::path p(loc.where);
            if (auto own = luban::platform::file_ownership(p); own && own->uid == 0 && !(own->mode & 022))
                out.push_back({std::string(tool), p, Source::RootOwned});
            break;
        }
        case Source::Payload:
            if (auto bin = payload_bin(home.home / "data" / "xpkgs" / std::string(e->xpkgs_dir), loc.where,
                                       loc.file.empty() ? tool : loc.file))
                if (std::ranges::none_of(out, [&](const Found& f) { return f.bin == *bin; }))
                    out.push_back({std::string(tool), *bin, Source::Payload});
            break;
        case Source::Runtimedir: {
            const auto p = home.home / "runtimedir" / std::string(loc.where);
            if (fs::is_regular_file(p, ec)) out.push_back({std::string(tool), p, Source::Runtimedir});
            break;
        }
        case Source::Host: {
            const fs::path p(loc.where);
            if (!fs::is_regular_file(p, ec)) break;
            if (ports.shim_owner && ports.shim_owner(p)) break;   // another home's shim
            out.push_back({std::string(tool), p, Source::Host});
            break;
        }
        }
    }
    return out;
}

std::optional<Found> first(std::string_view tool, const luban::subos::HomeView& home, const luban::subos::Ports& ports) {
    auto all = candidates(tool, home, ports);
    if (all.empty()) return std::nullopt;
    return all.front();
}

std::string install_hint(std::string_view tool) {
    const auto* e = entry(tool);
    if (!e || e->tool.package.empty()) return {};
    return "xlings install " + std::string(e->tool.package);
}

std::string how_to_get(std::string_view tool) {
    const auto* e = entry(tool);
    if (!e) return {};
    if (!e->tool.package.empty()) return "xlings install " + std::string(e->tool.package);
    return std::format("{} is {}", tool, e->tool.os);
}

std::optional<fs::path> payload_file(const luban::subos::HomeView& home, std::string_view package, const fs::path& relative) {
    // data/xpkgs/xim-x-<package>/<version>/<relative>, the newest version first.
    const auto root = home.home / "data" / "xpkgs" / ("xim-x-" + std::string(package));
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return std::nullopt;
    std::vector<fs::path> versions;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != std::default_sentinel; it.increment(ec))
        versions.push_back(it->path());
    std::ranges::sort(versions, std::greater{});
    for (const auto& v : versions)
        if (std::error_code fe; fs::is_regular_file(v / relative, fe)) return v / relative;
    return std::nullopt;
}

}  // namespace xlings::subos::tools
