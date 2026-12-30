// xlings.agent.text_renderer — plain-text rendering for --agent mode.
//
// Converts DataEvent payloads to clean, unformatted text output.
// No ANSI codes, no TUI decorations, no progress bar animations.
// Designed to be easily readable by LLM agents.

module xlings.agent.text_renderer;

import std;
import nlohmann.json;
import xlings.runtime.event;

namespace xlings::agent {

void render_data_event(const DataEvent& e) {
    auto json = nlohmann::json::parse(e.json, nullptr, false);
    if (json.is_discarded()) return;

    if (e.kind == "info_panel") {
        auto title = json.value("title", "");
        if (!title.empty()) std::println("{}", title);
        auto print_fields = [](const nlohmann::json& arr) {
            if (!arr.is_array()) return;
            for (auto& f : arr) {
                // This renderer is plain text on purpose, so the amber the
                // TTY panel uses to mark a broken row cannot reach it. The
                // marker has to be a character, or an agent reading this
                // stream sees a failing graphics vendor as one more field.
                std::println("  {}{}: {}{}", f.value("alert", false) ? "! " : "",
                             f.value("label", ""), f.value("value", ""),
                             f.value("remark", "").empty() ? std::string{} : " (" + f.value("remark", "") + ")");
            }
        };
        if (json.contains("fields")) print_fields(json["fields"]);
        if (json.contains("extra_fields")) print_fields(json["extra_fields"]);
        for (const auto& c : json.value("next", nlohmann::json::array()))
            std::println("  next: {}{}", c.value("command", ""), c.value("why", "").empty() ? std::string{} : "   " + c.value("why", ""));
    }
    else if (e.kind == "tip") {
        std::println("hint: {}", json.value("message", ""));
    }
    else if (e.kind == "search_results") {
        if (json.contains("results") && json["results"].is_array()) {
            for (auto& r : json["results"]) {
                if (r.is_array() && r.size() >= 2) {
                    std::println("  {}  {}", r[0].get<std::string>(), r[1].get<std::string>());
                }
            }
        }
    }
    else if (e.kind == "table") {
        if (json.contains("headers") && json["headers"].is_array()) {
            for (auto& h : json["headers"]) {
                std::print("{}\t", h.get<std::string>());
            }
            std::println("");
        }
        if (json.contains("rows") && json["rows"].is_array()) {
            for (auto& row : json["rows"]) {
                if (row.is_array()) {
                    for (auto& cell : row) {
                        std::print("{}\t", cell.get<std::string>());
                    }
                    std::println("");
                }
            }
        }
    }
    else if (e.kind == "install_plan") {
        std::println("Install plan:");
        if (json.contains("packages") && json["packages"].is_array()) {
            for (auto& p : json["packages"]) {
                if (p.is_array() && p.size() >= 2) {
                    std::println("  {} {}", p[0].get<std::string>(), p[1].get<std::string>());
                }
            }
        }
    }
    else if (e.kind == "install_summary") {
        auto ok = json.value("success", 0);
        auto fail = json.value("failed", 0);
        auto refused = json.value("refused", 0);
        std::string line = std::format("Install complete: {} succeeded", ok);
        if (fail > 0) line += std::format(", {} failed", fail);
        if (refused > 0) line += std::format(", {} refused", refused);
        std::println("{}", line);
    }
    // Where a command landed, what it wrote into the declaration and the lock: always said to an agent
    // (design 2026-12-15 D119), a field a line, with the labels as fixed words.
    else if (e.kind == "declaration") {
        if (const auto scope = json.find("scope"); scope != json.end() && scope->is_object())
            std::println("scope: {}", scope->value("label", std::string()));
        if (const auto d = json.find("declared"); d != json.end() && d->is_array() && !d->empty()) {
            for (const auto& entry : *d) {
                const auto change = entry.value("change", std::string());
                const auto key = entry.value("key", std::string());
                const auto value = entry.value("value", std::string());
                const auto before = entry.value("before", std::string());
                if (change == "remove")
                    std::println("declared: {}  {} removed (was \"{}\")", entry.value("file", std::string()), key, value);
                else
                    std::println("declared: {}  {} = \"{}\"{}", entry.value("file", std::string()), key, value,
                                 change == "none" ? "  (unchanged)" : change == "set" ? std::format("  (was \"{}\")", before) : std::string());
            }
        } else if (const auto d2 = json.find("declared"); d2 != json.end() && d2->is_array()) {
            std::println("declared: unchanged");
        } else {
            std::println("declared: no");
        }
        if (const auto l = json.find("lock"); l != json.end() && l->is_object())
            std::println("locked: {}  +{} -{} ~{}", l->value("file", std::string()), l->value("added", 0),
                         l->value("removed", 0), l->value("changed", 0));
    }
    else if (e.kind == "remove_plan") {
        std::println("Remove: {} {} (subos: {})",
            json.value("name", ""), json.value("version", ""), json.value("subos", ""));
    }
    else if (e.kind == "remove_summary") {
        auto name = json.value("name", json.value("target", ""));
        // Same distinction the TUI makes: a detach is not a removal, and an
        // agent reading this must not conclude the payload is gone (#443).
        if (json.value("detached", false)) {
            std::string others;
            if (json.contains("pinned_by") && json["pinned_by"].is_array()) {
                for (auto& n : json["pinned_by"]) {
                    if (!n.is_string()) continue;
                    if (!others.empty()) others += ", ";
                    others += n.get<std::string>();
                }
            }
            std::println("Detached: {} {} (subos: {}); payload kept, still used by {}",
                name, json.value("version", ""), json.value("subos", ""),
                others.empty() ? std::string("another subos") : others);
        } else {
            std::println("Removed: {} {} (subos: {})",
                name, json.value("version", ""), json.value("subos", ""));
        }
    }
    else if (e.kind == "styled_list") {
        auto title = json.value("title", "");
        if (!title.empty()) std::println("{}", title);
        if (json.contains("items") && json["items"].is_array()) {
            int idx = 1;
            bool numbered = json.value("numbered", false);
            for (auto& item : json["items"]) {
                if (item.is_array() && item.size() >= 2) {
                    // The status qualifier goes next to the name, not at the
                    // end of the line: an agent reading this transcript must
                    // not be able to attribute `inactive` to the description.
                    std::string status = item.size() >= 3
                        ? item[2].get<std::string>() : std::string{};
                    if (!status.empty()) status = " [" + status + "]";
                    if (numbered) {
                        std::println("  {}. {}{} {}", idx++, item[0].get<std::string>(), status, item[1].get<std::string>());
                    } else {
                        std::println("  {}{} {}", item[0].get<std::string>(), status, item[1].get<std::string>());
                    }
                } else if (item.is_string()) {
                    if (numbered) {
                        std::println("  {}. {}", idx++, item.get<std::string>());
                    } else {
                        std::println("  {}", item.get<std::string>());
                    }
                }
            }
        }
    }
    else if (e.kind == "subos_candidates") {
        if (json.value("auto_selected", false)) {
            std::println("Resolved subos: {} -> {}",
                json.value("query", ""), json.value("selected", ""));
        } else if (json.contains("candidates")
                   && json["candidates"].is_array()) {
            for (auto& candidate : json["candidates"]) {
                auto name = candidate.value("name", "");
                auto active = candidate.value("active", false);
                std::println("  {}{}", name, active ? " (active)" : "");
            }
        }
        auto hint = json.value("hint", "");
        if (!hint.empty()) std::println("{}", hint);
    }
    else if (e.kind == "subos_list") {
        if (json.contains("entries") && json["entries"].is_array()) {
            for (auto& s : json["entries"]) {
                auto name = s.value("name", "");
                auto active = s.value("active", false);
                // Was `pkgCount` printed as "packages" while counting FILES
                // in the bin directory -- a routing-table size wearing a
                // package count's label. Both numbers are carried now.
                auto commands = s.value("commands", s.value("pkgCount", 0));
                auto packages = s.value("packages", -1);
                if (packages >= 0) {
                    std::println("  {}{} ({} commands, {} packages)",
                        name, active ? " (active)" : "", commands, packages);
                } else {
                    std::println("  {}{} ({} commands)",
                        name, active ? " (active)" : "", commands);
                }
            }
        }
        if (const auto project = json.find("project"); project != json.end() && project->is_object())
            for (const auto& v : (*project)["variants"])
                std::println("  {}{} (SubOS of project {}, {})", v.value("name", ""), v.value("active", false) ? " (active)" : "",
                             project->value("name", ""), v.value("file", ""));
    }
    else if (e.kind == "subos_created") {
        std::println("{} subos: {} ({})",
            json.value("adopted", false) ? "Adopted" : "Created",
            json.value("name", ""), json.value("dir", ""));
    }
    else if (e.kind == "subos_switched") {
        std::println("Switched to subos: {}", json.value("name", ""));
    }
    else if (e.kind == "subos_entering") {
        std::println("Entering subos: {}", json.value("name", ""));
    }
    else if (e.kind == "subos_already_in") {
        std::println("Already in subos: {}", json.value("name", ""));
    }
    else if (e.kind == "subos_nesting") {
        std::println("Nesting subos: {} -> {}",
            json.value("from", ""), json.value("to", ""));
    }
    else if (e.kind == "subos_removed") {
        std::println("Removed subos: {}", json.value("name", ""));
    }
    else if (e.kind == "help") {
        auto name = json.value("name", "");
        auto desc = json.value("description", "");
        if (!name.empty()) std::println("  xlings {}", name);
        if (!desc.empty()) std::println("  {}", desc);
        if (json.contains("args") && json["args"].is_array()) {
            for (auto& a : json["args"]) {
                std::println("    {} — {}", a.value("name", ""), a.value("desc", ""));
            }
        }
        if (json.contains("opts") && json["opts"].is_array()) {
            for (auto& o : json["opts"]) {
                std::println("    {} — {}", o.value("name", ""), o.value("desc", ""));
            }
        }
    }
    // download_progress, system_info, env, repo_list, subos_shims,
    // install_targets: these are either noisy (progress), already covered by
    // info_panel, or a structured duplicate of the plan and the summary.
    // Skip silently — the log messages carry the essential info.
}

}
