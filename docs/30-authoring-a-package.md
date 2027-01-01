# Authoring a Package

**English** | [简体中文](zh/30-authoring-a-package.md)

A package is a recipe: a Lua file that declares what it is, where its payload
comes from for each platform and architecture (with a sha256), and what to do
after the download. The exact rules are in the
[xpkg format specification](specs/xpkg.md); this chapter is the
path from nothing to an installed package.

## A first recipe

```lua
package = {
    spec = "3",
    name = "hello",
    description = "Says hello",
    type = "package",
    archs = {"x86_64", "aarch64"},
    licenses = {"MIT"},
    programs = {"hello"},

    xpm = {
        linux = {
            strip = 1,   -- the archive holds hello-1.0.0/: drop that level
            ["latest"] = { ref = "1.0.0" },
            ["1.0.0"] = {
                url = "https://example.com/hello-1.0.0-linux-${arch}.tar.gz",
                sha256 = { x86_64 = "<sha256>", aarch64 = "<sha256>" },
            },
        },
    },
}

import("xim.libxpkg.path")
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")

function config()
    xvm.add("hello", { bindir = path.join(pkginfo.install_dir(), "bin") })
end

function uninstall()
    xvm.remove("hello")
end
```

There is no `install()`: xlings downloads the archive, checks its sha256 and
extracts it into `pkginfo.install_dir()` before any hook runs, laid out as
`strip` says. An `install()` is for what is left to adjust -- a mode, a
wrapper script, a patch.

## Try it

```bash
xlings index check ./hello.lua           # the format's rules, before anything else
xlings config --add-xpkg ./hello.lua     # into the local overlay index
xlings install hello
hello
xlings config --remove-xpkg hello
```

## What to know

- **`spec = "3"`** is the current format. Its hooks see the standard Lua that
  computes (`string`, `table`, `math`) and the modules they import --
  [the hook interface](generated/xpkg-hook-api.md): `fs`, `system`, `pkginfo`,
  `path`, `xvm`, `log` and the rest. A call is an **action** (`fs.move`,
  `fs.write`, `system.exec`: when it cannot do what it says, the hook fails
  with the action, the path and why), a **query** (`fs.is_file`,
  `system.run`), or a **declaration** for xlings to carry out (`xvm.add`).
  A failure the recipe tolerates is written with `pcall`. Recipes of spec 1
  and 2 keep working as they did; to move one, `xpkg-migrate` (libxpkg's
  `tools/`) rewrites what it can and lists the rest.
- **The download is in place before `install()`.** An archive is extracted
  into `pkginfo.install_dir()` with the entry's `strip` (`strip = 1` drops a
  top-level directory; a member the declaration does not fit fails the
  install, naming it); any other download is copied in under its name. An
  archive inside the archive is `fs.extract`'s.
- **The top level only computes**: it also runs when the recipe is merely
  read (search, an index build), so it calls no `fs`, `system` or `pkginfo`;
  what differs by platform or architecture goes in the entries or in a hook
  (`pkginfo.platform()`, `pkginfo.arch()`).
- **Every resource has a sha256, and an entry says which architectures it
  ships.** Per architecture when the files differ; a fixed URL with one
  architecture's key when there is only that one
  (`sha256 = { x86_64 = "<h>" }`); the same hash under each key when the
  bytes are the same everywhere (scripts, a jar). An architecture an entry
  does not list is refused there before the download, and what the host
  would run from a payload must be of its machine
  ([payload rules](specs/payload-rules.md), rule M). A request with no
  version, a range or `latest` is answered among the versions of the
  host's architecture (2026.12.20.1+), so a version only some architectures
  have is an entry that lists them; the recipe does not delete it on load.
