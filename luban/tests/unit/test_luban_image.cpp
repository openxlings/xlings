// A machine's drive image, written in-process (Luban design §A9): the GPT a
// firmware reads, and the FAT a loader reads. Read back here byte by byte,
// and by the machine's own tools where it has them.
import xlings.test.support;
import std;
import luban.subos.image;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace image = luban::subos::image;

namespace {
std::string read_at(const fs::path& f, std::uint64_t offset, std::size_t n) {
    std::ifstream in(f, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(offset));
    std::string s(n, '\0');
    in.read(s.data(), static_cast<std::streamsize>(n));
    return s;
}
std::uint64_t le(std::string_view b) {
    std::uint64_t v = 0;
    for (std::size_t i = b.size(); i-- > 0;) v = (v << 8) | static_cast<std::uint8_t>(b[i]);
    return v;
}
bool have(const char* tool) {
    for (const auto* dir : {"/usr/sbin/", "/sbin/", "/usr/bin/", "/bin/"})
        if (fs::exists(std::string(dir) + tool)) return true;
    return false;
}
}  // namespace

UTest LubanImage__AGuidReadsBackAsItWasWritten{"LubanImage.AGuidReadsBackAsItWasWritten", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DRIVE"}, [] {
    expect(eq(luban::subos::image::to_string(luban::subos::image::kEspType), "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"));
    // On disk the first three fields are little-endian.
    expect(eq(luban::subos::image::kEspType[0], 0x28));
    expect(eq(luban::subos::image::kEspType[3], 0xc1));
    const auto g = luban::subos::image::random_guid();
    expect(eq(luban::subos::image::guid_from_string(luban::subos::image::to_string(g)), g));
    expect(eq(luban::subos::image::to_string(g)[14], '4')) << "version 4";
    expect(eq(luban::subos::image::crc32(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>("123456789"), 9)), 0xCBF43926u));
}};

