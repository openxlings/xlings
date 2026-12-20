module xlings.core.subos.carrier_image;

import std;
import mcpplibs.os;
import xlings.core.utils;
import luban.subos.carrier;
import xlings.core.config;
import xlings.core.log;
import xlings.core.xim.catalog;
import xlings.core.xim.commands;
import xlings.core.xim.downloader;
import xlings.core.xim.extract;
import xlings.core.xim.installer;
import xlings.core.xim.libxpkg.types.type;
import luban.platform;
import luban.platform.target;
import xlings.compat.companions;
import luban.subos.home_view;
import luban.subos.tools;

namespace xlings::subos_carrier {

namespace {

std::optional<fs::path> find_binary(const fs::path& root) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        const auto& p = it->path();
        if (p.filename() == "xlings" && p.parent_path().filename() == "bin" && it->is_regular_file(ec)) return p;
    }
    return std::nullopt;
}

// The release a fetched build is, kept beside it: a client the index does
// not have yet gets the latest published, under the client's own name.
constexpr std::string_view kBuildVersion = ".xlings-release";

std::expected<fs::path, std::string> download_linux_build(const fs::path& home) {
    const std::string version(Info::VERSION);
    const auto cache = home / "carriers" / "linux-xlings" / version;
    if (auto found = find_binary(cache)) return *found;

    auto& catalog = xim::get_catalog(xim::CatalogAccess::InstallReady);
    auto match = catalog.resolve_target("xim:xlings@" + version, "linux");
    if (!match) {
        // A build not published yet (a candidate, a dev build): the latest
        // Linux release the index has. The guest is a package manager; the
        // one here talks to it through the NDJSON interface, which only adds.
        match = catalog.resolve_target("xim:xlings", "linux");
        if (!match) return std::unexpected("the index has no xim:xlings for linux: " + match.error());
        log::warn("xlings {} is not in the index; the carrier gets xlings {} (the latest published)",
                  version, match->version);
    }
    auto pkg = catalog.load_package(*match);
    if (!pkg) return std::unexpected(pkg.error());
    // A Mac's arm64 is Linux's aarch64.
    const auto arch = std::string(luban::platform::build().arch) == "arm64" ? std::string("aarch64") : std::string(luban::platform::build().arch);
    auto resource = xim::detail_::resolve_download_resource_(pkg->xpm, "xlings", match->version, "linux", arch,
                                                             Config::mirror());
    if (!resource) return std::unexpected("xim:xlings@" + match->version + " linux/" + arch + ": " + resource.error());
    const auto downloads = home / "carriers" / "downloads";
    std::error_code ec;
    fs::create_directories(downloads, ec);
    xim::DownloadTask task{.name = "xlings-linux", .url = resource->url, .sha256 = resource->sha256,
                           .destDir = downloads};
    log::info("fetching the Linux build of xlings {} for the carrier...", version);
    auto got = xim::download_one(task);
    if (!got.success) return std::unexpected("download failed: " + got.error);
    fs::create_directories(cache, ec);
    if (auto extracted = xim::extract_archive(got.localFile, cache); !extracted)
        return std::unexpected(extracted.error());
    if (auto found = find_binary(cache)) {
        luban::platform::write_string_to_file((cache / kBuildVersion).string(), match->version);
        return *found;
    }
    return std::unexpected("the linux artifact of xim:xlings@" + version + " holds no bin/xlings");
}

