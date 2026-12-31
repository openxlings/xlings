module xlings.core.xself.config;

import std;
import xlings.core.config;
import xlings.core.view.scope;
import xlings.core.utils;
import xlings.terminal;
import nlohmann.json;
import xlings.runtime;
import xlings.i18n;

namespace xlings::xself {

int cmd_config(EventStream& stream) {
    auto& p = Config::paths();
    nlohmann::json fieldsJson = nlohmann::json::array();
    auto addField = [&](const std::string& label, const std::string& value, bool hl = false) {
        fieldsJson.push_back({{"label", label}, {"value", value}, {"highlight", hl}});
    };
    const auto shownPath = [](const std::filesystem::path& path) {
        return utils::native_path_string(path);
    };
    addField("XLINGS_HOME", shownPath(p.homeDir));
    // The selection (SPEC-010): reported here and by doctor, never repeated
    // on ordinary commands. The locator path is data, so it is not translated.
    if (p.rawHomeDir != p.homeDir)
        addField("home.json", shownPath(Config::home_locator_path(p.rawHomeDir)));
    if (!p.previousHome.empty()) addField("previous home", shownPath(p.previousHome));
    addField("XLINGS_DATA", shownPath(p.dataDir));
    addField("XLINGS_SUBOS", shownPath(p.subosDir));
    // The home's declaration (XT-3): the settings it names come before what `config` writes. A
    // file name, data like the rows above.
    if (std::error_code ec; std::filesystem::is_regular_file(view::home_declaration(p.homeDir), ec))
        addField("xlings.toml", shownPath(view::home_declaration(p.homeDir)));
    // Labels go through `tr`; the values do not. A path, a version and a
    // package name are data, and translating data is how a copied command
    // stops working.
    //
    // XLINGS_HOME / XLINGS_DATA / XLINGS_SUBOS above are environment variable
    // names -- typeable, therefore untranslated.
    const auto L = [](std::string_view key) { return std::string(i18n::tr(key)); };

    addField(L("config.active_subos"), p.activeSubos, true);
    addField(L("config.bin"), shownPath(p.binDir));

    // EVERY row shows the EFFECTIVE value, and says when it was not chosen.
    //
    // Four of these used to be printed only when explicitly configured, while
    // `ui mode` always printed what was in force. One table, two meanings --
    // and the rows that vanished are exactly the ones a user comes here to
    // check. "I never set a language" and "this command is answering in
    // English because it resolved to en" produced identical output: no row.
    //
    // `(default)` / `auto (xx)` is the marker. It costs one word and removes
    // the ambiguity entirely.
    const auto shown = [](const std::string& set, std::string_view effective) {
        if (!set.empty()) return set;
        const std::string marker(i18n::tr("config.default_marker"));
        return effective == marker ? marker : std::format("{} ({})", effective, marker);
    };

    auto mirror = Config::mirror();
    if (!mirror.empty()) addField(L("config.mirror"), mirror);

    // `auto` is a real, chosen setting -- it means "follow the system" -- so
    // it is shown with what it resolved TO. Unset is the same behaviour, and
    // reads the same way.
    const auto lang = Config::lang();
    const auto effectiveLang = i18n::language();
    addField(L("config.lang"), (lang.empty() || lang == "auto")
                                   ? std::format("auto ({})", effectiveLang)
                                   : lang);

    addField(L("config.ui_mode"), std::string(ui::to_string(ui::frontend().mode())));
    addField(L("config.theme"), shown(Config::theme(), "default"));
    if (!Config::icons().empty()) addField(L("config.icons"), Config::icons());
    if (!Config::hook_boundary().empty()) addField(L("config.hook_boundary"), Config::hook_boundary());
    addField(L("config.interactive"),
             Config::tui_interactive()
                 ? std::string(*Config::tui_interactive() ? "true" : "false")
                 : std::format("false ({})", i18n::tr("config.default_marker")));

    for (const auto& dir : Config::archives()) addField(L("config.archives"), shownPath(dir));

    auto& repos = Config::global_index_repos();
    for (auto& repo : repos) {
        addField(L("config.index_repo"), repo.name + " " + repo.url);
    }

    if (Config::has_project_config()) {
        addField(L("config.project_data"), shownPath(Config::project_data_dir()));
        auto& projectRepos = Config::project_index_repos();
        for (auto& repo : projectRepos) {
            addField(L("config.project_repo"), repo.name + " " + repo.url);
        }
    }

    // The record (interface-ndjson-v1 §7): the same settings by key, the panel rendered beside it.
    nlohmann::json record{{"home", shownPath(p.homeDir)}, {"data", shownPath(p.dataDir)},
                          {"subos_dir", shownPath(p.subosDir)}, {"active_subos", p.activeSubos},
                          {"bin", shownPath(p.binDir)}, {"mirror", mirror}, {"lang", lang},
                          {"effective_lang", std::string(effectiveLang)},
                          {"ui_mode", std::string(ui::to_string(ui::frontend().mode()))},
                          {"theme", Config::theme()}, {"index_repos", nlohmann::json::array()},
                          {"archives", nlohmann::json::array()}};
    if (!Config::icons().empty()) record["icons"] = Config::icons();
    if (!Config::hook_boundary().empty()) record["hook_boundary"] = Config::hook_boundary();
    if (Config::tui_interactive()) record["interactive"] = *Config::tui_interactive();
    for (const auto& dir : Config::archives()) record["archives"].push_back(shownPath(dir));
    for (const auto& repo : repos) record["index_repos"].push_back({{"name", repo.name}, {"url", repo.url}});
    if (Config::has_project_config()) {
        record["project_data"] = shownPath(Config::project_data_dir());
        record["project_index_repos"] = nlohmann::json::array();
        for (const auto& repo : Config::project_index_repos())
            record["project_index_repos"].push_back({{"name", repo.name}, {"url", repo.url}});
    }
    stream.emit(DataEvent{"home_config", record.dump()});

    nlohmann::json payload;
    payload["title"] = "xlings config";
    payload["fields"] = std::move(fieldsJson);
    stream.emit(DataEvent{"info_panel", payload.dump()});
    return 0;
}

}