UTest LubanImage__AGptDriveWithAFatSystemPartitionReadsBack{"LubanImage.AGptDriveWithAFatSystemPartitionReadsBack", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DRIVE"}, [] {
    auto home = tk::Home::isolated("luban-image");
    const auto esp = home.root() / "esp.fat";
    const auto root = home.root() / "root.ext4";
    tk::write_file(root, std::string(4096, 'R'));
    const std::array<std::uint64_t, 3> sizes{1ull << 20, 32ull << 20, 64ull << 20};
    const auto starts = luban::subos::image::layout(sizes);
    expect(fatal(eq(starts, (std::vector<std::uint64_t>{2048, 4096, 69632}))));
    const std::string big(300000, 'K');
    std::vector<luban::subos::image::File> files{{.path = "EFI/BOOT/BOOTX64.EFI", .content = "efi"},
                                   {.path = "boot/vmlinuz", .content = big},
                                   {.path = "boot/limine/limine.conf", .content = "timeout: 3\n"},
                                   {.path = "boot/limine/limine-bios.sys", .content = "stage2"}};
    auto fat = luban::subos::image::write_fat(esp, 32ull << 20, files, static_cast<std::uint32_t>(starts[1]), "LUBANESP");
    expect(fatal(static_cast<bool>(fat))) << fat.error();
    expect(eq(read_at(esp, 54, 8), "FAT16   "));
    expect(eq(read_at(esp, 510, 2), "\x55\xAA"));
    expect(eq(le(read_at(esp, 28, 4)), starts[1])) << "the BPB records where its partition starts";
    if (have("fsck.fat")) {
        auto checked = tk::run({.argv = {"/bin/sh", "-c", "fsck.fat -n '" + esp.string() + "'"},
                                .env = {{"PATH", "/usr/sbin:/sbin:/usr/bin:/bin"}}});
        expect(eq(checked.exit_code, 0)) << checked.transcript();
    }
    const auto uuid = luban::subos::image::random_guid();
    const auto disk = home.root() / "drive.img";
    std::array<luban::subos::image::Partition, 3> parts{
        luban::subos::image::Partition{.name = "BIOS boot", .type = luban::subos::image::kBiosBootType, .uuid = luban::subos::image::random_guid(), .bytes = sizes[0]},
        luban::subos::image::Partition{.name = "EFI system", .type = luban::subos::image::kEspType, .uuid = luban::subos::image::random_guid(), .content = esp, .bytes = sizes[1]},
        luban::subos::image::Partition{.name = "luban", .type = luban::subos::image::kLinuxType, .uuid = uuid, .content = root, .bytes = sizes[2]}};
    auto written = luban::subos::image::write_gpt_disk(disk, parts);
    expect(fatal(static_cast<bool>(written))) << written.error();
    const auto total = fs::file_size(disk) / 512;
    expect(eq(static_cast<std::uint8_t>(read_at(disk, 446 + 4, 1)[0]), 0xEE)) << "a protective MBR";
    expect(eq(read_at(disk, 512, 8), "EFI PART"));
    expect(eq(read_at(disk, (total - 1) * 512, 8), "EFI PART")) << "the backup header, last";
    // The header's CRC over its 92 bytes with the field zeroed.
    auto header = read_at(disk, 512, 92);
    const auto stored = static_cast<std::uint32_t>(le(header.substr(16, 4)));
    std::fill(header.begin() + 16, header.begin() + 20, '\0');
    expect(eq(luban::subos::image::crc32(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(header.data()), 92)), stored));
    const auto entries = read_at(disk, 1024, 128 * 128);
    expect(eq(luban::subos::image::crc32(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(entries.data()), entries.size())), static_cast<std::uint32_t>(le(read_at(disk, 512 + 88, 4)))));
    expect(eq(le(entries.substr(2 * 128 + 32, 8)), starts[2])) << "the root where layout() said";
    expect(eq(entries.substr(2 * 128 + 16, 16), std::string(reinterpret_cast<const char*>(uuid.data()), 16)));
    expect(eq(read_at(disk, starts[1] * 512 + 54, 8), "FAT16   ")) << "the system partition's bytes, in place";
    expect(eq(read_at(disk, starts[2] * 512, 4), "RRRR"));
    if (have("sfdisk")) {
        auto listed = tk::run({.argv = {"/bin/sh", "-c", "sfdisk -d '" + disk.string() + "'"},
                               .env = {{"PATH", "/usr/sbin:/sbin:/usr/bin:/bin"}}});
        expect(eq(listed.exit_code, 0)) << listed.transcript();
        expect(ne(listed.out.find("uuid=" + [&] { auto s = luban::subos::image::to_string(uuid); for (auto& c : s) c = static_cast<char>(std::toupper(c)); return s; }()), std::string::npos)) << listed.out;
    }
}};

// What differs between machines is one table (the aarch64 design §4.1).
UTest LubanImage__TheMachineTableSaysWhatDiffersBetweenMachines{"LubanImage.TheMachineTableSaysWhatDiffersBetweenMachines", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DRIVE"}, clause{"LUBAN-TRY"}, [] {
    const auto* pc = luban::subos::image::arch("x86_64");
    const auto* arm = luban::subos::image::arch("aarch64");
    expect(fatal(static_cast<bool>(pc && arm)));
    expect(eq(pc->efi_loader, "BOOTX64.EFI"));
    expect(static_cast<bool>(pc->bios));
    expect(!static_cast<bool>(pc->firmware_required)) << "a PC boots on its BIOS without one";
    expect(static_cast<bool>(pc->ide_cdrom));
    expect(eq(arm->efi_loader, "BOOTAA64.EFI"));
    expect(!static_cast<bool>(arm->bios));
    expect(static_cast<bool>(arm->firmware_required)) << "virt has nothing to start without UEFI firmware";
    expect(eq(arm->machine, "virt"));
    expect(!static_cast<bool>(arm->ide_cdrom)) << "virt has no IDE: a CD is SCSI";
    expect(eq(arm->qemu, "qemu-system-aarch64"));
    expect(eq(luban::subos::image::arch("riscv64"), nullptr));
    expect(!static_cast<bool>(luban::subos::image::native_arch().name.empty()));
}};

