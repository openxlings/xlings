module xlings.entry.record;

import std;
import mcpplibs.os;

namespace xlings::entry::record {

Basis basis_of(const fs::path& path) {
    Basis b;
    b.path = path.string();
    // The kernel's own size and modification time: std::filesystem's file_clock epoch differs
    // between the native entry's C++ library and the image's, while records cross both (N1).
    const auto st = mcpplibs::os::fs::stamp_of(path);
    if (!st) return b;
    b.size = static_cast<std::int64_t>(st->size);
    b.mtime = static_cast<std::int64_t>(st->modified_ns);
    return b;
}

std::expected<void, std::string> write(const fs::path& file, const Record& r) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return std::unexpected("cannot create " + file.parent_path().string() + ": " + ec.message());
    const auto text = to_json(r).dump(2) + "\n";
    const auto staged = fs::path(file.string() + ".tmp");
    {
        std::ofstream out(staged, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected("cannot write " + staged.string());
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return std::unexpected("cannot write " + staged.string());
    }
    if (!mcpplibs::os::fs::rename(staged, file, true)) {
        fs::remove(staged, ec);
        return std::unexpected("cannot publish " + file.string());
    }
    return {};
}

}  // namespace xlings::entry::record
