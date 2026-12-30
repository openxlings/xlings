export module xlings.core.home.domain_producer;
import std;
import xlings.core.home.prefix_domain;
export import xlings.core.home.domain_producer_source;

export namespace xlings::home::domain_producer {
namespace fs = std::filesystem;
using prefix_domain::Domain;
struct Scope {
    Domain domain;
    fs::path controlInstance;
    fs::path producerInstance;
    fs::path logicalInstance;
};
// Missing descriptor is a native scope; a present invalid descriptor is an error.
std::expected<std::optional<Scope>, std::string> read_scope(const fs::path& ownerHome,
                                                          std::string_view name);
// The domain of a system whose record is here and which is itself gone (its removal was cut short
// between the two, or another program removed it): what is left is the record, `remove_control`'s.
std::expected<std::optional<Scope>, std::string> record_without_system(const fs::path& ownerHome, std::string_view name);
std::expected<void, std::string> refresh_entry(const Domain& domain, const fs::path& entry);
// The domain's home made what its owner's says -- the client, where packages come from, the index and
// what was read of it -- made first, or brought up to date. It starts nothing: whoever enters the
// domain does, here (`run`) or by means of its own (the capability `domain_prepare`).
std::expected<void, std::string> prepare(const Domain& domain, const fs::path& entry);
// What a program started in the domain is given besides that home: the variables set and the names
// passed on where the caller has them, of an environment otherwise cleared, and the owner's downloads
// where both homes have the directory.
struct Surroundings {
    std::vector<std::pair<std::string, std::string>> sets;
    std::vector<std::string> passes;
    std::optional<fs::path> downloads;
};
Surroundings surroundings(const Domain& domain);
struct OutputBinding { fs::path source; fs::path guest; };
// Management maps the owner to a non-root namespace ID, including during
// construction; the native root provider creates the actual UID-0 root view.
std::expected<std::vector<std::string>, std::string> command(const Domain& domain,
    std::span<const std::string> arguments, std::optional<OutputBinding> output = std::nullopt,
    const domain_producer_source::Facade* source = nullptr, bool runtime = false);
// `lines`: the command's stdout, a line at a time, instead of this
// terminal's -- for a caller that relays what it says (an interface call).
// `limit`: how long it may run on this terminal; none for a session
// (`subos use`, `exec`, `start`, `log`: a desktop runs for days -- J69, a
// desktop ended at 30 minutes with 124).
std::expected<int, std::string> run(const Domain& domain, std::span<const std::string> arguments,
    std::optional<OutputBinding> output = std::nullopt, bool runtime = false,
    const std::function<void(std::string_view)>& lines = {},
    std::optional<std::chrono::milliseconds> limit = std::chrono::minutes(30));
std::expected<void, std::string> check_control_removal(const Scope& scope, std::string_view name);
std::expected<void, std::string> remove_control(const Scope& scope, std::string_view name);
std::expected<void, std::string> publish_scope(const Domain& domain, std::string_view name);
}