- **A release for `openkal`** is a table of its own, `xpm.openkal` (2027.1.2.1+): its program is an image, started on
  every system through a runner, which the package names: `deps = { runner = "xim:okrun@>=0.10.0" }`. The entry needs no
  `format`; an install hook that is the same for the systems' releases asks `pkginfo.platform()`, and
  `system.platform()` is the machine's ([xpkg §4.10](specs/xpkg.md)).
- **`archs`** is the union of what the entries list, for search; the index
  checks it.
- **Hooks**: `config()` registers programs (`xvm.add`), libraries and
  environment -- a package that lists `programs` registers them, and a `file` a
  registration states that the payload does not hold fails the install (2027.1.2.2+);
  `uninstall()` undoes what `config()` did that xlings does not undo itself.
  A hook succeeds unless it returns `false` or raises. The payload keeps the
  recipe as it was installed, with the index libs it imports, and the removal
  runs that copy: `uninstall()` undoes what its own install did, whatever the
  index holds by then.
- **A hook writes what it is for** (2026.12.31.1+). xlings starts the hooks of a package
  so that they read the machine and use its network, and write the package's own
  directory in the store, the content of the SubOS or project they configure,
  their log and a temporary directory of their own. Where the system holds them
  ([11](11-sandbox-and-policy.md#the-hooks-of-a-package)), a write elsewhere is
  refused and the failure names the path. What was downloaded is theirs to change
  and to move, one file and a repository as well as an unpacked archive (2026.12.31.2+). `HOME` is a private copy: the
  person's files at its top are there to read, and what `config()` adds to it is
  reported and not kept. The caches and the session's directory
  (`XDG_RUNTIME_DIR`) are the start's own as well. A recipe that configures the person's own files states it:
  `hook_access = { "user" }` (the home directory, the directory the command was given
  in, their session's directory, xlings' own `config/`), or `{ "system" }` for one whose work is an
  administrator's, which is not held. A new recipe needs neither; `xvm.files`,
  `subos.env` and `system.admin_step` are how a package reaches further.
- **A file a hook needs is asked of xlings by its digest**:
  `fs.download(url, { sha256 = "<h>" })`, or a list of such, gives the paths. The
  files are fetched several at once, from the cache where they are there, from the
  other region's address where one fails, and are checked. A recipe starts no
  `curl`. What is one file of the release stays the entry's `url`, which is fetched
  before the hook runs.
- **A command's name is the whole name given to `xvm.add`**, dots included
  (`ld.mold`, `python3.12`). Of a program's file xlings takes off only the
  suffix the home's system gives a program (`.exe` on Windows).
- **A package is its `namespace` and `name`.** Without a `namespace` it is the index's own (`xim:<name>` in the
  official one), and that is what the bare name means everywhere. A package that shares its name with one of those
  states its namespace and is always named in full. When it also shares a command, it registers the command with a
  flavor -- `xvm.add("duo", { bindir = ..., flavor = "intel" })` for `intel:duo` -- so that its versions read
  `3.0.0-intel` beside `1.0.0` ([flavors](03-packages-and-versions.md#several-distributions-of-one-program-flavors-202612201)).
- **Shell completion is declared**, not written into a profile:
  `xvm.add("tool", { bindir = ..., completion = { bash = "share/completion/tool.bash", zsh = "share/completion/_tool", fish = "share/completion/tool.fish", pwsh = "share/completion/tool.ps1" } })`.
  Each file of the payload is linked where its shell looks, follows
  `xlings use` and goes with the version; xlings' profile loads them. A
  program that prints its own completion writes the files in `install()`. A
  hook never edits a shell's rc file or xlings' profile.
- **`log.warn` is for the user**: it is shown after the command's summary.
  Progress is `log.info` (shown with `-v`).
- **Dependencies** are declared per platform (`deps = { runtime = {…}, build = {…} }`).
  A bare name means the package of that name in the same index; `name@<constraint>` limits
  the version (`x@>=1 <4`, `x@^2`, `x@1.2.*`, `x@2.15.0.1`). A version may state `deps` of its
  own, which replace the platform's by field (nothing is merged). A runtime dependency may be
  written `{ "x@>=1 <4", bind = "follow" }`: the package then runs on the version the scope has
  active, within the range, and a `use` that leaves it is refused; a string is `bound`, the version
  it resolved to at install. A version that uses either states `min_client = "2026.12.14.1"` or later
  (the checker's `deps-min-client`).
- **A build dependency is found by name in every hook** (xlings 2026.12.18.1): `pkginfo.build_dep("xim:patchelf")`
  answers in `config()` as in `install()`, and never enters a product's search path. For an older client, which
  answers it in `install()` only, ask with the declared version: `build_dep(name, version)`.
- **A host driver is reached through the runtime's loader**, not through search paths written into ELF files. A
  package that links a host driver's user space states its directories in `exports.runtime.host_libdirs` and
  its `libdirs` as `{}`; the loader serves them, then the package's runtime closure, to every process by name
  ([derived state](specs/derived-state.md) §7).
- **`revision`** on a version: raise it when the payload or what `config()` does
  changes for a published version — it is the one signal an install of that version
  acts on, here and in every other scope.
- **A reinstall registers what `config()` registers now.** A revision whose
  `config()` no longer registers a program, a library or a completion takes it
  away from every machine that reinstalls (with its shim and placed files); one
  that registers something new adds it to the active version. Since xlings
  2026.12.5.3; an older client refuses the first case (`xvm-owned-group-incomplete`),
  so until the index's `requires.xlings.min` is 2026.12.5.3 a revision only adds.
- **`installed()`** answers what is on the machine before an install: a non-empty
  version string means the package is there and xlings does not run `install()`;
  anything else (`nil`, `false`, `true`, `""`) means it is not, and `install()`
  runs. Return the version, not `true`.
- A published version's resource is immutable: a new payload gets a new asset
  name and a raised revision.
- **`floor`** on a version: when the new revision fixes something every installed
  copy has, raise `floor` to it: programs that use the package, and installs that
  need it as a dependency, replace older copies. Otherwise leave it at the value it
  had: older copies stay usable, and `xlings install` of the package by its name
  brings the new packaging. The default index's check asks an entry that raises
  `revision` to state it.
- A payload has no hard links (Android and FAT refuse `link(2)`).
- **The runtime is the environment's.** A package that depends on `glibc` (or
  `musl`, or `gcc-runtime`) is bound to its environment's runtime through
  `<home>/abi/<family>`, not to the glibc it was installed with: one payload serves
  every environment, and an environment changes its runtime without rewriting it.
  A dependency on a runtime without a version is met by the runtime the environment
  already has.
- **A package can state a run-time family.** A package whose files others load
  states it, `${arch}` being the home's architecture as images have it on every
  system, `x86_64` or `aarch64` (`pkginfo.arch()` answers `arm64` on macOS):

  ```lua
  exports = { runtime = { abi = "openkal-${arch}", libdirs = { "lib/${arch}" } } }
  ```

  A home that has it holds `<home>/abi/openkal-<arch>`, its library directory
  at the pinned version, else the newest, on every system
  ([run-time families](specs/derived-state.md#9-a-homes-run-time-families)). A
  program that depends on it makes, in `install()`, a link beside its image to
  that directory, and takes the run-time's updates without being installed
  again. The directory is the one `pkginfo.resolved_dep(dep)` names:
  `libdirs[1]` where `source == "scope"` (xlings 2026.12.25.1+), else
  `lib/<arch>` of the dependency's own `install_dir`. The index's
  `xim.pkgindex.library` does this for a recipe.
- **A plugin is registered under its interface.** A plugin of an interface
  `acme::Filter` is a directory beneath the one of that name, `.` for `::`,
  named after its package and holding what the plugin needs beside it:

  ```lua
  xvm.files{ src = "lib/x86_64-openkal/shared", dst = "lib/openkal/plugins/acme.Filter/acme-blur",
             binding = "acme-blur@" .. pkginfo.version() }
  ```

  Programs find it under `XLINGS_SUBOS_LIB`, in `openkal/plugins/acme.Filter/`.
  The index's `xim.pkgindex.library` does this for a package `mcpp pack` wrote.
- **What a hook starts.** The interface does the common work itself, and starts
  nothing for it: `fs.chmod`, `fs.extract`, `fs.copy`, `fs.symlink`, `fs.list`. A
  program goes as a list (`system.exec({ program, argument })`), without a shell. A
  line of shell is run by the system's `/bin/sh`; on a Linux that has none (a root
  just made, a container of one program), the plan brings the index's `busybox`
  first, and its shell and programs serve the hook (2026.12.29.2) -- where a recipe
  it installs runs a program at all, which its text says (2027.1.2.1). Write for what
  busybox and GNU both understand, and prefer the interface.
- **What a hook runs in.** A hook sees the system its package is installed into:
  the machine in xlings' own use, the Luban host machine on Windows and macOS (a
  static xlings, busybox and the environment's runtime -- none of the machine's
  tools), a system inside it. Where that root has a glibc loader at its standard
  path (`/lib64/ld-linux-x86-64.so.2`, `/lib/ld-linux-aarch64.so.1`), a program
  the hook starts uses it; where it has none (the host machine, Alpine), xlings
  gives the hook the environment's runtime there (`<home>/abi/<family>`), so a
  program a hook downloads and starts before xlings rewrites it runs -- with
  your package's runtime dependency declared (`deps = { runtime = { "xim:glibc" } }`).
  Two things follow:
  - On a machine whose glibc is older than such a program needs, it fails, and
    the error says which glibc the hook saw. To run your own payload in a hook
    regardless, rewrite it first (`elfpatch.set_interpreter(file, loader)`) or
    start it through the environment's loader
    (`<home>/abi/<family>/ld-linux-x86-64.so.2 <program>`).
  - Prefer taking a prebuilt program's platform archive directly (esbuild, codex,
    bun) over a package manager's install script that picks one at run time.
- **Never run `sudo` in a hook.** An install nobody watches has no terminal to ask
  on. Declare the step instead, and xlings asks once after the install (or keeps it
  for `xlings self doctor --fix`):

  ```lua
  system.admin_step({"chown", "root:root", helper}, "its sandbox helper must be root's")
  ```

  (A recipe of spec 1 or 2 written for clients before libxpkg 0.0.63 probes it:
  `if system.admin_step then ... end`.) The index's static check refuses a hook
  that runs `sudo` unmarked.
- **`extensions`** carries data for another program, keyed by that program's
  registered namespace (`extensions = { luban = { tier = 2 } }`): xlings hands it
  on as written and never reads it, and changing it raises no `revision`. When
  xlings itself must understand a field, propose it for the specification
  instead (`docs/specs/xpkg.md` §3.4).
- **`host_facts`**: when `config()` generates something from the host -- links
  named for the driver version the host has loaded -- list the host files it
  reads, per platform (`host_facts = { linux = { "/sys/module/nvidia/version" } }`).
  xlings records what they held when `config()` ran and runs `config()` again when
  they change: at an install, at `xlings use`, on entering a SubOS, and in
  `xlings self doctor --fix`. Generate from the host as it is then (a glob, not a
  list of file names), so that running `config()` again is the whole repair
  (`docs/specs/xpkg.md` §3.5).

## Publishing

Check it first: `xlings index check <recipe or index>` names what the format
refuses, with the line. A client older than the format a recipe uses refuses
that package alone and says which update reads it.

To the official index: a pull request to
[openxlings/xim-pkgindex](https://github.com/openxlings/xim-pkgindex), whose
documentation covers its checks, its resource server (`xlings-res`) and its CI.
To an index of your own: [31](31-hosting-an-index.md).
