// The home group (design 2026-12-18 §5.1): a home made for a program -- the layout `xlings self init`
// makes, and the indexes and the mirror the program states -- or one that exists brought to the
// current format. The machine interface's `init_home` and libxlings::Home::create are this
// function, so the record is one.
export module xlings.core.xself.home_create;

import std;
import xlings.runtime;

export namespace xlings::xself {

// One index the home reads (`.xlings.json` `index_repos`): a name, its URL (a git URL, an artifact
// base, or a directory), and where its data and the payloads it serves live (empty: the home's).
struct IndexSeed {
    std::string name;
    std::string url;
    std::filesystem::path dir;
    std::filesystem::path store;
    std::string source;                                          // "", "auto", "artifact" or "git"
    std::vector<std::pair<std::string, std::string>> artifact;  // region ("GLOBAL", "CN") -> the published index's base
};

// Writes the indexes (when given: they become the home's configured indexes, in order; one named as
// the default index is its declared URL too) and the mirror (when given) into the configuration of
// the home at `home`, under its lock. By path: a program states them before its process reads the
// home. Whether that changed the file, or why it could not be written. One with a slip in it is mended on the way,
// as before every change: a program's home has no person to correct it, and its settings are stated here again.
// `runner`, when given: the home's entry is that runner (`runner_entry`; design 2026-12-18 X7).
std::expected<bool, std::string> seed_home_config(const std::filesystem::path& home,
                                                  std::span<const IndexSeed> indexes, std::string_view mirror,
                                                  const std::filesystem::path& runner = {});

// Lays out the process's home as `self init` does, after seed_home_config with what is given. Record
// `home_created`: `home`, `created` (whether the caller found no home there), `indexes` (the names
// stated, else the names in force).
int cmd_create_home(std::span<const IndexSeed> indexes, std::string_view mirror, bool created, EventStream& stream);

}  // namespace xlings::xself

module :private;

import nlohmann.json;
import xlings.core.config;
import xlings.core.home_config;
import xlings.core.xvm.lock;
import xlings.core.xself.init;

namespace xlings::xself {

std::expected<bool, std::string> seed_home_config(const std::filesystem::path& home,
                                                  std::span<const IndexSeed> indexes, std::string_view mirror,
                                                  const std::filesystem::path& runner) {
    auto rows = nlohmann::json::array();
    for (const auto& seed : indexes) {
        if (seed.name.empty() || seed.url.empty()) return std::unexpected("an index names itself and its URL");
        nlohmann::json row{{"name", seed.name}, {"url", seed.url}};
        if (!seed.dir.empty()) row["dir"] = seed.dir.generic_string();
        if (!seed.store.empty()) row["store"] = seed.store.generic_string();
        if (!seed.source.empty()) row["source"] = seed.source;
        if (!seed.artifact.empty()) {
            auto regions = nlohmann::json::object();
            for (const auto& [region, base] : seed.artifact) regions[region] = base;
            row["artifact"] = std::move(regions);
        }
        rows.push_back(std::move(row));
    }
    const std::string mirrorValue(mirror);
    std::error_code rec;
    const auto runnerValue = runner.empty() ? std::string{} : std::filesystem::absolute(runner, rec).lexically_normal().string();
    if (rows.empty() && mirrorValue.empty() && runnerValue.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(home, ec);
    return update_home_config(home, [&](nlohmann::json& j) {
        bool changed = false;
        if (!rows.empty() && (!j.contains("index_repos") || j["index_repos"] != rows)) {
            j["index_repos"] = rows;
            changed = true;
        }
        // The default index's URL is also the one its name declares (`xim.index-repo`): an index
        // stated under that name is the default the home reads, not a second copy of it. A URL a
        // statement wrote is marked so; a later statement without the default index takes it back,
        // and the home reads its default again. A URL a person or the installer wrote is never
        // touched.
        if (!rows.empty()) {
            const auto stated = std::ranges::find(indexes, std::string_view(Config::DEFAULT_INDEX_REPO_NAME), &IndexSeed::name);
            if (!j.contains("xim") || !j["xim"].is_object()) j["xim"] = nlohmann::json::object();
            auto& xim = j["xim"];
            if (stated != indexes.end()) {
                if (xim.value("index-repo", std::string{}) != stated->url || !xim.value("index-repo-stated", false)) {
                    xim["index-repo"] = stated->url;
                    xim["index-repo-stated"] = true;
                    changed = true;
                }
            } else if (xim.value("index-repo-stated", false)) {
                xim.erase("index-repo");
                xim.erase("index-repo-stated");
                changed = true;
            }
            if (xim.empty()) j.erase("xim");
        }
        if (!mirrorValue.empty() && j.value("mirror", std::string{}) != mirrorValue) {
            j["mirror"] = mirrorValue;
            changed = true;
        }
        if (!runnerValue.empty() && j.value("runner_entry", std::string{}) != runnerValue) {
            j["runner_entry"] = runnerValue;
            changed = true;
        }
        return changed;
    });
}

int cmd_create_home(std::span<const IndexSeed> indexes, std::string_view mirror, bool created, EventStream& stream) {
    const auto home = Config::paths().homeDir;
    auto seeded = seed_home_config(home, indexes, mirror);
    if (!seeded) {
        stream.emit(ErrorEvent{.code = indexes.empty() ? ErrorCode::Permission : ErrorCode::InvalidInput,
                               .message = seeded.error(), .recoverable = false});
        return seeded.error().starts_with("an index") ? 2 : 1;
    }
    if (*seeded) {
        if (!mirror.empty()) Config::note_home_mirror(std::string(mirror));
        Config::reload_state();
    }
    {
        auto lock = xvm::acquire_state_lock(home);
        if (!lock) {
            stream.emit(ErrorEvent{.code = ErrorCode::Permission, .message = lock.error(), .recoverable = true});
            return 1;
        }
        if (!ensure_home_layout(home)) {
            stream.emit(ErrorEvent{.code = ErrorCode::Permission,
                                   .message = std::format("{} could not be laid out as a home; the log says why", home.string()),
                                   .recoverable = false});
            return 1;
        }
    }
    auto names = nlohmann::json::array();
    if (!indexes.empty())
        for (const auto& seed : indexes) names.push_back(seed.name);
    else
        for (const auto& repo : Config::index_repos()) names.push_back(repo.name);
    stream.emit(DataEvent{"home_created", nlohmann::json{
        {"home", home.string()}, {"created", created}, {"indexes", std::move(names)}}.dump()});
    return 0;
}

}  // namespace xlings::xself
