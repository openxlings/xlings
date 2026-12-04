// A package's shell completion by protocol (design 2026-11-27 §22.3 item 8,
// libxpkg spec §7): a program built with mcpplibs.cmdline answers its own
// completion (`<program> __complete <words>`), so its four adapters depend
// only on its name and that word. The host writes them -- with the cmdline it
// links -- into the payload, where the recipe's declared `files` entries place
// them from; nothing runs the program to find out.
export module xlings.core.xim.completion_adapters;

import std;
import mcpplibs.xpkg.executor;

export namespace xlings::xim::completion_adapters {

// What one adapter is: the file in the payload and its text.
struct Adapter {
    std::filesystem::path file;
    std::string text;
};

// The adapters the operations declare by protocol, `payload` the directory an
// operation without its own bindir is relative to. An operation of another
// protocol or shell than the host knows writes nothing (libxpkg refuses an
// unknown protocol when the recipe runs).
std::vector<Adapter> declared(std::span<const mcpplibs::xpkg::XvmOp> operations,
                              const std::filesystem::path& payload);

// Writes each adapter whose file is not already that text. A payload this
// process cannot write (another home's, the system layer's) keeps the
// adapters its owner wrote; a missing one is returned, said by the caller as
// a note, never a failure of the install: completion is a convenience.
std::vector<std::filesystem::path> write(std::span<const Adapter> adapters);

}  // namespace xlings::xim::completion_adapters
