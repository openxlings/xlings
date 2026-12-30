# Supported Platforms

**English** | [简体中文](zh/51-supported-platforms.md)

## Platforms

| Platform | Release | Packages | SubOS sandbox | Luban roots and images |
|---|---|---|---|---|
| Linux x86_64 | static (musl) | yes | openkal, bwrap, landlock, proot | yes; images boot on BIOS and UEFI |
| Linux aarch64 | static (musl) | yes | openkal, bwrap, landlock, proot | yes; images boot on UEFI |
| macOS 14+ arm64 | yes | yes | the home redirected (advisory) | in the Luban host machine (`vz`, Apple silicon) |
| Windows x86_64 | yes | yes | `%USERPROFILE%` redirected (advisory) | through the `wsl2` carrier |
| Windows aarch64 | yes (2026.12.20.1+) | those whose entry lists aarch64 | `%USERPROFILE%` redirected (advisory) | — |

An aarch64 image boots on a virtual machine (`virt`); booting aarch64 hardware
needs a kernel for it, which is not in the index yet.

## CPU architectures

| Tier | Architectures | What it means |
|---|---|---|
| first | Linux x86_64 | the client, Luban and every package of the index; CI on every pull request |
| second | Linux aarch64 | the client, Luban (without the desktop), the toolchains; native CI; the index's packages as its coverage table shows |
| single | macOS arm64, Windows x86_64 | one architecture each |
| added | Windows aarch64 (2026.12.20.1+) | the client and the packages whose entry lists aarch64; a release candidate on a Windows 11 Arm machine. A release has one `bin\xlings.exe`, the x86_64 door; on an ARM64 machine it hands every call to the package's ARM64 door, which the home's entry and its shims then are |
| target | riscv64, loongarch64, bare-metal arm and others | only as a cross-compilation target: no native client |

A home has one machine: the architecture of the xlings binary it runs. An
x86_64 xlings under emulation on an aarch64 machine installs x86_64 packages,
everything in that home x86_64. A package entry names the architectures it
ships; on one it does not list, the install is refused before the download,
naming every package of the closure that lacks it
([xpkg](specs/xpkg.md) §4.4), and what the host would run from a payload must
be of its machine ([payload rules](specs/payload-rules.md), rule M).

Adding a host architecture touches: libxpkg's architecture table (one row),
the standard loader path and the image properties of that architecture, an
xlings release build and a CI leg, the index's resource builds for it, the
base closure's assets (glibc, the GCC runtime, the toolchains), and one key
in each architecture-independent entry (a script does it). The index's
coverage table then has a column for it.

## What a machine must provide

Three layers decide where everything xlings runs comes from:

| Layer | What | Rule |
|---|---|---|
| **T0 — the operating system** | the kernel and its features (user namespaces, Landlock, seccomp, KVM); `sudo` for the one-time setup and `--system`; `apparmor_parser`; `mount` and `chown` through the elevation door; on macOS and Windows their own tools (`pbcopy`, `clip`, `wsl.exe`, `msiexec`) | the only layer that may come from the machine; xlings names what it is and why |
| **T1 — the index** | every other program and data file: bwrap, pasta, proot, curl, e2fsprogs, limine, qemu, UEFI firmware, the clipboard tools, WSL | a package of the index, for every architecture; a machine's own copy may be used, but what a missing one is told is `xlings install <package>`, never the machine's package manager |
| **T2 — in-process** | GPT, FAT, ISO 9660 and El Torito, the hybrid partition table, qcow2, tarballs, file clones | no program at all |

So a clean Linux machine needs `curl` (or a browser) to install xlings, and
nothing else for any of its features. `xlings self doctor --isolation` shows what
this machine gives and where each tool comes from.

A Linux without a glibc loader at the standard path (Alpine and other musl
distributions, without gcompat) is supported the same way: a package's hooks
there run in a worker that sees this machine as the hook otherwise would --
every directory where it is, writable as it is for you -- plus the environment's
glibc at `/lib64/ld-linux-x86-64.so.2` (`/lib/ld-linux-aarch64.so.1`), so a program
a hook downloads and starts runs as on a glibc distribution. That worker is held by openkal or by a
bwrap, both of which need user namespaces; where neither can start, the
hook runs as before, and a failure says that this machine has no such loader and
what `xlings self doctor --isolation` lacks. On a glibc distribution the hook uses
the machine's own glibc; a program that needs a newer one fails, naming both.

## Where a home can be

xlings measures the filesystem a home is on, and writes there in the way that
filesystem allows. It does not assume anything from the platform.

| Filesystem | What changes |
|---|---|
| ext4, XFS, Btrfs, tmpfs, overlay, ZFS, APFS, NTFS, ReFS | nothing: everything is native |
| NFSv3, some FUSE and SMB mounts (no atomic rename flags) | entries are published as hard links, and directories by a rename onto a free name. They are never placed over an existing entry. `xlings self doctor` says so. The openkal bundle does the same, and a program it unpacks on NFS or a cluster filesystem (Ceph, Lustre, GPFS, GFS2, OCFS2) starts, from 2026.12.21.3 |
| FAT, exFAT (no symbolic links) | not a home: making one there is refused, naming the filesystem and what to do (`XLINGS_HOME` elsewhere) |

A project is wherever its directory is. Its SubOS (`<project>/.xlings/subos/_`)
gets its packages' files as links where a link reaches the home -- a symbolic
link; on Windows a hard link, which needs the same volume -- and as recorded
copies where none does: a project on another drive than the home, or on a
filesystem without links ([derived state](specs/derived-state.md) §5).

## Versions

Releases are dated: `YYYY.M.D.N`, `N` from 1 (`.0` is reserved for a formal
release). `luban` is released with the xlings beside it, at the same version.

| What | How it is versioned |
|---|---|
| xlings and luban | the release date |
| Luban editions, policies, boot profiles | their own date; a published version's output never changes |
| packages | upstream's version; `revision` on a version when its payload or configuration changes |
| an index snapshot | its own version; it names the clients it supports ([specs/index-version-contract](specs/index-version-contract.md)) |

### Compatibility

- **`min_client`**: an edition or policy that uses a newer client's fields names
  the oldest client that understands them; an older one refuses with the upgrade
  command instead of misreading it.
- A field an older client ignores is designed so that ignoring it is safe.
- A home upgraded by `xlings self update` keeps working with what it has; repairs
  of older records are `xlings self doctor --fix`.
- Never removed in an upgrade: a SubOS's home and anything the user owns.
