// A Luban machine (Luban OS architecture design §8): the frames its host and
// agent exchange, the initramfs it starts from, and what it can start from.
import xlings.test.support;
import std;
import nlohmann.json;
import luban.subos.image;
import luban.vm;
import luban.service;
import luban.vm.protocol;
import luban.opencaps;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace proto = luban::vm::protocol;
namespace fs = std::filesystem;

UTest LubanVm__FramesSurviveAnyCutOfTheStream{"LubanVm.FramesSurviveAnyCutOfTheStream", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE"}, [] {
    std::string stream = proto::encode('D', 7, std::string("hello\0world", 11)) + proto::encode_json('R', 7, {{"rows", 40}, {"cols", 120}})
                       + proto::encode('X', 7, "{\"code\":3}");
    // Fed a byte at a time, the same three frames come out whole.
    proto::Decoder d;
    std::vector<proto::Frame> got;
    for (char ch : stream) {
        d.feed(std::string_view(&ch, 1));
        for (;;) {
            auto f = d.next();
            expect(fatal(static_cast<bool>(f))) << f.error();
            if (!*f) break;
            got.push_back(**f);
        }
    }
    expect(fatal(eq(got.size(), 3u)));
    expect(eq(got[0].type, 'D'));
    expect(eq(got[0].channel, 7u));
    expect(eq(got[0].payload, std::string("hello\0world", 11)));
    expect(eq(nlohmann::json::parse(got[1].payload)["cols"], 120));
    expect(eq(got[2].type, 'X'));
    // A length no frame has is not this protocol.
    proto::Decoder bad;
    bad.feed(std::string("D\0\0\0\1\x7f\xff\xff\xff", 9));
    expect(!static_cast<bool>(bad.next()));
}};

UTest LubanVm__AnInitramfsIsNewcWithItsTrailer{"LubanVm.AnInitramfsIsNewcWithItsTrailer", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE"}, [] {
    auto home = tk::Home::isolated("luban-cpio");
    const auto out = home.root() / "initramfs.cpio";
    const std::vector<luban::subos::image::CpioEntry> entries{
        {.path = "dev", .kind = luban::subos::image::CpioEntry::Kind::Dir, .mode = 0755},
        {.path = "init", .kind = luban::subos::image::CpioEntry::Kind::File, .data = "#!/bin/sh\n", .mode = 0755}};
    expect(fatal(static_cast<bool>(luban::subos::image::write_cpio(out, entries))));
    const auto bytes = tk::read_file(out);
    expect(static_cast<bool>(bytes.starts_with("070701")));
    expect(ne(bytes.find("init"), std::string::npos));
    expect(ne(bytes.find("TRAILER!!!"), std::string::npos));
    expect(eq(bytes.size() % 4, 0u)) << "every record is padded to four bytes";
    const std::vector<luban::subos::image::CpioEntry> absolute{{.path = "/init"}};
    expect(!static_cast<bool>(luban::subos::image::write_cpio(home.root() / "bad.cpio", absolute)));
}};

UTest LubanVm__OnlyAStaticBinaryCanBeAMachinesFirstProcess{"LubanVm.OnlyAStaticBinaryCanBeAMachinesFirstProcess", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE"}, [] {
    auto home = tk::Home::isolated("luban-static");
    tk::write_file(home.root() / "script", "#!/bin/sh\n");
    expect(!static_cast<bool>(luban::vm::is_static_elf(home.root() / "script")));
    expect(!static_cast<bool>(luban::vm::is_static_elf(home.root() / "missing")));
    if constexpr (tk::is_linux) {
        // A program this machine runs through its loader.
        if (fs::exists("/bin/sh")) expect(!static_cast<bool>(luban::vm::is_static_elf(fs::canonical("/bin/sh"))));
    }
}};

