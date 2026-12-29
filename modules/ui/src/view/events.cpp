// Which screen shows which event.
module xlings.ui;

import std;
import nlohmann.json;

namespace xlings::ui {

using namespace mcpplibs::cliui;

using nlohmann::json;

void show_panel_(const json& j);
void show_list_(const json& j);
void show_table_(const json& j);
void show_downloads_(const json& j);
void show_install_plan_(const json& j);
void show_install_summary_(const json& j);
void show_remove_plan_(const json& j);
void show_remove_summary_(const json& j);
void show_subos_candidates_(const json& j);
void show_subos_list_(const json& j);
void show_subos_made_(const json& j, bool forked);
void show_subos_switched_(const json& j);
void show_subos_entering_(const json& j, const Words& words);
void show_subos_already_in_(const json& j);
void show_subos_nesting_(const json& j);
void show_subos_removed_(const json& j);
void show_subos_upgrade_(const json& j);

namespace {

void show_help_(const json& j) {
    std::vector<HelpArg> args;
    for (const auto& a : j.value("args", json::array())) args.push_back({a.value("name", ""), a.value("desc", ""), a.value("required", false)});
    std::vector<HelpOpt> opts;
    for (const auto& o : j.value("opts", json::array())) opts.push_back({o.value("name", ""), o.value("desc", "")});
    print_subcommand_help(j.value("name", ""), j.value("description", ""), args, opts);
}

// A front end that greets for itself (luban: its welcome) asks for no line of ours.
bool greeted_() {
    const char* quiet = std::getenv("XLINGS_ENTER_QUIET");
    return quiet && std::string_view(quiet) == "1";
}

}  // namespace

bool show_event(const DataEvent& e, const Words& words) {
    const auto j = json::parse(e.json, nullptr, false);
    if (j.is_discarded()) return false;
    using Show = std::function<void(const json&)>;
    const std::array<std::pair<std::string_view, Show>, 20> screens{{
        {"info_panel", show_panel_},
        {"help", show_help_},
        {"tip", [](const json& d) { print_tip(d.value("message", "")); }},
        {"styled_list", show_list_},
        {"table", show_table_},
        {"download_progress", show_downloads_},
        {"install_plan", show_install_plan_},
        {"install_summary", show_install_summary_},
        {"remove_plan", show_remove_plan_},
        {"remove_summary", show_remove_summary_},
        {"subos_candidates", show_subos_candidates_},
        {"subos_list", show_subos_list_},
        {"subos_created", [](const json& d) { show_subos_made_(d, false); }},
        {"subos_forked", [](const json& d) { show_subos_made_(d, true); }},
        {"subos_switched", show_subos_switched_},
        {"subos_entering", [&](const json& d) { if (!greeted_()) show_subos_entering_(d, words); }},
        {"subos_already_in", show_subos_already_in_},
        {"subos_nesting", show_subos_nesting_},
        {"subos_removed", show_subos_removed_},
        {"subos_upgrade_plan", show_subos_upgrade_},
    }};
    const auto it = std::ranges::find(screens, e.kind, &std::pair<std::string_view, Show>::first);
    if (it == screens.end()) return false;
    it->second(j);
    return true;
}

}  // namespace xlings::ui
