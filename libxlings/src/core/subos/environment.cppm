export module xlings.core.subos.environment;

import std;
import nlohmann.json;
import luban.subos.boundary;
import xlings.runtime;

// An environment as it is told: who enters it, how a program in it is held -- in the three words of
// opensubos 16.3, the same on every system -- and each start, recorded where the command that made it
// is (design 2026-12-30 D293, D296, D297).
export namespace xlings::subos::environment {

namespace fs = std::filesystem;
using luban::subos::boundary::Held;

// Whether the instance's owner starts programs in it (`"enters": "owner"` of its owner file): then this
// program neither enters it nor asks whether this host could.
std::expected<bool, std::string> left_to_owner(const fs::path& home, std::string_view instance);

// The systems their owner keeps in domains of this home, by name: they have no entry in it.
std::vector<std::string> systems_kept(const fs::path& home);
// A name this home has no SubOS for and the owner of systems has a system of -- it lives in a domain of this home --
// told, with the owner's command for the same: `verb` (`rm`), or `enter` and what runs there (`xlings install jq`;
// empty: its shell). nullopt: it is no such name.
std::optional<ErrorEvent> kept_by_owner(const fs::path& home, std::string_view name, std::string_view verb, std::string_view inside = {});
// A name this home has no SubOS for, told: kept_by_owner's, to enter it; else the SubOSes there are.
ErrorEvent absent(const fs::path& home, std::string_view name, std::string_view inside = {});

// How it is held, for a person: the word, then what the kernel holds.
// `kernel, which holds its files and programs`; `agreed: nothing stops a program from leaving it`.
std::string said(const Held& held);

// Its rows in a panel (the event `info_panel`): `boundary` as `said`, then what was asked and is held
// otherwise, each marked; and the commands that give what is missing, the panel's `next`.
nlohmann::json rows(const nlohmann::json& held);
nlohmann::json remedies(const nlohmann::json& otherwise);
// One of those rows: what is not as asked, and where what helps is no command to run, that beside it.
nlohmann::json lacking(std::string_view label, const nlohmann::json& unmet);
// What holds each part of an environment on this host, as the table `--verbose` adds: `gates` as
// `self doctor --isolation --json` has them, by the names a person knows the parts by.
nlohmann::json parts(const nlohmann::json& gates);

// One program started in an environment, by this command.
struct Start {
    std::string instance;
    std::string_view kind;         // shell | command | session | joined | hook
    std::string subject;           // a hook's package
    std::string backend;           // what holds it, by its name
    std::string asked;             // the preset of its policy
    Held held;
    std::string shell;             // a hook's command lines: "system", or the package that runs them
};
// One `environment` line in this operation's journal: a successful start has one too.
void record(const Start& start);

}  // namespace xlings::subos::environment