UTest LubanVm__SoundIsTheHostsPulseSocketThroughAForwardedPort{"LubanVm.SoundIsTheHostsPulseSocketThroughAForwardedPort", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-AUDIO"}, [] {
    auto home = tk::Home::isolated("luban-sound");
    const auto socket = home.root() / "pulse-native";
    tk::write_file(socket, "");
    expect(!static_cast<bool>(luban::vm::sound_forward(false, socket, "/opt/luban"))) << "no grant, no sound";
    expect(!static_cast<bool>(luban::vm::sound_forward(true, home.root() / "missing", "/opt/luban"))) << "no socket on this host";
    auto s = luban::vm::sound_forward(true, socket, "/opt/luban");
    expect(fatal(static_cast<bool>(s)));
    expect(ne(s->guestfwd.find("__pipe-unix " + socket.string()), std::string::npos)) << s->guestfwd;
    expect(eq(s->pulse_server, "tcp:10.0.2.101:4713"));
    expect(!static_cast<bool>(luban::vm::sound_forward(true, socket, "/opt/a,b/luban"))) << "qemu cannot run a path with a comma";
}};

// The host's proxy as a machine reaches it (design 2026-10-19 §27.3): the
// host's loopback is the NAT's gateway inside; NO_PROXY gets the NAT.
UTest LubanVm__TheHostsProxyIsMappedForAMachine{"LubanVm.TheHostsProxyIsMappedForAMachine", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-NETWORK-PROXY"}, [] {
    using luban::service::map_proxy_url;
    expect(eq(map_proxy_url("http://127.0.0.1:7890", "10.0.2.2"), "http://10.0.2.2:7890"));
    expect(eq(map_proxy_url("socks5h://localhost:1080", "10.0.2.2"), "socks5h://10.0.2.2:1080"));
    expect(eq(map_proxy_url("http://user:pa:ss@127.0.0.1:3128/", "10.0.2.2"), "http://user:pa:ss@10.0.2.2:3128/"));
    expect(eq(map_proxy_url("http://[::1]:8080", "10.0.2.2"), "http://10.0.2.2:8080"));
    expect(eq(map_proxy_url("http://proxy.example:3128", "10.0.2.2"), "http://proxy.example:3128")) << "a proxy elsewhere stays";
    expect(eq(map_proxy_url("http://127.5.0.1:80", "10.0.2.2"), "http://10.0.2.2:80"));
    // The variables of either case; both cases inside.
    const std::map<std::string, std::string> host{{"https_proxy", "http://127.0.0.1:7890"}, {"NO_PROXY", "corp.example"}};
    const auto in = luban::service::host_proxy_env(host, luban::service::kQemuGateway, luban::service::kQemuNat);
    expect(eq(in.at("HTTPS_PROXY"), "http://10.0.2.2:7890"));
    expect(eq(in.at("https_proxy"), "http://10.0.2.2:7890"));
    expect(eq(in.at("NO_PROXY"), "corp.example,10.0.2.0/24,localhost,127.0.0.1"));
    expect(static_cast<bool>(luban::service::host_proxy_env({}, "10.0.2.2", "10.0.2.0/24").empty())) << "no proxy on the host: none inside";
    // As it is said.
    expect(eq(luban::service::network_line(host, in), "like the host · proxy http://10.0.2.2:7890 (the host's http://127.0.0.1:7890)"));
    expect(eq(luban::service::network_line({}, {}), "like the host"));
}};

