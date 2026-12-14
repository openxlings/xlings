// The ELF reader and writer xlings lends a hook (libxpkg's HostPorts.elf, 0.0.73): luban.okelf,
// in this process or in the worker -- which is this binary too. What patchelf was to `elfpatch`
// and to a recipe that called it, without a program to install first, a process per file, or
// the rewrite that damages Go programs (design 2026-12-14, E13).
export module xlings.core.xim.elf_port;

import std;
import mcpplibs.xpkg.executor;
import luban.okelf;

export namespace xlings::xim {

// The port: every call is one file, read or written; `edit_many` runs the files of a batch on
// the machine's cores.
mcpplibs::xpkg::ElfPort elf_port();

}  // namespace xlings::xim