namespace {

std::string pattern(std::size_t n, char seed) {
    std::string s(n, '\0');
    for (std::size_t i = 0; i < n; ++i) s[i] = static_cast<char>(seed + (i * 7 + i / 512) % 61);
    return s;
}

std::uint64_t be(std::string_view b) {
    std::uint64_t v = 0;
    for (auto c : b) v = (v << 8) | static_cast<std::uint8_t>(c);
    return v;
}

// An independent qcow2 v3 reader: the virtual disk's bytes at `offset`.
std::string qcow2_read(const fs::path& q, std::uint64_t offset, std::size_t n) {
    const auto header = read_at(q, 0, 104);
    const auto cluster = 1ull << be(header.substr(20, 4));
    const auto l1_at = be(header.substr(40, 8));
    std::string out;
    while (n > 0) {
        const auto c = offset / cluster, in = offset % cluster;
        const auto take = std::min<std::uint64_t>(n, cluster - in);
        const auto per_l2 = cluster / 8;
        const auto l2 = be(read_at(q, l1_at + (c / per_l2) * 8, 8)) & 0x00FFFFFFFFFFFE00ull;
        std::uint64_t data = 0;
        if (l2) data = be(read_at(q, l2 + (c % per_l2) * 8, 8)) & 0x00FFFFFFFFFFFE00ull;
        out += data ? read_at(q, data + in, take) : std::string(take, '\0');
        offset += take;
        n -= take;
    }
    return out;
}

}  // namespace

UTest LubanImage__AQcow2ReadsBackAsTheRawDiskItWasMadeFrom{"LubanImage.AQcow2ReadsBackAsTheRawDiskItWasMadeFrom", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-QCOW2"}, [] {
    auto home = tk::Home::isolated("luban-qcow2");
    const auto raw = home.root() / "disk.raw";
    // 600 MiB, sparse, data in three places -- one past the first L2 table's reach (512 MiB).
    {
        std::ofstream o(raw, std::ios::binary);
        o.seekp(600ll << 20);
        o.put('\0');
    }
    const std::vector<std::pair<std::uint64_t, std::string>> data{
        {0, pattern(70000, 'a')}, {5ull << 20, pattern(3, 'b')}, {(550ull << 20) + 12345, pattern(100000, 'c')}};
    {
        std::fstream f(raw, std::ios::binary | std::ios::in | std::ios::out);
        for (const auto& [at, bytes] : data) {
            f.seekp(static_cast<std::streamoff>(at));
            f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
    }
    const auto q = home.root() / "disk.qcow2";
    auto written = luban::subos::image::write_qcow2(raw, q);
    expect(fatal(static_cast<bool>(written))) << written.error();
    expect(eq(read_at(q, 0, 4), "QFI\xfb"));
    expect(eq(be(read_at(q, 4, 4)), 3u));
    expect(eq(be(read_at(q, 24, 8)), fs::file_size(raw))) << "the virtual size";
    expect(lt(fs::file_size(q), 2ull << 20)) << "zeros are not stored";
    for (const auto& [at, bytes] : data) expect(eq(qcow2_read(q, at, bytes.size()), bytes)) << at;
    expect(eq(qcow2_read(q, 100ull << 20, 4096), std::string(4096, '\0')));
    expect(eq(qcow2_read(q, 600ull << 20, 1), std::string(1, '\0')));
    if (have("qemu-img")) {
        auto checked = tk::run({.argv = {"/bin/sh", "-c", "qemu-img check '" + q.string() + "'"},
                                .env = {{"PATH", "/usr/local/bin:/usr/bin:/bin"}}});
        expect(eq(checked.exit_code, 0)) << checked.transcript();
    }
}};
