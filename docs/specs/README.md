# Specifications

Formats, protocols and their rules, for someone implementing against them: index
authors, agent and tool authors. Each specification says at its top whether it is
in force, since which version, and where it is implemented; additions are marked
with the client version that reads them. The chapters explain how to use these;
the specifications say exactly what is accepted.

Specifications are in English only.

| Specification | What it governs |
|---|---|
| [The xpkg format](xpkg.md) | a package recipe: `spec`, the package table, the platform–version matrix and architectures, landing, hooks and their environment, declarations, the index's declarations, the checker. A byte copy of libxpkg's `docs/spec/xpkg.md` of the version xlings builds with |
| [Payload rules](payload-rules.md) | what an installed payload may contain (rules A, B, D, E, M, P), where each is enforced, and the index's check `xlings __payload-check` |
| [xpkg resource resolution](xpkg-resource-resolution.md) | how a recipe's resources resolve to a URL, a mirror and a sha256 |
| [`.xlings.json`](xlings-json.md) | the configuration file of a home, a project and a SubOS workspace |
| [`xlings.lock`](xlings-lock.md) | what an environment's declaration resolved to on each platform: the versions, the index, the archive checksums |
| [`xlings.toml`](xlings-toml.md) | what a person declares for a project, the home or an environment: `[subos]`, `[dependencies]`, `[envs]`, `[policy]`, `[runners]`, `[bindings]`, `[[index]]`, `[xlings]`; the mapping from a project's `.xlings.json` |
| [Bundles](bundle.md) | a directory of archives and index snapshots for a machine without a network: `bundle.toml`, `download --to`, `install --from` |
| [NDJSON interface v1](interface-ndjson-v1.md) | `xlings interface`: transport, events, capabilities, errors |
| [Diagnostics](diagnostics.md) | how a problem is reported: one marker, its evidence and its way out; severities and stable codes |
| [Terminal output](terminal-output.md) | what a person sees and what everything else gets: the two destinations, blocks, width and breaking, icons, the region that is drawn again |
| [Themes](themes.md) | colour themes: nine role slots, the icon set, the file format, failure behaviour |
| [Index distribution](index-distribution.md) | how an index reaches a machine: artefacts, pointers, regions, bounds, self-hosting |
| [Index version contract](index-version-contract.md) | how a snapshot declares the clients it needs, and how clients are routed |
| [Operation journal](operation-journal.md) | what a command did: one file per operation, its lines, the trace its processes share, what is never written |
| [Upgrade and compatibility](upgrade-and-compatibility.md) | failure domains, the upgrade a new client runs by itself, what an older client does with newer state, releases, the starting points of an upgrade |
| [Self update](self-update.md) | the home's selection of xlings, which version the entry runs and its moving forward, `self update`'s steps, notices and advisories |
| [Derived state](derived-state.md) | state derived from a fact carries it and is checked where it is used: removal and repair, host facts, the recipe a payload keeps, the shell profile |
| [libxlings](libxlings.md) | xlings as a library: the two views of the project, the rules of the interface, the public modules, errors and compatibility |
| [Release records](release-records.md) | what a home has installed: a record per release, a selection per SubOS, how a change is written and completed, what earlier clients read |
| [Store roots](store-roots.md) | what the store's collection counts as a reference, and the roots another program registers |

The command reference is generated from the command tree:
[xlings](../generated/command-reference.md),
[luban](https://github.com/luban-os/luban/blob/main/docs/generated/luban-command-reference.md). The hook interface's
reference is generated from libxpkg's interface manifest:
[xpkg hook API](../generated/xpkg-hook-api.md). The diagnostic codes are generated from the code
table: [diagnostic codes](../generated/diagnostic-codes.md). The inventory of what libxlings exports is generated
from its module interface units: [libxlings interface](../generated/libxlings-interface.md).

"xpkg manifest v1" ([xpkg-manifest-v1.md](xpkg-manifest-v1.md)) is replaced by
[the xpkg format](xpkg.md); the old address points there.
