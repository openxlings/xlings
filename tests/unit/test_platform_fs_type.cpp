import xlings.test.support;
import std;
import xlings.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace fs = std::filesystem;
namespace tk = xlings::test;
namespace p = xlings::platform;

namespace {

// A Luban machine's mount table, as its guest kernel writes it: the root and
// the store over 9p, a virtiofs share, a bind of one, /tmp, an overlay, and a
// mount point with a space (the table escapes it as \040).
constexpr std::string_view kMachine =
    "22 1 0:21 / / rw,relatime - 9p root rw,cache=0x5,access=client,msize=512000,trans=virtio\n"
    "23 22 0:22 / /xlings ro,relatime shared:2 - 9p home ro,cache=0x5,access=client,trans=virtio\n"
    "24 22 0:23 / /usr ro,relatime - virtiofs usr ro\n"
    "25 22 0:23 /share /usr/share ro,relatime - virtiofs usr ro\n"
    "26 22 0:24 / /tmp rw,nosuid,nodev,relatime - tmpfs tmpfs rw\n"
    "27 22 0:25 / /my\\040files rw,relatime master:1 - overlay overlay rw,lowerdir=/a,upperdir=/b,workdir=/c\n"
    "28 22 0:24 / /tmp rw,relatime - ext4 /dev/vda rw\n";

// XDG_RUNTIME_DIR for one test, the previous value after.
struct RuntimeDir {
    std::optional<std::string> previous;
    explicit RuntimeDir(const fs::path& dir) {
        if (const char* v = std::getenv("XDG_RUNTIME_DIR")) previous = v;
        p::set_env_variable("XDG_RUNTIME_DIR", dir.string());
    }
    ~RuntimeDir() { p::set_env_variable("XDG_RUNTIME_DIR", previous.value_or("")); }
};

}  // namespace

UTest PlatformFsType__TheMountTableNamesTheFilesystemByItsDevice{"PlatformFsType.TheMountTableNamesTheFilesystemByItsDevice", tag{"area:platform"}, clause{"PLATFORM-FS-TYPE"}, [] {
    expect(eq(p::mount_table_type(kMachine, 0, 21), "9p"));
    expect(eq(p::mount_table_type(kMachine, 0, 22), "9p"));
    expect(eq(p::mount_table_type(kMachine, 0, 23), "virtiofs")) << "a bind of a share is the share's";
    expect(eq(p::mount_table_type(kMachine, 0, 25), "overlay")) << "optional fields before the dash are skipped";
    expect(eq(p::mount_table_type(kMachine, 0, 24), "ext4")) << "the last line of a device: a mount over another";
    expect(eq(p::mount_table_type(kMachine, 0, 99), "")) << "no line, no guess";
    expect(eq(p::mount_table_type("", 0, 21), ""));
    expect(eq(p::mount_table_type("garbage line\n1 2 0:21 / /\n", 0, 21), "")) << "a line cut short names nothing";
}};

UTest PlatformFsType__AnotherMachinesFilesystemIsRemote{"PlatformFsType.AnotherMachinesFilesystemIsRemote", tag{"area:platform"}, clause{"PLATFORM-FS-TYPE"}, [] {
    for (const auto* type : {"9p", "virtiofs", "nfs", "nfs4", "cifs", "smb3", "smbfs", "fuse", "fuse.sshfs"})
        expect(static_cast<bool>(p::remote_type(type))) << type;
    for (const auto* type : {"ext4", "xfs", "btrfs", "tmpfs", "overlay", "apfs", "NTFS", ""})
        expect(!static_cast<bool>(p::remote_type(type))) << type;
}};

UTest PlatformFsType__TheHomesFilesystemIsNamedHere{"PlatformFsType.TheHomesFilesystemIsNamedHere", tag{"area:platform"}, clause{"PLATFORM-FS-TYPE"}, [] {
    auto home = tk::Home::isolated("fs-type");
    const auto caps = p::probe_fs_caps(home.root());
    expect(!static_cast<bool>(caps.type.empty()));
    if constexpr (tk::is_linux) expect(!static_cast<bool>(caps.type.starts_with("0x"))) << "the mount table names it: " << caps.type;
}};

UTest PlatformFsType__ALocalPrivateDirectoryIsOnlyTheUsers{"PlatformFsType.ALocalPrivateDirectoryIsOnlyTheUsers", tag{"area:platform"}, clause{"PLATFORM-FS-TYPE"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "owner-only modes are POSIX's").str());
    auto home = tk::Home::isolated("fs-private");
    const auto runtime = home.root() / "runtime";
    fs::create_directories(runtime);
    fs::permissions(runtime, fs::perms::owner_all, fs::perm_options::replace);
    RuntimeDir env(runtime);
    if constexpr (tk::is_linux) {
        const auto dir = p::local_private_dir("xlings-lua/default");
        expect(eq(dir, runtime / "xlings-lua/default"));
        expect(static_cast<bool>(fs::is_directory(dir)));
        // A runtime directory others may enter is passed over.
        fs::permissions(runtime, fs::perms::owner_all | fs::perms::others_exec, fs::perm_options::replace);
        const auto next = p::local_private_dir("xlings-lua/default");
        expect(ne(next, runtime / "xlings-lua/default"));
        if (!next.empty())
            expect(eq((fs::status(next.parent_path().parent_path()).permissions() & (fs::perms::group_all | fs::perms::others_all)), fs::perms::none));
    }
}};

UTest PlatformEnvList__AnEmptyXdgListKeepsWhatItMeant{"PlatformEnvList.AnEmptyXdgListKeepsWhatItMeant", tag{"area:platform"}, clause{"PLATFORM-ENV-LIST-DEFAULT"}, [] {
    if constexpr (tk::is_windows) {
        expect(eq(p::list_default("XDG_DATA_DIRS"), ""));
        return;
    }
    expect(eq(p::list_default("XDG_DATA_DIRS"), "/usr/local/share:/usr/share"));
    expect(eq(p::list_default("XDG_CONFIG_DIRS"), "/etc/xdg"));
    expect(eq(p::list_default("LD_LIBRARY_PATH"), ""));
    expect(eq(p::prepend_to_list("XDG_DATA_DIRS", "/s/share", "", ':'), "/s/share:/usr/local/share:/usr/share"));
    expect(eq(p::prepend_to_list("XDG_DATA_DIRS", "/s/share", "/opt/share", ':'), "/s/share:/opt/share"))
        << "a value that is set is the session's";
    expect(eq(p::prepend_to_list("XDG_CONFIG_DIRS", "/s/xdg", "", ':'), "/s/xdg:/etc/xdg"));
    expect(eq(p::prepend_to_list("LD_LIBRARY_PATH", "/s/lib", "", ':'), "/s/lib"));
    expect(eq(p::prepend_to_list("LD_LIBRARY_PATH", "/s/lib", "/o/lib", ':'), "/s/lib:/o/lib"));
}};
