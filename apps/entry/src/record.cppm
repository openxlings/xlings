export module xlings.entry.record;

import std;
import nlohmann.json;
import mcpplibs.os;

// A scope's shim records (design 2026-12-14 E7, supplement six D100/N1): beside a scope's shim
// directory (`<scope>/bin`), one JSON file per program name (`<scope>/shim-records/<name>.json`).
// The native entry reads one record to start a program without loading xlings' database; a record
// that is missing, marked `fallback`, or whose basis files changed hands the call to the full
// xlings image.
export namespace xlings::entry::record {

namespace fs = std::filesystem;

struct EnvOp {
    std::string name;
    std::string value;
    std::string op;      // "set" | "prepend"
    std::string source;  // "program" | "package" | "user"
};

struct Basis {
    std::string path;
    std::int64_t size { -1 };   // -1: the file was absent when the record was written
    std::int64_t mtime { std::numeric_limits<std::int64_t>::min() };
};

struct Record {
    std::string name;
    std::string file;              // native program file, or the image/okb for format ok
    std::string format;            // "native" | "ok"
    std::vector<std::string> run;  // [] native, ["@in-process"] ok in the entry, or the runner argv
    std::vector<std::string> path_prefix;  // directories put in front of PATH, in order
    std::vector<EnvOp> envs;
    std::vector<Basis> basis;
    bool fallback { false };
};

// The scope's record directory: `<scope>/shim-records`, beside `<scope>/bin`.
inline fs::path record_dir(const fs::path& scope_dir) { return scope_dir / "shim-records"; }

// `name` without an executable suffix (`gcc.exe` -> `gcc`).
inline std::string program_name_of(std::string_view file_name) {
    auto p = fs::path(std::string(file_name)).stem().string();
    return p;
}

inline fs::path record_file(const fs::path& scope_dir, std::string_view program_name) {
    return record_dir(scope_dir) / (std::string(program_name) + ".json");
}

inline nlohmann::json to_json(const Record& r) {
    nlohmann::json j = nlohmann::json::object();
    j["name"] = r.name;
    j["file"] = r.file;
    j["format"] = r.format;
    j["run"] = r.run;
    j["path_prefix"] = r.path_prefix;
    nlohmann::json envs = nlohmann::json::array();
    for (const auto& e : r.envs) envs.push_back(nlohmann::json{{"name", e.name}, {"value", e.value}, {"op", e.op}, {"source", e.source}});
    j["envs"] = std::move(envs);
    nlohmann::json basis = nlohmann::json::array();
    for (const auto& b : r.basis) basis.push_back(nlohmann::json::array({b.path, b.size, b.mtime}));
    j["basis"] = std::move(basis);
    j["fallback"] = r.fallback;
    return j;
}

inline Record from_json(const nlohmann::json& j) {
    Record r;
    if (!j.is_object()) return r;
    r.name = j.value("name", std::string{});
    r.file = j.value("file", std::string{});
    r.format = j.value("format", std::string{});
    r.fallback = j.value("fallback", false);
    for (const auto& x : j.value("run", nlohmann::json::array()))
        if (x.is_string()) r.run.push_back(x.get<std::string>());
    for (const auto& x : j.value("path_prefix", nlohmann::json::array()))
        if (x.is_string()) r.path_prefix.push_back(x.get<std::string>());
    for (const auto& x : j.value("envs", nlohmann::json::array())) {
        if (!x.is_object()) continue;
        r.envs.push_back({x.value("name", std::string{}), x.value("value", std::string{}),
                          x.value("op", std::string{"set"}), x.value("source", std::string{"user"})});
    }
    for (const auto& x : j.value("basis", nlohmann::json::array())) {
        if (!x.is_array() || x.size() < 3 || !x[0].is_string()) continue;
        Basis b;
        b.path = x[0].get<std::string>();
        b.size = x[1].is_number() ? x[1].get<std::int64_t>() : -1;
        b.mtime = x[2].is_number() ? x[2].get<std::int64_t>() : std::numeric_limits<std::int64_t>::min();
        r.basis.push_back(std::move(b));
    }
    return r;
}

inline Basis basis_of(const fs::path& path) {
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

inline bool fresh(const Record& r) {
    for (const auto& b : r.basis) {
        const auto now = basis_of(b.path);
        if (now.size != b.size || now.mtime != b.mtime) return false;
    }
    return true;
}

inline std::expected<void, std::string> write(const fs::path& file, const Record& r) {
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
    fs::rename(staged, file, ec);
    if (ec) {
        fs::remove(staged, ec);
        return std::unexpected("cannot publish " + file.string());
    }
    return {};
}

inline std::expected<Record, std::string> read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::unexpected("no record at " + file.string());
    const auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::unexpected("unreadable record " + file.string());
    return from_json(j);
}

}  // namespace xlings::entry::record
