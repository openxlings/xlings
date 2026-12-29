// Archives extracted before the home is locked (design 2026-12-29 D273).
//
// An archive is extracted as soon as it is here, while others are still fetched, into a directory of its own below
// `<data>/incoming/`: on the file system of the store, so that what was extracted is moved to its place, and outside the
// store, so that no client takes it for a payload. A full disk or a damaged archive is met before the home is locked,
// and other commands of the home do not wait for it.
export module xlings.core.xim.unpack;

import std;
import luban.platform;
import xlings.core.xim.extract;

export namespace xlings::xim {

struct Unpacked {
    std::filesystem::path directory;                               // its own, to be moved whole
    std::expected<std::filesystem::path, ExtractError> root;       // where the archive's content begins in it
};

// The extractions of one command. What is not taken goes with it; what a killed command left goes with the next one.
class Unpacking {
public:
    Unpacking();
    ~Unpacking();
    Unpacking(const Unpacking&) = delete;
    Unpacking& operator=(const Unpacking&) = delete;

    // From any thread; no more than four at once. `incoming` is the directory of the store's file system.
    Unpacked unpack(const std::filesystem::path& incoming, const std::string& name, const std::filesystem::path& archive,
                    const ExtractOptions& options);

private:
    struct Place {
        std::filesystem::path directory;
        luban::platform::FileLock lock;   // held while this command runs: who can take it knows that it does not
    };
    std::filesystem::path place_(const std::filesystem::path& incoming);

    std::mutex mutex_;
    std::map<std::filesystem::path, Place> places_;
    std::counting_semaphore<4> slots_;
};

}  // namespace xlings::xim
