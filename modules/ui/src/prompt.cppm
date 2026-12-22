export module xlings.ui:prompt;

import std;
import :theme;

export namespace xlings::ui {

// Generic option selector with title + description pairs (inline: the rows above stay)
// Returns selected index or nullopt if cancelled
// default_idx: pre-selected item index (-1 for first)
std::optional<int>
select_option(std::string_view title,
              std::span<const std::pair<std::string, std::string>> items,
              std::string_view done_label = "",
              int default_idx = 0);

// Ask a yes/no question on the terminal.
//
// Returns nullopt when stdin ended without an answer -- distinct from `false`,
// which is somebody saying no. The question goes to stderr so it survives
// `> log`.
std::optional<bool> confirm(std::string_view message, bool defaultYes);

} // namespace xlings::ui
