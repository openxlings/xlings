// What a SubOS has of packages, and which version of each it uses (design 2026-12-29 §4): `<subos>/packages.json`.
//
//   packages     by package: the versions the SubOS has, and the one it uses
//   served_by    whose is a command, or a place below the SubOS, that several of the used packages have
//   targets      what the two do not say: a release of which a part is used, in the form of an earlier `workspace`
//   configured, host_facts, aliases   by package (docs/specs/derived-state.md)
//
// A release's commands and files are in its record, so the selection names releases, and reading it takes the records of
// the home (Members). The rest of xlings asks by target (xvm::SubosWorkspace), which is what is read and written here.
//
// COMPAT(2026.12.29.2 -> drop in 2027.7): `<subos>/.xlings.json` has the selection by target for earlier clients. It is
// written once per command (`export_selection`), and what an earlier client changed in it is taken over when it is read.
export module xlings.core.state.selection;

import std;
import nlohmann.json;
import xlings.core.state.release;
import xlings.core.xvm.types;

export namespace xlings::state {

namespace fs = std::filesystem;

// Which targets a release has, and what each of them occupies.
class Members {
public:
    struct Release {
        std::string package;
        std::string version;
        auto operator<=>(const Release&) const = default;
    };
    struct Member {
        std::string target;
        std::string key;     // the version key of the target
        std::string slot;    // `c:<command>`, or `p:<place>` below the SubOS: one of the used releases has it
        auto operator<=>(const Member&) const = default;
    };

    Members() = default;
    Members(Members&&) = default;   // its parts name each other: moved, never copied
    Members& operator=(Members&&) = default;
    explicit Members(const xvm::VersionDB& versions);
    // What is registered of a target from now on; nothing where it is gone.
    void put(const std::string& target, const xvm::VInfo* info);
    // The releases whose record is there and cannot be read, by the name of its file: what a selection says of them stays.
    void unreadable(std::set<std::string> files) { unreadable_ = std::move(files); }
    [[nodiscard]] bool unreadable(const Release& release) const;

    [[nodiscard]] const std::set<Member>* of(const Release& release) const;
    [[nodiscard]] const Release* release(const std::string& target, const std::string& key) const;

private:
    std::map<Release, std::set<Member>> releases_;
    std::map<std::string, std::map<std::string, std::pair<const Release*, std::string>>> targets_;   // of `releases_`
    std::set<std::string> unreadable_;
};

nlohmann::json encode(const xvm::SubosWorkspace& selection, const Members& members);
std::expected<xvm::SubosWorkspace, std::string> decode(const nlohmann::json& document, const Members& members);

// Where a SubOS's selection is, and the file earlier clients have it in.
fs::path selection_file(const fs::path& subos);
// The file that says what is in effect. A system's generation has its selection beside it (design 2026-12-31 D324), and
// `selection_file` says the same but while a change is made, and after one that was interrupted or only prepared:
// who changes the system reads its own, and everyone else the generation's.
fs::path selection_in_effect(const fs::path& subos);
// Said by whoever changes the system: `selection_file` is what it reads from here on, and what it starts reads too.
void changing(const fs::path& subos, bool on);
bool changing(const fs::path& subos);
inline constexpr std::string_view kWithinAnother = "XLINGS_ROUTES_TOGETHER";
// What the file says of the selection, without what it notes for earlier clients: the facts of a generation.
nlohmann::json selection_document(const fs::path& subos);
// The releases a selection names: those it has, and those it only configured.
std::set<ReleaseId> releases_in(const nlohmann::json& selection);
// Makes `selection_file` what a generation has.
void put_selection_document(const fs::path& subos, const nlohmann::json& document);

// The selection of a SubOS; nothing where the SubOS has none, an error where it cannot be read. The records are asked
// for only when it takes them.
using AskMembers = std::function<const Members&()>;
std::expected<std::optional<xvm::SubosWorkspace>, std::string> read_selection(const fs::path& subos, const AskMembers& members);
// Which of the two files is the one that cannot be read; nothing where each can, or is not there.
std::optional<fs::path> unreadable_file(const fs::path& subos);
// Written whole, in one replacement of the file. Throws where what the SubOS has cannot be read.
void write_selection(const fs::path& subos, const xvm::SubosWorkspace& selection, const Members& members);

// What the configuration of `package` left (`configured`, `host_facts`), where the rest is as it was written.
// Those facts as a value of their own -- `configured`, `host_facts`, `aliases`, each where there is any --
// and a selection given them: what a content generation keeps of them, and what a return to it puts back.
nlohmann::json facts_of(const xvm::SubosWorkspace& selection);
void give_facts(xvm::SubosWorkspace& selection, const nlohmann::json& facts);
void write_facts(const fs::path& subos, const xvm::SubosWorkspace& selection, const std::string& package);

// Every SubOS of which this process wrote a selection since, and those named: written for the clients that read the
// other file.
void export_later(const fs::path& subos);
void export_selections(const AskMembers& members);

}  // namespace xlings::state
