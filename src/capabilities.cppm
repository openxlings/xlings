export module xlings.capabilities;

import std;
import xlings.runtime.event;
import xlings.runtime.event_stream;
import xlings.runtime.capability;
import luban.runtime.cancellation;

namespace xlings::capabilities {

using capability::Capability;
using capability::CapabilitySpec;
using capability::Params;
using capability::Result;

Result exit_result(int code);

class SearchPackages : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class InstallPackages : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
    auto execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result override;
};

// The project's SubOS (XLINGS_PROJECT_DIR, XLINGS_PROJECT_SUBOS) made what its files declare, with the
// versions their locks keep; neither file is written (libxlings::install::declared).
class InstallDeclared : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
    auto execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result override;
};

// Pre-flight planning entry point. Resolves targets and emits the
// install_plan dataKind, but does not download or install anything.
// Clients use this for dry-run / "would do X" UX without committing.
class PlanInstall : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class RemovePackage : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class UpdatePackages : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class ListPackages : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class PackageInfo : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// What a target is here, without installing (design mcpp 2026-10-16 §14 X4).
class PayloadStatus : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// One configured index, into a directory the caller names (X1).
class SyncIndex : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class NetworkEndpoints : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class ProbeUrl : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The index group besides a sync (design 2026-12-18 §5.1): libxlings::index's adopt, mirror,
// set_mirror and status are the same functions (xlings.core.xim.index_state).
class AdoptIndex : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class IndexMirror : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class SetIndexMirror : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class IndexStatus : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The home group (libxlings::Home::create; xlings.core.xself.home_create).
class InitHome : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The environment group (libxlings::environment; xlings.core.environment_ops).
class EnvironmentInfo : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class PinRuntime : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The store group (libxlings::store; xlings.core.xim.store_ops and the bundle).
class DownloadPackages : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class CollectStore : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class StoreUpstreams : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class SetStoreUpstreams : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class StoreDuplicates : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};
class LinkToUpstream : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class ListVersions : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class UseVersion : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The content port's `restore` (opensubos §6.1; design 2026-12-14 D93): a scope's packages as a
// content generation, or a root generation's record, made the scope's again.
class ScopeRestore : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The home of the systems at one prefix, prepared for whoever starts programs in it (design
// 2026-12-30 D306): the record `domain`.
// A system's generations (design 2026-12-31 §3.2): the next one made and not in effect, taken, dropped, kept.
class PrepareGeneration : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
    auto execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result override;
};

class TakeGeneration : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class DropGeneration : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class KeepGeneration : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class DomainPrepare : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class SystemStatus : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// #476: the programmatic entry point for index snapshot selection.
//
// The consumer here is a program, not a person -- a build tool deciding which
// index snapshot its own version can use. It reads the list, applies ITS OWN
// compatibility rule to the `requires` blob (xlings interprets only the
// "xlings" key and carries every other one verbatim), and pins with
// `xlings index use`.
class ListIndexVersions : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class ListSubos : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params, EventStream& stream) -> Result override;
};

class ListSubosShims : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params, EventStream& stream) -> Result override;
};

class CreateSubos : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// Any `xlings subos` subcommand, its events on the stream (protocol 1.9):
// what a frontend that renders SubOS operations itself (luban) runs instead of
// the terminal command. The argv is validated against the command tree as the
// terminal's is; plumbing names (`__restore`, `__export-home`) are accepted.
class SubosCommand : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class SwitchSubos : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class RemoveSubos : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// Running commands in a sub-OS from outside it (design §12.3). The agent's
// way in: argv, no shell quoting, the command's output streamed as events,
// the exit code as the result.
class SubosExec : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
    auto execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result override;
};

class SubosStart : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class SubosStop : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The variables a sub-OS declares for the programs run in it, resolved (its
// packages' environment: GL driver and EGL vendor paths and the like).
class SubosEnv : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// A scope's variables (design 2026-12-11 §5.7): read them, or set and unset a home environment's.
class ScopeEnvs : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class SubosEvents : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// ─── Index repos ────────────────────────────────────────────

class ListRepos : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params, EventStream& stream) -> Result override;
};

class AddRepo : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class RemoveRepo : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

class Env : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params, EventStream& stream) -> Result override;
};

// The recipes `config --add-xpkg` keeps (#593): list them with their
// status against the index, remove one, clear a category.
class LocalRecipes : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// `self doctor` (#593): the scan, with the scope a command line gives it.
class SelfDoctor : public Capability {
public:
    auto spec() const -> CapabilitySpec override;
    auto execute(Params params, EventStream& stream) -> Result override;
};

// The integer exit code as a capability's result.
Result exit_result(int code);

export capability::Registry build_registry();

} // namespace xlings::capabilities
