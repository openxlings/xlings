---
name: xlings-subos-new
description: Use when creating a SubOS: empty, forked from another, bound to a runtime, sandboxed, or built from an offline directory.
---

# xlings subos new

Creates a SubOS: its own active versions, shims and home directory. It becomes
current only with `subos use`.

## Examples

```
xlings subos new work
xlings subos new --project
xlings subos new ci --project
xlings subos new box --sandbox=private
xlings subos new fork --from work
xlings subos new fork --from work --dry-run
xlings subos new big --storage image --image-size 8G
xlings subos new old --runtime glibc@2.39
xlings subos new net --proxy socks5h://127.0.0.1:1080
xlings subos new site --offline-from ./bundle
```

## Options

- `--project [dir]` makes the directory (or `dir`) a project: it writes an `xlings.toml` with the project's name
  and an empty `[dependencies]`, and refuses a directory that is a project already. With a name
  (`new ci --project`) it writes `xlings.ci.toml`, a SubOS of the project beside its default, built on `xlings.toml`
  (which must be there); `install --subos ci` fills it and `subos use ci` enters it.
- `--sandbox [preset]` declares its isolation once: `dev` (the default), `private` or `locked`.
- `--storage <mode>` is `shared`, `tmpfs` or `image`; `--image-size <size>` sizes an image.
- `--from <source>` forks a SubOS or a template; `--dry-run` with it says what it would be made of (each
  layer, its index, its manifest) and makes nothing.
- `--offline-from <dir>` makes it from the payloads and index under `<dir>` (`payloads`, `index`) first, with no
  network for what they hold. `<dir>` holds them itself: `payloads/<package>/<version>` and `index/<name>` are
  directories, and one that is a link is refused before anything is made (`cp -rL` makes a copy with the content).
- `--runtime <spec>` binds a runtime (`glibc@2.44`).
- `--proxy <url>` sends its network through that SOCKS5h proxy from its first entry.
- `--domain <home>` builds a rootfs at that logical home prefix in an owned namespace;
  `--domain-if-possible <home>` does so where this host can, else in this home's prefix, said once.
- `--carrier <name>` is where it runs: `local`, `wsl2` (Windows) or `vz` (macOS); `--abi <abi>` is `native`
  (this machine's programs) or `linux`.
- `--rootfs` makes a root; with `--owner <json>`, the owner file its owner wrote, placed before the template's
  packages. A Luban root is made by `luban new`.

## Reads, writes, network

Writes the home. No network unless a template or a runtime has to be fetched.

## Related

`subos use` (enter it), `subos config` (its policy), `subos list`, `subos remove`.