// A machine's GPU (design 2026-10-20 WuXian §7.5): virgl on this host's render
// node with the GL build of qemu, which has the device; otherwise no GPU, and
// why -- what the machine's About page and its state say.
UTest LubanVm__AMachineHasVirglOnlyWithARenderNodeAndTheGlQemu{"LubanVm.AMachineHasVirglOnlyWithARenderNodeAndTheGlQemu", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-GPU"}, [] {
    const std::optional<std::filesystem::path> node{"/dev/dri/renderD128"};
    const auto yes = luban::vm::machine_gpu(node, {}, "amdgpu");
    expect(static_cast<bool>(yes.virgl));
    expect(eq(yes.args, (std::vector<std::string>{"-device", "virtio-gpu-gl-pci", "-display", "egl-headless,rendernode=/dev/dri/renderD128"})));
    expect(eq(yes.summary, "virgl on /dev/dri/renderD128 (amdgpu)"));
    expect(eq(luban::vm::machine_gpu(node, {}).summary, "virgl on /dev/dri/renderD128"));
    const std::expected<void, std::string> absent = std::unexpected(std::string("xim:qemu-system-gl is not installed"));
    for (const auto& no : {luban::vm::machine_gpu(std::nullopt, {}), luban::vm::machine_gpu(node, absent)}) {
        expect(!static_cast<bool>(no.virgl));
        expect(eq(no.args, (std::vector<std::string>{"-display", "none"})));
        expect(static_cast<bool>(no.summary.starts_with("no GPU: "))) << no.summary;
    }
    expect(eq(luban::vm::machine_gpu(std::nullopt, absent).summary, "no GPU: this host has no render node"));
    // WSL's GPU (K14): probed, said why, and software.
    const auto wsl = luban::vm::machine_gpu(std::nullopt, {}, {}, true);
    expect(!static_cast<bool>(wsl.virgl));
    expect(ne(wsl.summary.find("/dev/dxg"), std::string::npos)) << wsl.summary;
    expect(eq(luban::vm::machine_gpu(node, absent).summary, "no GPU: xim:qemu-system-gl is not installed"));
}};

// A machine's files over virtio-fs (design 2026-10-21 §4, K6): a virtiofsd
// for each share, its socket in the machine's run directory, read-only where
// 9p is; qemu's device per share on a
// shared memfd of `-m`'s size. 9p's arguments, the way back, the same shares.
UTest LubanVm__AMachinesFilesOverVirtiofsAreADaemonAShare{"LubanVm.AMachinesFilesOverVirtiofsAreADaemonAShare", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-FILES"}, [] {
    const std::vector<luban::vm::Share> shares{{"root", "/r", false}, {"home", "/h", true}};
    const auto p = luban::vm::virtiofs_plan("/bin/virtiofsd", shares, "/run/m", "2048");
    expect(fatal(eq(p.daemons.size(), 2u)));
    expect(eq(p.daemons[0], (std::vector<std::string>{"/bin/virtiofsd", "--socket-path", "/run/m/vfs-root.sock", "--shared-dir", "/r",
                                                      "--sandbox", "namespace", "--cache", "auto"})));
    expect(eq(p.daemons[1].back(), "--readonly"));
    expect(eq(p.qemu[1], "memory-backend-memfd,id=mem,size=2048M,share=on"));
    expect(eq(luban::vm::virtiofs_plan("/v", shares, "/run/m", "4G").qemu[1], "memory-backend-memfd,id=mem,size=4G,share=on"));
    expect(ne(std::ranges::find(p.qemu, "vhost-user-fs-pci,chardev=vfs-home,tag=home"), p.qemu.end()));
    expect(ne(std::ranges::find(p.qemu, "socket,id=vfs-root,path=/run/m/vfs-root.sock"), p.qemu.end()));
    expect(eq(luban::vm::nine_p_args(shares), (std::vector<std::string>{"-virtfs", "local,path=/r,mount_tag=root,security_model=none,id=root", "-virtfs",
                                        "local,path=/h,mount_tag=home,security_model=none,readonly=on,id=home"})));
}};