// The machine kernel a carrier boots (a Mac's Luban host machine): the
// index's xim:linux-kernel-virt for Linux on this architecture, fetched once
// per version into carriers/linux-kernel/<version>.
std::expected<fs::path, std::string> linux_kernel(const fs::path& home) {
    if (const char* named = xlings::utils::env_cstr("XLINGS_CARRIER_GUEST_KERNEL"); named && *named) return fs::path(named);
    auto& catalog = xim::get_catalog(xim::CatalogAccess::InstallReady);
    auto match = catalog.resolve_target("xim:linux-kernel-virt", "linux");
    if (!match) return std::unexpected("the index has no xim:linux-kernel-virt for linux: " + match.error());
    const auto cache = home / "carriers" / "linux-kernel" / match->version;
    const auto find = [&]() -> std::optional<fs::path> {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(cache, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->path().filename() == "vmlinuz" && it->is_regular_file(ec)) return it->path();
        return std::nullopt;
    };
    if (auto found = find()) return *found;
    auto pkg = catalog.load_package(*match);
    if (!pkg) return std::unexpected(pkg.error());
    const auto arch = std::string(luban::platform::build().arch) == "arm64" ? std::string("aarch64") : std::string(luban::platform::build().arch);
    auto resource = xim::detail_::resolve_download_resource_(pkg->xpm, "linux-kernel-virt", match->version, "linux", arch,
                                                             Config::mirror());
    if (!resource) return std::unexpected("xim:linux-kernel-virt@" + match->version + " linux/" + arch + ": " + resource.error());
    const auto downloads = home / "carriers" / "downloads";
    std::error_code ec;
    fs::create_directories(downloads, ec);
    xim::DownloadTask task{.name = "linux-kernel-virt", .url = resource->url, .sha256 = resource->sha256, .destDir = downloads};
    log::info("fetching the machine kernel ({}) for the Luban host machine...", match->version);
    auto got = xim::download_one(task);
    if (!got.success) return std::unexpected("download failed: " + got.error);
    fs::create_directories(cache, ec);
    if (auto extracted = xim::extract_archive(got.localFile, cache); !extracted) return std::unexpected(extracted.error());
    if (auto found = find()) return *found;
    return std::unexpected("xim:linux-kernel-virt@" + match->version + " holds no vmlinuz");
}

// A static program the guest's userland is made of (xim:<package> for Linux
// on this architecture: a bare ELF or an archive holding it), fetched once per
// version into carriers/<package>/<version>. `seam` names a file to use instead.
std::expected<fs::path, std::string> guest_program_(const fs::path& home, const std::string& package,
                                                    const std::string& program, const char* seam) {
    if (const char* named = std::getenv(seam); named && *named) return fs::path(named);
    auto& catalog = xim::get_catalog(xim::CatalogAccess::InstallReady);
    auto match = catalog.resolve_target("xim:" + package, "linux");
    if (!match) return std::unexpected("the index has no xim:" + package + " for linux: " + match.error());
    const auto cache = home / "carriers" / package / match->version;
    const auto find = [&]() -> std::optional<fs::path> {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(cache, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->path().filename() == program && it->is_regular_file(ec)) return it->path();
        return std::nullopt;
    };
    if (auto found = find()) return *found;
    auto pkg = catalog.load_package(*match);
    if (!pkg) return std::unexpected(pkg.error());
    const auto arch = std::string(luban::platform::build().arch) == "arm64" ? std::string("aarch64") : std::string(luban::platform::build().arch);
    auto resource = xim::detail_::resolve_download_resource_(pkg->xpm, package, match->version, "linux", arch,
                                                             Config::mirror());
    if (!resource) return std::unexpected("xim:" + package + "@" + match->version + " linux/" + arch + ": " + resource.error());
    const auto downloads = home / "carriers" / "downloads";
    std::error_code ec;
    fs::create_directories(downloads, ec);
    xim::DownloadTask task{.name = package, .url = resource->url, .sha256 = resource->sha256, .destDir = downloads};
    auto got = xim::download_one(task);
    if (!got.success) return std::unexpected("download failed: " + got.error);
    fs::create_directories(cache, ec);
    const auto file = got.localFile.filename().string();
    if (file.ends_with(".tar.gz") || file.ends_with(".tgz") || file.ends_with(".tar.xz") || file.ends_with(".zip")) {
        if (auto extracted = xim::extract_archive(got.localFile, cache); !extracted) return std::unexpected(extracted.error());
    } else {
        if (auto copied = mcpplibs::os::fs::copy_file(got.localFile, cache / program); !copied)
            return std::unexpected((cache / program).string() + ": " + copied.error().message());
    }
    if (auto found = find()) return *found;
    return std::unexpected("xim:" + package + "@" + match->version + " holds no " + program);
}

// The trust roots a machine's HTTPS needs before its package manager can install ca-certificates:
// the host home's ca-certificates payload, else the system bundle it runs with.
std::optional<fs::path> host_ca_bundle(const luban::subos::HomeView& home) {
    if (auto payload = luban::subos::tools::payload_file(home, "ca-certificates", "cacert.pem")) return payload;
    std::error_code ec;
    for (const auto* candidate : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                                  "/etc/ssl/cert.pem"})
        if (fs::is_regular_file(candidate, ec)) return fs::path(candidate);
    return std::nullopt;
}

