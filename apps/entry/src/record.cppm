export module xlings.entry.record;

import std;
import mcpplibs.os;
import nlohmann.json;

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

// The program a file's name names: the name without the suffix its system gives a program
// (`suffix`: `.exe` on Windows, in any case; none elsewhere), and nothing else. A program's name
// may hold a dot (`ld.mold`, `python3.12`), so no other part of it is taken for an extension.
inline std::string program_name_of(std::string_view path, std::string_view suffix) {
    auto name = fs::path(std::string(path)).filename().string();
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    if (!suffix.empty() && name.size() > suffix.size()
        && std::ranges::equal(std::string_view(name).substr(name.size() - suffix.size()), suffix, {}, lower, lower))
        name.resize(name.size() - suffix.size());
    return name;
}

// The same for a file of the machine that runs this: what a process was started as (`argv[0]`).
inline std::string program_name_of(std::string_view path) {
    return program_name_of(path, mcpplibs::os::conventions().exe_suffix);
}

// The program a process was started as. xlings' own file is xlings under whatever extension it was
// given -- its image (`xlings.oke`), a copy a wrapper starts (`xlings.real`) -- as it was before
// names kept their dots.
inline std::string started_as(std::string_view argv0) {
    auto name = program_name_of(argv0);
    if (name.starts_with("xlings.")) name = "xlings";
    return name;
}

inline fs::path record_file(const fs::path& scope_dir, std::string_view program_name) {
    return record_dir(scope_dir) / (std::string(program_name) + ".json");
}

// Whether the image the entry loads for a name takes the entry's start words (the home, the door
// it runs under) before its arguments: xlings' own image does; any other program's image starts as
// okrun starts it, with the name it was called by and its arguments (measured: mcpp's okb answered
// `unknown command '__entry-home'` to every command its record started).
inline bool takes_entry_words(std::string_view argv0) {
    return started_as(argv0) == "xlings";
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

Basis basis_of(const fs::path& path);

inline bool fresh(const Record& r) {
    for (const auto& b : r.basis) {
        const auto now = basis_of(b.path);
        if (now.size != b.size || now.mtime != b.mtime) return false;
    }
    return true;
}

std::expected<void, std::string> write(const fs::path& file, const Record& r);

inline std::expected<Record, std::string> read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::unexpected("no record at " + file.string());
    const auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::unexpected("unreadable record " + file.string());
    return from_json(j);
}

}  // namespace xlings::entry::record