UTest LubanVm__UsersOfTheirOwnHaveTheirHomesOverMappedNineP{"LubanVm.UsersOfTheirOwnHaveTheirHomesOverMappedNineP", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-USERS"}, [] {
    // Part 2 J32: alice, added with adduser, could not write her home -- the
    // share kept every file the host user's.
    auto home = tk::Home::isolated("vm-users");
    const auto etc = home.root() / "etc";
    tk::write_file(etc / "passwd", "root:x:0:0:root:/root:/bin/sh\n"
                                   "lubanoser:x:1000:1000::/home/lubanoser:/usr/bin/fish\n"
                                   "nobody:x:65534:65534::/home/nobody:/bin/false\n"
                                   "daemon:x:2:2::/home/daemon:/bin/false\n");
    tk::write_file(etc / "luban" / "login", "lubanoser\n");
    expect(!static_cast<bool>(luban::vm::users_of_their_own(etc))) << "the system's own user, and nobody's or a daemon's homes";
    tk::write_file(etc / "passwd", tk::read_file(etc / "passwd") + "alice:x:1001:1001::/home/alice:/bin/sh\n");
    expect(static_cast<bool>(luban::vm::users_of_their_own(etc)));
    // Its /home: 9p with mapped-xattr, never a virtiofsd.
    const std::vector<luban::vm::Share> shares{{"root", "/r", false}, {"userhome", "/r/home", false, true}};
    expect(eq(luban::vm::virtiofs_plan("/v", shares, "/run/m", "2048").daemons.size(), 1u));
    expect(eq(luban::vm::nine_p_args(shares)[3], "local,path=/r/home,mount_tag=userhome,security_model=mapped-xattr,id=userhome"));
}};

// A machine kernel's capabilities are read from the config beside it
// (design 2026-10-24 §7.2): the first linux-kernel-virt had no virtio-fs (J55).
UTest LubanVm__AKernelsCapabilitiesComeFromItsConfig{"LubanVm.AKernelsCapabilitiesComeFromItsConfig", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-KERNEL-CAPS"}, [] {
    const std::string first = "CONFIG_PCI=y\nCONFIG_SYSFS=y\nCONFIG_NET_9P_VIRTIO=y\nCONFIG_9P_FS=y\nCONFIG_DRM_VIRTIO_GPU=y\n"
                              "# CONFIG_FUSE_FS is not set\n";
    expect(eq(luban::vm::kernel_caps(first), (std::set<std::string>{"pci-sysfs-mmap", "virtio-9p", "virtio-gpu"})));
    const auto r3 = luban::vm::kernel_caps(first + "CONFIG_FUSE_FS=y\nCONFIG_VIRTIO_FS=y\nCONFIG_UDMABUF=y\n");
    expect(static_cast<bool>(r3.contains("virtio-fs")));
    expect(static_cast<bool>(r3.contains("udmabuf")));
    // Half of a pair is not the capability; a module (=m) is not built in.
    expect(!static_cast<bool>(luban::vm::kernel_caps("CONFIG_FUSE_FS=y\nCONFIG_VIRTIO_FS=m\n").contains("virtio-fs")));
    expect(static_cast<bool>(luban::vm::kernel_caps("").empty()));
    // Each is a registered capability (opencaps §5).
    for (const auto& c : luban::vm::kernel_caps(first + "CONFIG_FUSE_FS=y\nCONFIG_VIRTIO_FS=y\nCONFIG_UDMABUF=y\nCONFIG_VIRTIO_VSOCKETS=y\n"))
        expect(eq(luban::opencaps::known_level(c), 1)) << c;
}};