std::expected<fs::path, std::string> image(const luban::subos::HomeView& home, std::span<const luban::subos::carrier::ImageFile> files) {
    auto guest = linux_xlings(home.home);
    if (!guest) return std::unexpected(guest.error());
    std::vector<xim::TarEntry> entries;
    for (const auto& f : files) {
        if (f.kernel) {
            auto kernel = linux_kernel(home.home);
            if (!kernel) return std::unexpected("the machine kernel: " + kernel.error());
            entries.push_back({.path = f.path, .from = *kernel, .mode = f.mode});
            continue;
        }
        entries.push_back({.path = f.path, .content = f.content, .mode = f.mode, .link = f.link,
                           .directory = f.directory});
    }
    entries.push_back({.path = "xlings/bin/xlings", .from = *guest, .mode = 0755});
    // A machine's HTTPS trust: the guest needs it to fetch the index and install packages.
    if (auto bundle = host_ca_bundle(home)) {
        entries.push_back({.path = "etc/ssl", .directory = true});
        entries.push_back({.path = "etc/ssl/certs", .directory = true});
        entries.push_back({.path = "etc/ssl/certs/ca-certificates.crt", .from = *bundle, .mode = 0644});
        entries.push_back({.path = "etc/ssl/cert.pem", .from = *bundle, .mode = 0644});
    }
    // The guest's userland, as a Linux has it: a shell and its tools for a
    // package's hooks (busybox; its applets are linked at the first probe:
    // carrier::guest_probe), and bwrap for what a root's making runs inside
    // one (its library cache). Both static, from the index.
    if (auto busybox = guest_program_(home.home, "busybox", "busybox", "XLINGS_CARRIER_GUEST_BUSYBOX"); busybox) {
        entries.push_back({.path = "bin", .directory = true});
        entries.push_back({.path = "bin/busybox", .from = *busybox, .mode = 0755});
        entries.push_back({.path = "bin/sh", .link = "busybox"});
    } else {
        log::warn("the carrier's machine gets no shell ({}): a package whose hooks run one cannot be installed there",
                  busybox.error());
    }
    if (auto bwrap = guest_program_(home.home, "bwrap", "bwrap", "XLINGS_CARRIER_GUEST_BWRAP"); bwrap) {
        entries.push_back({.path = "usr/bin/bwrap", .from = *bwrap, .mode = 0755});
    } else {
        log::warn("the carrier's machine gets no bwrap ({}): a Luban system cannot be made there", bwrap.error());
    }
    // What an older archive placed beside it (the Linux release carried them with it): what runs a
    // machine there (part 4 §8.2). A guest without them still serves every SubOS.
    std::error_code lec;
    for (const auto& companion : compat::companions::v2026_12::beside_the_entry(guest->parent_path()))
        if (const auto from = guest->parent_path() / companion; fs::is_regular_file(from, lec))
            entries.push_back({.path = "xlings/bin/" + companion, .from = from, .mode = 0755});
    const auto out = home.home / "carriers" / "image.tar.gz";
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    if (auto written = xim::write_tar_gz_entries(out, entries); !written) return std::unexpected(written.error());
    return out;
}

}  // namespace

std::expected<fs::path, std::string> linux_xlings(const fs::path& home) {
    if (const char* named = xlings::utils::env_cstr("XLINGS_CARRIER_GUEST_XLINGS"); named && *named) {
        std::error_code ec;
        if (!fs::is_regular_file(named, ec)) return std::unexpected(std::string(named) + " is not a file");
        return fs::path(named);
    }
    if (luban::platform::on_linux()) return luban::platform::get_executable_path();
    return download_linux_build(home);
}

// What the guest is brought to (carrier::bring_guest): the same build an
// image gets, the directory holding it, and the release it is.
std::expected<luban::subos::carrier::GuestBuild, std::string> guest_build(const luban::subos::HomeView& home) {
    auto guest = linux_xlings(home.home);
    if (!guest) return std::unexpected(guest.error());
    std::string version(Info::VERSION);
    for (auto dir = guest->parent_path(); auto i : {0, 1, 2}) {
        (void)i;
        if (auto recorded = luban::platform::read_file(dir / kBuildVersion); recorded && !recorded->empty()) {
            version = *recorded;
            break;
        }
        dir = dir.parent_path();
    }
    return luban::subos::carrier::GuestBuild{guest->parent_path(), version};
}

void install() {
    luban::subos::carrier::set_image_source(image);
    luban::subos::carrier::set_guest_build_source(guest_build);
    luban::subos::carrier::set_client_version(std::string(Info::VERSION));
}

}  // namespace xlings::subos_carrier
