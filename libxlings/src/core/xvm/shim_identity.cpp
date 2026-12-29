module xlings.core.xvm.shim_identity;

import std;

import luban.platform;
import xlings.entry.resolve;

namespace xlings::xvm {

namespace {

// COMPAT(2026.9 → drop in 2027.3): builds before an entry stated itself.
//
// The error text `create_shim` had until 2026.12.22.2, byte for byte. Measured
// present in 0.4.40, 0.4.68, 2026.9.20.1, 2026.9.26.1 and 2026.9.26.2. It is
// the only thing a legacy build can be recognised by: those builds carry no
// statement, and the payload a hash could be compared against may already have
// been collected. After the drop date such a file is Foreign, which is the
// safe direction to be wrong in.
std::string legacy_fingerprint() { return std::format("[{}:self]: failed to create shim", "xlings"); }

// No xlings build is anywhere near this size, so a larger file is provably
// not one -- a bound, not a heuristic. It keeps a user's large binary in a bin
// directory from being read end to end on every rebuild.
constexpr std::uintmax_t kMaxXlingsBuildSize = 256ull * 1024 * 1024;

// Read in pieces of at most a megabyte; a small file (the host's bwrap, asked about at every entry of a sandbox) does not
// pay for clearing one.
std::vector<char> pieces_for(std::uintmax_t size) { return std::vector<char>(std::min<std::uintmax_t>(size, 1u << 20)); }

} // namespace

std::string multicall_statement() { return std::format("{}:multicall-shim:abi=1:caps=handoff:f615c0de", "xlings"); }

// Every door serves the first loader protocol and says so.
std::string door_statement() { return std::format("XLINGS_DOOR_{}", "LOADER_V1"); }

ShimClassifier::ShimClassifier(fs::path entryBinary, std::vector<fs::path> formerEntries)
    : entry_(std::move(entryBinary)), formers_(std::move(formerEntries)) {
    entryId_ = luban::platform::file_identity(entry_);
    std::error_code ec;
    if (entryId_) {
        entrySize_ = fs::file_size(entry_, ec);
        if (ec) entrySize_ = 0;
    }
}

std::optional<EntryKind>
ShimClassifier::kind_of_(const fs::path& path, const luban::platform::FileIdentity& id) {
    if (auto it = kind_.find(id); it != kind_.end()) return it->second;

    const auto remember = [&](std::optional<EntryKind> kind) { return kind_[id] = kind; };

    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) return remember(std::nullopt);
    if (size > kMaxXlingsBuildSize) return remember(EntryKind::None);

    std::ifstream in(path, std::ios::binary);
    if (!in) return remember(std::nullopt);

    const auto multicall = multicall_statement(), doors = door_statement(), older = legacy_fingerprint();
    // A needle can straddle two reads; keep the tail of the previous chunk.
    const std::size_t overlap =
        std::max({multicall.size(), doors.size(), older.size()}) - 1;
    std::string buf;
    std::string carry;
    bool marked = false, door = false, legacy = false;
    auto chunk = pieces_for(size);
    while (in && !marked) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) break;
        buf.assign(carry);
        buf.append(chunk.data(), got);
        const std::string_view view(buf);
        marked = view.contains(multicall);
        door = door || view.contains(doors);
        legacy = legacy || view.contains(older);
        carry.assign(buf.size() > overlap
                         ? view.substr(buf.size() - overlap)
                         : view);
    }
    if (in.bad()) return remember(std::nullopt);
    // The door carries the program's marker too, and a program before 2026.12.23.1 the words of the door's protocol:
    // which of the two a marked file is, the release it states as a door says.
    if (marked) return remember(xlings::entry::resolve::door_build_of(path).empty() ? EntryKind::Program : EntryKind::Door);
    return remember(door ? EntryKind::Door : legacy ? EntryKind::Legacy : EntryKind::None);
}

bool ShimClassifier::same_bytes_as_entry_(const fs::path& path,
                                          const luban::platform::FileIdentity& id) {
    if (auto it = sameAsEntry_.find(id); it != sameAsEntry_.end()) {
        return it->second;
    }
    bool same = false;
    std::error_code ec;
    if (entryId_ && fs::file_size(path, ec) == entrySize_ && !ec) {
        same = same_bytes(path, entry_);
    }
    sameAsEntry_[id] = same;
    return same;
}

ShimIdentity ShimClassifier::classify(const fs::path& path) {
    std::error_code ec;
    const auto st = fs::symlink_status(path, ec);
    if (ec) return { .state = ShimState::Unknown };

    if (fs::is_symlink(st)) {
        // POSIX shims. Ours when it reaches the entry -- including a dangling
        // link whose target is the entry's path, which is what a shim looks
        // like mid-`self update` while that path is momentarily gone.
        std::error_code eec;
        if (fs::equivalent(path, entry_, eec) && !eec) {
            return { .state = ShimState::Current };
        }
        std::error_code rec;
        auto target = fs::read_symlink(path, rec);
        if (rec) return { .state = ShimState::Unknown };
        auto resolved = target.is_absolute() ? target
                                             : path.parent_path() / target;
        std::error_code nec;
        auto a = fs::weakly_canonical(resolved, nec);
        std::error_code bec;
        auto b = fs::weakly_canonical(entry_, bec);
        if (!nec && !bec && a == b) return { .state = ShimState::Current };
        // A link to an entry the home had before, there or gone: written by this home.
        for (const auto& former : formers_) {
            std::error_code fec;
            auto f = fs::weakly_canonical(former, fec);
            if (!nec && !fec && a == f) return { .state = ShimState::Stale };
        }
        // A symlink to anything else is not a shim this home wrote, whatever
        // it resolves to.
        return { .state = ShimState::Foreign };
    }

    if (!fs::is_regular_file(st)) return { .state = ShimState::Foreign };

    const auto id = luban::platform::file_identity(path);
    if (!id) return { .state = ShimState::Unknown };
    if (entryId_ && *id == *entryId_) return { .state = ShimState::Current };

    // A byte-identical copy of the entry is current: that is what
    // `create_shim` writes where hard links are unavailable, and calling it
    // stale would make every rebuild rewrite it forever.
    if (same_bytes_as_entry_(path, *id)) return { .state = ShimState::Current };
    // A copy of an entry the home had before (a system that makes no link copies the runner):
    // written by this home, and stale.
    for (const auto& former : formers_)
        if (same_bytes(path, former)) return { .state = ShimState::Stale };

    const auto kind = kind_of_(path, *id);
    if (!kind) return { .state = ShimState::Unknown };
    if (*kind == EntryKind::None) return { .state = ShimState::Foreign };
    return { .state = ShimState::Stale, .kind = *kind };
}

bool same_bytes(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    const auto sa = fs::file_size(a, ec);
    if (ec) return false;
    const auto sb = fs::file_size(b, ec);
    if (ec || sa != sb) return false;

    std::ifstream ia(a, std::ios::binary);
    std::ifstream ib(b, std::ios::binary);
    if (!ia || !ib) return false;
    auto ba = pieces_for(sa), bb = pieces_for(sb);
    while (ia && ib && !ba.empty()) {
        ia.read(ba.data(), static_cast<std::streamsize>(ba.size()));
        ib.read(bb.data(), static_cast<std::streamsize>(bb.size()));
        const auto na = ia.gcount();
        const auto nb = ib.gcount();
        if (na != nb) return false;
        if (na == 0) break;
        if (!std::equal(ba.begin(), ba.begin() + na, bb.begin())) return false;
    }
    return !ia.bad() && !ib.bad();
}

} // namespace xlings::xvm