// The kernel a machine boots is its system's (§7.1): the version it declares
// (boot.virt), or the one luban config --kernel set; a system that declares
// none is told to upgrade, never given whatever kernel the home has.
UTest LubanVm__AMachinesKernelIsItsSystemsOrTheOneSet{"LubanVm.AMachinesKernelIsItsSystemsOrTheOneSet", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-KERNEL-CAPS"}, [] {
    auto home = tk::Home::isolated("vm-kernel");
    const auto root = home.root();
    auto payload = [&](std::string_view version, std::string_view config) {
        const auto dir = root / "data" / "xpkgs" / "xim-x-linux-kernel-virt" / std::string(version) / "lib" / "modules" / "6.12.112-virt";
        fs::create_directories(dir);
        tk::write_file(dir / "vmlinuz", "kernel");
        tk::write_file(dir / "config", config);
    };
    payload("6.12.112", "CONFIG_NET_9P_VIRTIO=y\nCONFIG_9P_FS=y\n");
    payload("6.12.112-r3", "CONFIG_NET_9P_VIRTIO=y\nCONFIG_9P_FS=y\nCONFIG_FUSE_FS=y\nCONFIG_VIRTIO_FS=y\n");
    fs::create_directories(root / "subos" / "box");
    tk::write_file(root / "subos" / "box" / ".xlings.json",
                   R"({"boot": {"virt": "xim:linux-kernel-virt@6.12.112-r3", "profile": "xim:luban-boot-virt@2026.10.11.1"}})");
    auto k = luban::vm::machine_kernel(root, "box");
    expect(fatal(static_cast<bool>(k))) << k.error();
    expect(eq(k->version, "6.12.112-r3"));
    expect(eq(k->ref, "xim:linux-kernel-virt@6.12.112-r3"));
    expect(!static_cast<bool>(k->overridden));
    expect(static_cast<bool>(k->caps.contains("virtio-fs")));
    // Set to the first one: it has no virtio-fs.
    expect(fatal(static_cast<bool>(luban::service::set_setting(root, "box", "kernel", "6.12.112"))));
    k = luban::vm::machine_kernel(root, "box");
    expect(fatal(static_cast<bool>(k)));
    expect(static_cast<bool>(k->overridden));
    expect(!static_cast<bool>(k->caps.contains("virtio-fs")));
    expect(static_cast<bool>(k->caps.contains("virtio-9p")));
    // A version not installed has no payload yet: the start installs it.
    expect(fatal(static_cast<bool>(luban::service::set_setting(root, "box", "kernel", "6.12.112-r9"))));
    k = luban::vm::machine_kernel(root, "box");
    expect(fatal(static_cast<bool>(k)));
    expect(static_cast<bool>(k->vmlinuz.empty()));
    expect(!static_cast<bool>(luban::service::set_setting(root, "box", "kernel", "../x")));
    expect(fatal(static_cast<bool>(luban::service::set_setting(root, "box", "kernel", "default"))));
    expect(eq(luban::vm::machine_kernel(root, "box")->version, "6.12.112-r3"));
    // Declared down its edition's chain: what it was made with says it.
    fs::create_directories(root / "subos" / "made");
    tk::write_file(root / "subos" / "made" / ".xlings.json", R"({"from": "luban:tiny@2026.10.24.1"})");
    fs::create_directories(root / "config" / "subos" / "made");
    tk::write_file(root / "config" / "subos" / "made" / "instance.json", R"({"boot": {"virt": "xim:linux-kernel-virt@6.12.112-r3"}})");
    expect(eq(luban::vm::machine_kernel(root, "made")->version, "6.12.112-r3"));
    // One that declares none.
    fs::create_directories(root / "subos" / "old");
    tk::write_file(root / "subos" / "old" / ".xlings.json", R"({"boot": {"profile": "xim:luban-boot-generic@2026.10.11.1"}})");
    const auto none = luban::vm::machine_kernel(root, "old");
    expect(fatal(!static_cast<bool>(none)));
    expect(ne(none.error().find("which kernel"), std::string::npos)) << none.error();
}};

// A virtiofsd on a host that refuses unprivileged namespaces starts without
// its sandbox from the start, not after failing once (§7.3, J56).
UTest LubanVm__AVirtiofsdWithoutNamespacesIsPlannedWithoutItsSandbox{"LubanVm.AVirtiofsdWithoutNamespacesIsPlannedWithoutItsSandbox", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-MACHINE-FILES"}, [] {
    const std::vector<luban::vm::Share> shares{{"root", "/r", false}};
    const auto p = luban::vm::virtiofs_plan("/bin/virtiofsd", shares, "/run/m", "2048", false);
    expect(fatal(eq(p.daemons.size(), 1u)));
    expect(ne(std::ranges::find(p.daemons[0], "none"), p.daemons[0].end()));
    expect(eq(std::ranges::find(p.daemons[0], "namespace"), p.daemons[0].end()));
    // The probe answers either way without failing the process.
    (void)luban::vm::unprivileged_userns();
}};
