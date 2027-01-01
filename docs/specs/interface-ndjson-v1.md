# NDJSON Interface Protocol v1.28

> Status: in force; protocol 1.28 since xlings 2027.1.2.1. Implemented in
> `src/interface.cpp`; `xlings interface --list` is the authoritative schema.

## 1. Overview

`xlings interface` is the structured API for programs: IDE plugins, CI scripts
and AI agents talk to xlings over standard IO. The protocol is **1.28**, over NDJSON
(newline-delimited JSON).

| Protocol | xlings | Change |
|---|---|---|
| 1.0 | 0.4.36 | first version |
| 1.1 | 2026.9.27.1 | added: the `install_targets` event; the third element of an `install_plan` entry, `revision` (§6.3.1) |
| 1.2 | 2026.9.28.1 | added: `update_packages`'s `progress` events (`index_sync`, `index_rebuild`, §6.1.1) and the `download_progress` data event (§6.3.2); no capability writes anything but NDJSON to stdout (§5) |
| 1.3 | 2026.9.28.2 | added: `download_progress`'s `stream` field and a rate limit (§6.3.2); `prevLines` deprecated, always 0 |
| 1.4 | 2026.9.29.1 | added: `install_packages`'s `reconfig` field (§7.3) and the `configure` progress event (§6.1.2); a package already configured in this scope at the current revision does not run config again |
| 1.5 | 2026.9.30.1 | added: `install_packages`'s `hook` progress event (§6.1.2); output of commands a hook runs goes to the hook log, no longer forwarded to stderr as `[stray stdout]` (§5); a download failing on a local write (disk full, no permission) is `E_DISK_FULL` (§6.1.3) |
| 1.6 | 2026.10.9.1 | `subos_exec_output` sends separate stdout / stderr byte chunks while the command runs; a chunk that is not valid UTF-8 is `encoding: base64`; a cancel reaps the child |
| 1.7 | 2026.10.10.2 | added: `install_packages`'s `extract` progress event; `hook` events first after 10 s, then every 30 s (§6.1.2); an unpacking write failure is `E_DISK_FULL` or `E_PERMISSION` by cause; a node whose dependency failed reports that cause and runs no hook (§6.1.4) |
| 1.8 | 2026.10.12.2 | added: `remove_package`'s `older_than` and `dry_run`, and the `remove_plan` of a bulk removal (§8.2); `remove_blocked`'s per-dependent `reason` (§8.1); a node whose dependency failed is an `install_skipped` data event, and one `error` per failed dependency names them all (§6.1.4) |
| 1.9 | 2026.10.13.1 | added: `subos_command` -- any `xlings subos` subcommand with its log lines, progress, data and errors as events (what luban renders itself) |
| 1.10 | 2026.10.16.1 | added: `--version` is the handshake (§3.1); `payload_status` and `sync_index` (§7.4); `install_targets` entries carry `complete` and `origin` (§6.3.1) |
| 1.11 | 2026.10.17.1 | `complete` means integrity only; added beside it: `installed_revision`, `floor`, `usable`, `current` (feature `payload_currency`, §6.3.1, §7.4); the `scope_repaired` data event (§6.3.1); `system_status`'s `binding_state` data event (feature `binding_state`, §7.5) |
| 1.12 | 2026.10.18.1 | added: `search_packages`' `category` argument, and `namespace`, `index`, `categories` on its `packages` entries; `package_info`'s `package` object and `platform` argument (whose build is described); an index's reserved namespaces kept to it (feature `reserved_namespaces`); `subos_command` `new --dry-run`'s `subos_plan` data event (feature `subos_plan`) |
| 1.13 | 2026.10.19.1 | added: read-only `network_endpoints` and bounded `probe_url`; features `network_diagnostics` / `read_only_queries`; shortening connect/read budgets via SubOS (feature `download_socket_budgets`) |
| 1.14 | 2026.10.19.2 | added: `package_info` and `search_packages` carry a package's `extensions`, `status` and `archs` (feature `package_extensions`, §7.6); `subos new --from` using a version only installed says so (feature `installed_only`, §7.7); a command routed into a prefix domain answers in events (feature `domain_relayed`, §10.1) |
| 1.15 | 2026.10.20.1 | added: inside a Luban system a user's xlings is a view of the system's store (feature `user_views`); what needs the administrator with nobody to ask fails with `E_NEEDS_ROOT`, its hint the exact `sudo` command (feature `needs_root`, §8); `list` rows of what the system provides carry the status `system` |
| 1.16 | 2026.10.21.3 | added: `subos_env`, the variables a SubOS declares for the programs run in it, resolved (feature `subos_env`): what Luban starts a machine's GL qemu with |
| 1.17 | 2026.10.22.1 | added: `install_packages` takes `subos`: a Luban system's packages installed where it lives, with events and cancellation (feature `install_into_subos`) |
| 1.18 | 2026.10.23.2 | added: `package_info`'s `package` carries `versions`, the platform's concrete versions newest first (feature `package_versions`, §7.6); `subos __domain-check <home>` (plumbing) tries whether this host builds a private domain at `<home>`, as making a system there starts: exit 0 or an error saying why (feature `domain_check`) |
| 1.19 | 2026.11.23.1 | added: `self clean` keeps every payload a root under `<home>/data/roots/<owner>/` holds, and removes the dangling ones ([store roots](store-roots.md)); a program that registers roots requires this feature before it asks for a collection (feature `store_roots`) |
| 1.20 | 2026.12.5.1 | added: a node a gate refuses (a recipe of a newer `spec`, a target with no artifact) is an `error` with `E_UNSUPPORTED`, `refused` in `install_targets` and `install_summary`, and fails the command (feature `step_outcomes`); `install_summary.findings` and the `install_notices` data event, what the packages' hooks said (feature `hook_notices`); `update_available` after `update_packages`' sync (feature `update_available`); `E_FOREIGN_MACHINE`, a payload of another machine (rule M; feature `machine_rule`); a plan refused for nodes with no artifact for this machine is one `E_UNSUPPORTED` per request and the `install_unsupported` data event (was one `E_INVALID_INPUT` per node); a package installed by an alias (`node@lts`) is updated along it, and `update_plan` carries the `alias`; the command line's remove, local-recipe and doctor verbs as `remove_package`'s `force`/`all`/`subos` and the `local_recipes` and `self_doctor` capabilities (#593); the `diagnostic` data event: every note, warning and refusal a capability says, as its whole record (feature `diagnostics`, §6.3.3) |
| 1.21 | 2026.12.17.1 | added: the handshake's `provides` and `needs` in opencaps' words (§3.1; `xlings-interface=2`, `presenter=1`), which a client compares instead of `protocol_version`; every read capability declares the records it emits as `x-records` in its `outputSchema`, and `reads` in the listing (§7); the records `installed_packages` (`list_packages`, which takes `all`), `package_info` (`package_info`), `installed_versions` (`list_installed_versions`), `resolutions` (`why`), `home_config` (`self config`) and `profile_generations` (`profile list`) (feature `capability_records`); `scope_change` after every write of a scope, whose exit code it decides; `scope_envs` (a scope's variables, read, and set or unset for a home SubOS) and `source` (`user` / `package`) on each of `subos_env`'s variables (design 2026-12-11 §5.7) |
| 1.22 | (next) | added: each operation libxlings offers is a capability with the same record (design 2026-12-18 X9): `adopt_index` (`index_adopted`), `index_mirror` and `set_index_mirror` (`index_mirror`), `index_status` (`index_status`) (features `index_adopt`, `index_mirror`, `index_status`); `collect_store` (`store_collected`), `store_upstreams` and `set_store_upstreams` (`store_upstreams`), `store_duplicates`, `link_to_upstream` (`store_linked`), `download_packages` (`bundle_written`) and `install_packages`' `bundle` (features `store_collect`, `store_upstreams`, `store_bundle`); `environment_info`, `pin_runtime` (`runtime_pinned`; features `environment_info`, `runtime_pin`); `init_home` (`home_created`; feature `home_create`); `add_repo` and `remove_repo` report `repo_added` and `repo_removed` (feature `repo_records`; §7.8) |
| 1.23 | (next) | added: `install_packages` takes `keepSelection`: the payload, its version record and its configuration, and no version selected in the scope, not even the first of a program, for a client that uses payloads by path (feature `install_keep_selection`; mcpp design 2026-12-18 §5.13) |
| 1.24 | (next) | added: `install_declared` makes the project's SubOS (`XLINGS_PROJECT_DIR`, `XLINGS_PROJECT_SUBOS`) what its `xlings.toml` and the files it is built on declare, with the versions their locks keep, and writes neither file; a lock that does not satisfy the declaration is `scope.lock_stale` (feature `install_declared`; [xlings-lock](xlings-lock.md) XL-9); `init_home` takes `bundle`, whose index snapshots answer what the creation asks of an index (feature `home_create_bundle`; mcpp design 2026-12-18 §5.7) |
| 1.25 | 2026.12.25.1 | added: `download_progress`'s `files[].cached`: the file was in the download cache or in an archive directory and nothing was fetched, so a share of bytes counts without it (§6.3.2) |
| 1.26 | 2026.12.29.2 | added: `register` progress events, and `extract` events of archives extracted before the home is locked (§6.1.2); `install_summary.timing`; `install_plan.kept` (feature `install_stages`); `update_summary.revision {from, to}`, where the version in use was packaged again; `domain_prepare` and its record `domain` (feature `domain_prepare`; §7.9); `subos new --owner` reads `enters` (feature `subos_enters`; [Roots](../12-roots-and-generations.md)) |
| 1.27 | 2026.12.31.1 | added: `prepare_generation`, `take_generation`, `drop_generation` and `keep_generation`, a change of a system's packages made whole and then put in effect, with the records `generation` and `generation_refused`; `environment_info.generations` (feature `generations`; §7.10); `installed_packages`' `in_effect: false`, a package the system's declaration names and the generation in effect does not have; `subos_list`'s `systems`, the names of the systems their owner keeps in domains of the home, which have no entry in it |
| 1.28 | 2027.1.2.1 | added: the platform of a release, beside its version, in `package_info`, `packages`, `installed_packages`, `install_targets` and `payload_status` (`platform`), and `platforms` in the `info_panel` of `package_info`; `install_packages`, `download_packages`, `remove_package`, `update_packages` and `use_version` take `platform` (feature `platforms`) |

A minor version only adds: a 1.0 client reads 1.1 output unchanged. 1.11 is the
one exception in meaning, not in shape: 1.10's `complete` also required the
recipe's current revision, and 1.11's does not (that fact is `current`). A
client reading `complete` as "usable" without checking the feature sees an old
revision as usable, which is what 1.11 states with `usable`. A client
**probes for a capability** (for example, whether `install_targets` appears)
rather than comparing version numbers.

## 2. Transport

| Direction | Channel | Format |
|---|---|---|
| requests / control | stdin | one JSON object per line |
| responses / events | stdout | one JSON object per line |

- Each line ends with `\n` and has no embedded newline.
- stderr is for debug logs; clients do not parse it.
- The encoding is UTF-8.

## 3. Starting a session

```
xlings interface [--version] [--list] [<capability> --args '<json>']
```

### 3.1 The protocol version

```bash
xlings interface --version
```

prints one line and exits -- the handshake a client checks before it uses this
xlings (1.10+):

```json
{"protocol_version":"1.20","version":"2026.11.23.1","capabilities":["search_packages","install_packages","..."],"home_layouts":[1,2],"features":["index_dir","index_store","upstreams","payload_status","sync_index","install_targets_complete","payload_currency","binding_state","reserved_namespaces","subos_plan","network_diagnostics","download_socket_budgets","read_only_queries","package_extensions","domain_relayed","installed_only","user_views","needs_root","subos_env","install_into_subos","package_versions","domain_check","store_roots","step_outcomes","hook_notices","update_available","machine_rule"]}
```

| Field | Meaning |
|---|---|
| `protocol_version` | this protocol's version |
| `version` | the xlings version (1.10+) |
| `capabilities` | every capability's name (1.10+) |
| `home_layouts` | the home layouts this client reads and writes (1.10+) |
| `provides`, `needs` | (1.21+) the capabilities this xlings provides and needs, in opencaps' text forms (registry: openlifa/opencaps SPEC.md §5); a client checks its needs against `provides`, and an unmet need names the side that is behind |
| `features` | behaviour a client may rely on that is not a capability (1.10+): `index_dir` and `index_store` (the `index_repos` fields), `upstreams`, `payload_status`, `sync_index`, `install_targets_complete`; 1.11+: `payload_currency`, `binding_state`; 1.12+: `reserved_namespaces`, `subos_plan`; 1.13+: `network_diagnostics`, `download_socket_budgets` |

### 3.2 The capabilities

```bash
xlings interface --list
```

prints the capability list and exits:

```json
{"protocol_version":"1.10","capabilities":[{"name":"install_packages","description":"...","destructive":true,"inputSchema":{},"outputSchema":{}}]}
```

### 3.3 Running a capability

```bash
xlings interface install_packages --args '{"targets":["gcc@14"],"yes":true}'
```

The server streams event lines to stdout until it writes a `result` line, then
exits.

`--args-file <path>` reads the JSON arguments from a file instead of `--args`
(for Windows quoting).

#### 3.3.1 Argument validation (2026.9.20.1+)

Before a capability is dispatched, the server checks:

- **for every capability**: `--args` is valid JSON and a JSON object;
- **for a capability declaring `required`**: no field in `inputSchema.required`
  is **missing** or `null`.

The first applies to every capability because one with no required field **still
reads its optional fields**, and params that failed to parse would silently become
the defaults — `update_packages` would update the whole index instead of the
requested package, `list_packages` would list everything instead of filtering by
`filter`. The request would not have happened, and the answer would look like a
valid one.

`--args ""` (an explicit empty string) is the same as no `--args`, i.e. `{}`;
undeclared extra fields are still accepted (this is `required` plus a top-level
type check, not full JSON Schema validation).

On a failure the server writes one `error` line (`code` `E_INVALID_INPUT`,
`message` listing the missing fields, `hint` giving the capability's whole
`required` set), then `result` (`exitCode` 1), and exits. **The capability is
not run.**

```jsonc
// xlings interface plan_install --args '{"packages":["cpp"]}'
{"kind":"error","code":"E_INVALID_INPUT","message":"missing required field(s): targets","recoverable":false,"hint":"this capability requires: targets — run `xlings interface --list` for the full schema"}
{"kind":"result","exitCode":1}
```

Before 2026.9.20.1 `required` was **published** and never **enforced**: a request
with a misspelt field got `{"exitCode":0,"kind":"result"}`, identical to the valid
and common answer "nothing needed installing", and a client could not tell them
apart (openxlings/xlings#464).

The check covers **only** `required` and the top-level type: `required` was a
published promise, now kept; turning other shapes accepted today into hard errors
is another decision with its own impact. Capabilities without `required` are
unaffected.

## 4. Control requests on stdin

While a capability runs, a client may send:

```json
{"action":"cancel"}
{"action":"pause"}
{"action":"resume"}
{"action":"prompt-reply","id":"<prompt-id>","value":"<answer>"}
```

| action | Meaning |
|---|---|
| `cancel` | cancel the run; the capability throws CancelledException |
| `pause` | pause |
| `resume` | resume |
| `prompt-reply` | answer a prompt the server sent |

An unknown action produces a `kind: log` event at warn level.

## 5. Events on stdout

Each line is a JSON object with a `"kind"` field naming its type. Nothing but
these lines reaches stdout — including output of code running in-process that
xlings does not control (for example an index build script downloaded with the
index and run in the library's Lua sandbox when the cache is invalidated). Such
code writing to the process's stdout is intercepted: output recognisable as
progress becomes a `progress` event, the rest goes to stderr; neither reaches
stdout. (Before, an index rebuild triggered by `update_packages` /
`install_packages` mixed such scripts' raw terminal text — `\r`, ANSI line
clearing — into the NDJSON stream, and clients failed on that line.)

## 6. Event types

### 6.1 `progress`

```json
{"kind":"progress","phase":"downloading","percent":42,"message":"gcc-14.2.0.tar.xz"}
```

| Field | Type | Meaning |
|---|---|---|
| phase | string | the current phase |
| percent | number | an integer 0–100; -1 when unknown |
| message | string | a human-readable description |

#### 6.1.1 `update_packages`'s progress events

While refreshing indexes (without `target`, or before upgrading a `target`),
`update_packages` reports these phases. Each may not appear at all: a local or
offline source has no network bytes, and a valid cache is not rebuilt.

| phase | When | i/n |
|---|---|---|
| `index_sync` | per configured index repository synchronised | its position in its group (top-level `index_repos`, or a batch of discovered sub-indexes) / the group's size |
| `index_rebuild` | when the cache is invalid and `pkgs/` is parsed again | package files done / total |

`percent` is `i/n` (0 when the group is empty); `message` names the repository or
package file, so a client without a dedicated UI can still print a meaningful
line. Byte-level progress of an index artefact download is `download_progress`
(§6.3.2), not this.

The `index_synced` data event says what each index did: `updated`, `unchanged`, `skipped` or `failed`, with `from`,
`to` and, for the last two, `reason`. An index that keeps its copy because nothing could be fetched is `failed`
(2026.12.28.1; before, it was `unchanged`). Without `target` the result's exit code is 1 when the main index or a configured
one failed ([index distribution](index-distribution.md), §3).

`index_rebuild`'s steps come from the index's own `pkgindex-build.lua`. Since
2026.9.29.1 their output reaches xlings through libxpkg's `BuildOutput`, not the
process's stdout; the events' phase and message are unchanged.

#### 6.1.2 `install_packages`'s progress events (1.4+)

During an install, each node that **did something** reports once when done:

| phase | When | message |
|---|---|---|
| `configure` | a node was installed (its payload written now) or configured in this scope (the payload already in the store, mapped in now) | `installed <ns:name@version>` or `configured <ns:name@version>` |

`percent` is nodes done / nodes expected to do something. A node already
configured in this scope at the current revision does nothing and reports nothing
(§7.3). The CLI prints the same as `  [i/n] installed …`.

Since 1.5 a long-running install / config hook adds `hook` events; since 1.7
unpacking an archive adds `extract` events:

| phase | When | message |
|---|---|---|
| `hook` | once the hook has run 10 s, then every 30 s until it ends (15 s and 60 s in 1.5 and 1.6) | `<ns:name@version> <hook> hook running <elapsed>[: <last log line>]` |
| `extract` | every further 1% of the archive read (compressed bytes); since 1.26 also while other archives are still fetched, before the home is locked | `<ns:name@version> extracting <percent>%` |
| `register` | (1.26) registering the package has taken a second, then every second: how many of its files are placed | `<ns:name@version> registering <done>/<all>` |

The CLI prints `extract` as `  … <ns:name@version> extracting <percent>% (<s>s)`,
with the hook heartbeat's rhythm: first after 10 s of unpacking, then every 30 s;
an unpack finishing within 10 s prints nothing.

`percent` is as for `configure`. Output of commands a hook runs is written to
`<XLINGS_HOME>/logs/hooks/<ns>-<name>@<version>.<hook>.log` (rewritten each run);
before, it was forwarded to stderr by §5's interception (prefixed
`[stray stdout]`), and the hook's stderr arrived as is. When a hook fails, the
`error` event's message carries the last 20 lines and the log's path.

#### 6.1.3 Download failure codes (1.5+)

When a package's download fails, there is exactly one `error` event, its message
the cause (before, there was also an event with an empty message, and a
`download artifact missing`). When the cause is local — a failed write, a file on
disk shorter than what was received, or a disk the server's size shows cannot
hold it — the `code` is `E_DISK_FULL` and `hint` names the download directory;
no other mirror is tried (they would write to the same disk).

#### 6.1.4 Unpacking and dependency failures (1.7+)

When unpacking an archive fails, the `error` event's `code` follows the cause:

| Cause | code | hint |
|---|---|---|
| a corrupt archive or an unsupported entry | `E_INVALID_INPUT` | the cache was deleted; a retry downloads again |
| no space while writing (`ENOSPC`, `EDQUOT`) | `E_DISK_FULL` | free space on the xlings home's file system |
| writing refused (`EACCES`, `EPERM`, `EROFS`) | `E_PERMISSION` | check the owner and permissions of the directory of the file in the message |
| another write failure | `E_INTERNAL` | the system's reason is in the message's parentheses |

Up to 1.6 the last three were all `E_DISK_FULL`. A file system refusing hard
links (Android's app sandbox, FAT, exFAT) is no longer a failure: an archive's
hard-link entry becomes a copy of the file it names, with the same permissions and
modification time.

A symbolic link whose text names a directory is made as a directory link
(2026.11.17.1). A tar entry does not state what a link names, and Windows fixes the
kind of a link when it is made, so a link written before the directory it names, or
with no kind stated, was a file link that no path could pass through
(`usr/include/machine -> amd64`). The links of an archive are settled once all of
its entries are written, whatever their order; elsewhere nothing changes.

When a node fails, the nodes of the plan that depend on it (directly or not)
do not run their hooks and do not report "installed but registered none of its
declared programs". Since 1.8 each is a data event, not an error:

```json
{"kind":"data","dataKind":"install_skipped","payload":{"name":"xim:gcc@16.1.0","because":"xim:patchelf@0.18.0"}}
```

and after the plan one `error` per failed dependency names them, message
`<n> package(s) not installed because <ns:name@version> failed (see above): <names>`.
Up to 1.7 each dependent was an `error` of its own with message
`not installed: its dependency <ns:name@version> failed`.

### 6.2 `log`

```json
{"kind":"log","level":"info","message":"extracting archive..."}
```

| Field | Type | Meaning |
|---|---|---|
| level | string | `debug` / `info` / `warn` / `error` |
| message | string | the message |

### 6.3 `data`

A structured payload, for query results and the like.

```json
{"kind":"data","dataKind":"env","payload":{"xlingsHome":"/home/user/.xlings"}}
```

| Field | Type | Meaning |
|---|---|---|
| dataKind | string | the kind of data |
| payload | object / string | the data; a string when the original JSON failed to parse |

#### 6.3.1 Install data events

`install_packages` (and the CLI's `xlings install`) emits three data events, in
this order.

**`install_plan`**: the nodes to install (dependencies expanded; installed nodes
whose payload is current are not listed). Not emitted when every target is
installed. `plan_install` (dry-run) ends after it.

```json
{"kind":"data","dataKind":"install_plan","payload":{"packages":[["xim:glibc@2.44.3","reinstall: recipe revision 1, installed revision 0",1],["xim:node@22.4.0","",0]]}}
```

Each `packages` entry is an array `[coordinate, note, revision]`:

| Position | Type | Meaning |
|---|---|---|
| 0 | string | `<namespace>:<name>@<version>` |
| 1 | string | the note: the reinstall reason when that version is on disk at another revision, otherwise empty |
| 2 | integer | the packaging revision the recipe declares for that version (1.1+; [the xpkg format](xpkg.md), §4.3) |

`kept` (1.26) lists the dependencies that stay at an earlier revision, their recipe's `floor` allowing it
([release records](release-records.md) §5): `{package, revision, available}`. Absent when there is none.

**`install_summary`**: this run's counts. Not emitted when every target is
installed.

```json
{"kind":"data","dataKind":"install_summary","payload":{"success":1,"failed":0}}
```

| Field | Type | Meaning |
|---|---|---|
| success | integer | nodes this run actually installed; a node whose current payload was present does not count |
| failed | integer | nodes that failed |
| refused | integer | (1.20) nodes a gate refused; nothing was changed for them |
| findings | integer | (1.20) what the checks found about the installed payloads (the closure rules, `arch-unstated`, `hook-call-failed`); each is in `<home>/logs/findings.ndjson` |
| scope_phrase | string | (1.21) where the packages landed, in words (`in project app`, `in subos work`); since xlings 2026.12.25.1 the home's default SubOS too (`in subos default`) |
| declaration_follows | boolean | (1.21) the command also declares them: a `declaration` data event follows |
| timing | object | (1.26) milliseconds spent on each part, added up over the packages: `fetch_ms`, `unpack_ms`, `hooks_ms`, `register_ms`. Fetching and extracting overlap, so the sum may be more than the time that passed |

**`declaration`** (1.21): what `install`, `remove` and `update` did to the SubOS's `xlings.toml`
and `xlings.lock`, once at the end of the command; absent with `--no-declare` (`declared` and `lock` are
`null`). `scope` is the SubOS (`{kind: "project" | "subos", name, label}`); `declared` is the entries the command wrote
(`{file, key, value, change: "add" | "set" | "remove" | "none", before?}`), empty when the packages were
already declared; `lock` is `{file, added, removed, changed}` when the lock changed. A client shows
these instead of reading the files.

```json
{"kind":"data","dataKind":"declaration","payload":{"scope":{"kind":"project","name":"app","label":"project app"},"declared":[{"file":"xlings.toml","key":"gcc","value":"16.1.0","change":"add"}],"lock":{"file":"xlings.lock","added":3,"removed":0,"changed":0}}}
```

**`install_notices`** (1.20): what the packages' hooks said to the user
(`log.warn`, `log.error`), by package, in the order the nodes finished; the
command line shows it after the summary, at most eight lines per package.
`logs` are the hook logs with the whole output.

```json
{"kind":"data","dataKind":"install_notices","payload":{"packages":[{"package":"xim:mesa@25.0.7.3","notices":[{"level":"warn","text":"the GPU driver is older than 550","hook":"config"}],"logs":["/home/u/.xlings/logs/hooks/xim-mesa@25.0.7.3.config.log"]}]}}
```

**`install_unsupported`** (1.20): the plan was refused because nodes of the
requests' closures have no artifact for this machine (their entries enumerate
other architectures). One `error` with `E_UNSUPPORTED` per request, its
message `E_UNSUPPORTED_TARGET: <request> cannot be installed on <target>: ...`;
this event has every such node with its dependency chain and what its entry
gives. Nothing was downloaded or installed.

```json
{"kind":"data","dataKind":"install_unsupported","payload":{"requests":[{"requested":"xim:mesa@25.0.7.3","target":"linux-aarch64","packages":[{"package":"xim:libllvm","chain":"xim:mesa@25.0.7.3 -> xim:libllvm@20.1.7","supported":["linux-x86_64"]}]}]}}
```

**`update_available`** (1.20): after `update_packages` synced the index, when
the index names a newer xlings than this one.

```json
{"kind":"data","dataKind":"update_available","payload":{"version":"2026.12.1.1","current":"2026.11.23.1"}}
```

**`install_targets`** (1.1+): the version and payload each requested target
resolved to. A top-level install emits it once on **every path** — all installed,
a resolution failure, an install failure; a nested install a recipe starts with
`pkgmanager.install()` does not. The install `update_packages` runs to upgrade to
a new version emits it too; `plan_install` (dry-run) does not.

```json
{"kind":"data","dataKind":"install_targets","payload":{"targets":[{"request":"glibc@2.44","namespace":"xim","name":"glibc","version":"2.44.3","revision":1,"status":"installed","payload_dir":"/home/u/.xlings/data/xpkgs/xim-x-glibc/2.44.3"}]}}
```

`targets` matches the request's `targets` one to one, in order. `status` says
whether this run satisfied that request: when the run ends before a plan is made
(for example, another target cannot be resolved), every entry is `failed`, and the
resolved ones still carry `namespace`, `name`, `version`.

| Field | Type | Meaning |
|---|---|---|
| request | string | the caller's original string |
| namespace | string | the package's namespace; empty when unresolved |
| name | string | the package's name; empty when unresolved |
| version | string | the version resolved; empty when unresolved |
| revision | integer | the packaging revision the recipe declares for it |
| status | string | `installed` (by this run) / `already_present` (its current payload was there) / `refused` (1.20: a gate refused it, nothing changed) / `failed` |
| platform | string | (1.28) the platform the release is for: `linux`, `macosx`, `windows` or `openkal`; empty where nothing was resolved |
| payload_dir | string | the payload directory, absolute; empty when `failed` |
| complete | bool | (1.10+) the payload is there, holds something and records no failure: an install that reported success and left nothing is `false`. 1.10 also required the recipe's revision; 1.11 reports that as `current` |
| origin | string | (1.10+) `local` / `upstream` (a link entry, [`.xlings.json` `upstreams`](xlings-json.md)) / `absent` |
| installed_revision | integer \| null | (1.11+) the revision the payload's stamp records; `null` when it has none |
| floor | integer | (1.11+) the oldest installed revision the recipe still calls usable (the version entry's `floor`, 0 when it states none) |
| usable | bool | (1.11+) `complete`, and `installed_revision` is at least `floor` (or `null`) |
| current | bool | (1.11+) `complete`, and `installed_revision` is the recipe's `revision` (or `null`) |

**`scope_repaired`** (1.11+): the references into nothing that this command's
metadata transactions dropped from the subos they published, emitted before
`install_targets` (and by `remove_package`) when there are any. Every
transaction normalizes the subos it is about to publish with the same function
as `xlings self doctor --fix`: an active version or an `installed[]` entry whose
registration the version database lacks is dropped, so another package's
dangling record no longer refuses this transaction. An active target is
deactivated, not re-pointed; registering a version of it afterwards follows the
usual rule for a target with nothing active.

```json
{"kind":"data","dataKind":"scope_repaired","payload":{"repairs":[{"target":"c++","version":"16.1.0","action":"deactivated"}]}}
```

`action` is `deactivated` (it was the active version) or `dropped` (an
`installed[]` entry).

The three cases:

```jsonc
// a fresh install
{"kind":"data","dataKind":"install_targets","payload":{"targets":[{"request":"xim:node@22","namespace":"xim","name":"node","version":"22.4.0","revision":0,"status":"installed","payload_dir":"/home/u/.xlings/data/xpkgs/xim-x-node/22.4.0"}]}}
// all installed (install_plan and install_summary are not emitted)
{"kind":"data","dataKind":"install_targets","payload":{"targets":[{"request":"xim:node@22","namespace":"xim","name":"node","version":"22.4.0","revision":0,"status":"already_present","payload_dir":"/home/u/.xlings/data/xpkgs/xim-x-node/22.4.0"}]}}
// a failure (here an unknown target; when resolution succeeds and the install fails, namespace/name/version are filled)
{"kind":"data","dataKind":"install_targets","payload":{"targets":[{"request":"xim:nosuchpkg","namespace":"","name":"","version":"","revision":0,"status":"failed","payload_dir":""}]}}
```

#### 6.3.2 `download_progress`

Byte-level download progress, with one shape for `install_packages` and
`update_packages` — the latter reports index artefact downloads with it (when the
index comes as an artefact and the size is known; git and local sources have no
such layer), so a client writes one renderer for both.

```json
{"kind":"data","dataKind":"download_progress","payload":{"stream":"index:xim","files":[{"name":"xim","totalBytes":204800,"downloadedBytes":102400,"started":true,"finished":false,"success":false}],"nameWidth":3,"elapsedSec":1.2,"sizesReady":true,"prevLines":0}}
```

An event carries data, not rendering state (1.3+). The client decides how to draw,
and keeps per `stream`: the previous frame's line count and time, and which tasks
have reported start and end.

The rate is limited: at most one event per `stream` every 100 ms, nothing
repeated while the state is unchanged, and the last event (every task
`finished`) is always sent, once: a client may close the stream on it. An index fetched as an artefact sends a `finished`
event when the fetch completes, whether or not the size was known during it.

| Field | Type | Meaning |
|---|---|---|
| stream | string | (1.3+) the stream the event belongs to: `index:<repository>` for one index fetch, `install:<n>` for one install's batch of downloads; clients keep rendering state per stream. A 1.2 server does not send it; its events are one stream |
| files | array | every download task in this event |
| files[].name | string | the task's label — the repository name for `update_packages`, the file name for `install_packages` |
| files[].totalBytes | number | the total; meaningless while `sizesReady` is false |
| files[].downloadedBytes | number | bytes downloaded |
| files[].started / finished / success | boolean | the task's lifecycle |
| files[].cached | boolean | (1.25+) the file was in the download cache or an archive directory: nothing was fetched. Known when the task finishes; a share of the bytes counts the other tasks only |
| nameWidth | number | the label column width for alignment; structured clients may ignore it |
| elapsedSec | number | seconds since this refresh / install began |
| sizesReady | boolean | whether totals are known (not before the server's response headers) |
| prevLines | number | deprecated (always 0 since 1.3, removed in 2.0). In 1.2 it was the previous frame's line count — renderer state; 1.3 clients ignore it |

#### 6.3.3 `diagnostic` (feature `diagnostics`)

Every note, warning and refusal a capability says reaches the client as the object it is, not only
as a `log` line: one shape for xlings and Luban (`luban.diag`).

```json
{"kind":"data","dataKind":"diagnostic","payload":{"level":"error","code":"xvm.pinned_version_missing","summary":"the declared version of llvm is not installed","source":"project xlings.toml, [deps] llvm","facts":[{"label":"declared","value":"22.1.8"}],"actions":[{"label":"install it","command":"xlings install"}],"nothingChanged":true}}
```

| Field | Type | Meaning |
|---|---|---|
| level | string | `note` / `warn` / `error` |
| code | string | stable, searchable: what the client branches on |
| summary | string | one line: what happened |
| source | string | where the constraint came from (absent when not known) |
| facts | array | `{label, value}`: what the judgement rests on |
| actions | array | `{label, command}`: each way out, its command runnable as written |
| nothingChanged | bool | the stored state was left as it was |

### 6.4 `prompt`

The server asks the client for the user's input.

```json
{"kind":"prompt","id":"confirm-remove","question":"Remove gcc@14?","options":["yes","no"],"defaultValue":"no"}
```

| Field | Type | Meaning |
|---|---|---|
| id | string | the prompt's id, quoted in the reply |
| question | string | the question |
| options | array | the choices (may be empty) |
| defaultValue | string | the default |

The client answers on stdin with
`{"action":"prompt-reply","id":"<id>","value":"<answer>"}`.

### 6.5 `error`

Not necessarily terminal — `recoverable` says whether the capability is still
running.

```json
{"kind":"error","code":"E_NOT_FOUND","message":"unknown capability: foo","recoverable":false,"hint":"run `xlings interface --list`"}
```

A verb this xlings does not have is answered with exactly that code and a message
that begins with `unknown capability: `, so a client can tell a verb that is missing
from one that refused. Neither changes within version 1.

| Field | Type | Meaning |
|---|---|---|
| code | string | the error code, below |
| message | string | the description |
| recoverable | boolean | true: the run continues |
| hint | string? | an optional fix |

| code | Meaning |
|---|---|
| `E_INVALID_INPUT` | invalid arguments |
| `E_NOT_FOUND` | the target does not exist, or no version of it meets what was asked: the index may predate it |
| `E_NETWORK` | a network error |
| `E_DISK_FULL` | not enough disk space |
| `E_PERMISSION` | not permitted |
| `E_CANCELLED` | cancelled by the user |
| `E_NEEDS_ROOT` | needs the administrator and nobody can be asked (1.15); the hint is the exact `sudo` command |
| `E_UNSUPPORTED` | refused, nothing changed: a recipe of a `spec` newer than this client, a target its entry has no artifact for, a runtime that cannot be activated (1.20); the hint says what lets it through |
| `E_FOREIGN_MACHINE` | a package's payload gives this machine files of another machine -- a program or library it registers, a library in a runtime directory it exports, its loader (rule M, 1.20); nothing is registered and the payload is not kept; the message names the files and their machines |
| `E_INTERNAL` | an internal error |

### 6.6 `result`

The terminal line: exactly one per run.

```json
{"kind":"result","exitCode":0}
```

| Field | Type | Meaning |
|---|---|---|
| exitCode | integer | 0 success, non-zero failure, 130 cancelled |
| data | object? | the capability's return fields other than `exitCode` (omitted when there are none) |

Install results are not in `result` but in `install_targets` (§6.3.1).

### 6.7 `heartbeat`

Sent after 5 s of silence: the process is alive.

```json
{"kind":"heartbeat","ts":"2026-05-17T08:30:00Z"}
```

## 7. Capabilities

| Name | Does | Destructive |
|---|---|---|
| `search_packages` | fuzzy search by keyword, or by a recipe's category (1.12+: `category`) | no |
| `install_packages` | install one or more packages | yes |
| `install_declared` | (1.24+) make the project's SubOS what its files declare, with the versions their locks keep; writes neither the declaration nor the lock; `reconfig`, `bundle` as `install_packages` takes them | yes |
| `plan_install` | an install dry-run | no |
| `remove_package` | remove a package; 1.20+: `force`, `all` (every installed version), `subos` (one subos, `"*"` every subos that has it; a subos in a prefix domain removes there) | yes |
| `update_packages` | refresh indexes or upgrade a package | yes |
| `list_packages` | list installed packages | no |
| `package_info` | a package's details | no |
| `list_installed_versions` | list installed versions | no |
| `use_version` | switch the active version | yes |
| `system_status` | system status; 1.11+ also the binding state (§7.5) | no |
| `list_subos` | list SubOSes | no |
| `list_subos_shims` | the active SubOS's shims | no |
| `create_subos` | create a SubOS | yes |
| `switch_subos` | switch the active SubOS | yes |
| `remove_subos` | remove a SubOS | yes |
| `subos_command` | run one `xlings subos` subcommand (`argv` after `subos`); its log lines, progress, data and errors are the events; `yes` answers its confirmation | yes |
| `subos_exec` | run one command in a SubOS from outside it, as argv (§10) | yes |
| `subos_start` | start a SubOS session without a terminal, for a series of `subos_exec` calls (`ttl` ends it after that long idle) | no |
| `subos_stop` | end a SubOS's running session; succeeds when none is running | no |
| `subos_env` | the variables a SubOS declares for the programs run in it (its packages' SubOS: GL driver and EGL vendor paths), resolved as `subos use` applies them: a `subos_env` data event, `{name, vars: [{var, op, value}]}`; `name` omitted is the active SubOS (1.16) | no |
| `scope_envs` | (1.21+) a scope's variables, a person's and its packages', each with its `source`; `set` (NAME: value or {prepend: value}) and `unset` (names) write a home SubOS's first: a `scope_envs` data event, `{scope, envs: [{var, op, value, source}]}`. A project's are its xlings.toml's `[envs]`, taken by `xlings install` | no |
| `subos_events` | a SubOS's audit events (sessions, commands, permission decisions), recorded outside its sandbox; variable values are never recorded, only names | no |
| `env` | the current SubOS | no |
| `list_repos` | list index repositories | no |
| `list_index_versions` | published index snapshots and the one in use | no |
| `add_repo` | add or update an index repository | yes |
| `remove_repo` | remove an index repository | yes |
| `payload_status` | (1.10+) what each target resolves to and what its payload is here, without installing (§7.4) | no |
| `sync_index` | (1.10+) sync one configured index into a directory (§7.4) | yes |
| `local_recipes` | (1.20+) the recipes `config --add-xpkg` keeps: `action` `list` (a `local_recipes` data event: `{recipes: [{name, version, status, source, tracked, path}]}`, status `unique`, `identical`, `modified`, `behind` or `missing`), `remove` (`name`), `clear` (`what`: `all` or `stale`) | yes |
| `self_doctor` | (1.20+) `self doctor` with its scope: `fix`, `dry_run`, `deep`, `show_ok`, `subos` | yes |

Each capability's `inputSchema` / `outputSchema` comes from
`xlings interface --list`; its `required` is enforced since 2026.9.20.1 (§3.3.1).

**Records** (1.21+). A capability's `outputSchema` declares, as `x-records`, the kinds of the
data events it emits that are its answer; `reads` in the listing marks a capability that changes
nothing. Every read capability declares at least one record and emits each of them, run on any
home: an empty answer is a record with nothing in it, never silence. The rendering events
(`styled_list`, `table`, `info_panel`, `tip`, `help`) are not records and are not a contract: a
frontend renders them from the same facts. A read command of the command line prints its records
with `--json` (one JSON document on stdout: the record itself when it has one kind, else an object
by kind); warnings and errors go to stderr.

| Record | Emitted by | Payload |
|---|---|---|
| `installed_packages` | `list_packages`, `xlings list` | `scope` (`{kind: "subos", name}` or `{kind: "project", dir, base}`) and `packages`: `{package, namespace, name, version, platform, programs, subos, payload_dir?, start?, active?, degraded?, declared?, system?}`; `start` has for each program the words that start it here, its own arguments after them (1.28); `programs` are those the recipe declares, or, where it declares none, those the package registered; `active` only for a package with programs. A package that another SubOS or a project alone uses is not in the list of this one, though the store both share holds it (*2026.12.29.1*); `list --all` has every SubOS's |
| `package_info` | `package_info`, `xlings info` | the package: `package`, `namespace`, `name`, `version`, `index`, `description`, `type`, `categories`, `keywords`, `archs`, `status`, `versions`, `extensions` |
| `installed_versions` | `list_installed_versions` | `target`, `subos`, `versions`: `{version, platform, active, path?, system?}` |
| `resolutions` | `xlings why` | `target`, `resolutions`: `{package, deps}`, each dep as its resolution record wrote it |
| `home_config` | `xlings self config` | the settings by key: `home`, `data`, `subos_dir`, `active_subos`, `bin`, `mirror`, `lang`, `effective_lang`, `ui_mode`, `theme`, `interactive`, `archives`, `index_repos`; in a project `project_data` and `project_index_repos` |
| `profile_generations` | `xlings profile list` | `subos`, `current`, `generations`: `{number, created, reason, packages}` |
| `scope_change` | every write of a scope: `install_packages`, `use_version`, `remove_package`, `xlings install`, `use`, `remove` | `scope`, `targets`: `{package, version, store?: "present" \| "absent", registered?: "yes" \| "no", active?: {<program>: {to, in_effect}}}`, `satisfied`; the command's exit code is `satisfied` (design 2026-12-11 §5.6, F3, F5) |

A read command whose answer is a sequence of journal entries (`subos log`, `subos ps`,
`subos requests`, `self log`) prints one JSON object per line with `--json`, each entry a record;
`subos exec --json` is not a read and writes its result to stderr, since its stdout is the
program's.

### 7.4 `payload_status` and `sync_index` (1.10+)

`payload_status {"targets": [...]}` resolves each target as `install_packages`
would and reports one `payload_status` data event; nothing is installed and no
index is fetched:

```json
{"kind":"data","dataKind":"payload_status","payload":{"targets":[{"request":"team:demo@1.0.0","namespace":"team","name":"demo","version":"1.0.0","revision":0,"payload_dir":"/home/u/.mcpp/xpkgs/team-x-demo/1.0.0","origin":"local","installed_revision":0,"complete":true}]}}
```

A target that does not resolve carries `request` and `error`. The other fields
are those of an `install_targets` entry (§6.3.1): `complete` is integrity only,
`current` compares the recorded revision with the recipe's, and `usable` compares
it with the recipe's `floor`. A client that only uses a payload acts on `usable`;
one that provisions it acts on `current` (1.11+):

```json
{"kind":"data","dataKind":"payload_status","payload":{"targets":[{"request":"xim:llvm@23.1.3","namespace":"xim","name":"llvm","version":"23.1.3","revision":1,"payload_dir":"/home/u/.mcpp/registry/data/xpkgs/xim-x-llvm/23.1.3","origin":"local","installed_revision":0,"floor":0,"complete":true,"usable":true,"current":false}]}}
```

`sync_index {"name": "...", "dest": "..."}` syncs the configured index `name`
into `dest` (its own directory when `dest` is absent) and reports
`{"dataKind":"index_synced","payload":{"name":..,"dir":..}}`. A caller checks
the staged copy and swaps it into place itself. An index that could not be fetched is an `error` (`E_NETWORK`) with the
reason, also where `dest` holds an earlier copy (2026.12.28.1; before, that was a success).

### 7.5 `system_status`'s `binding_state` (1.11+)

After its `system_info` event, `system_status` emits the binding state as
`xlings self doctor` reads it, so a client that manages a home reports on it
without running doctor. Read-only.

```json
{"kind":"data","dataKind":"binding_state","payload":{"findings":[{"code":"xvm-active-version-missing","severity":"broken","subos":"default","target":"c++","version":"16.1.0","summary":"the active version is not registered","hint":"run `xlings self doctor --fix` to deactivate it, ..."}]}}
```

`severity` is `broken` (a command will refuse, or already did the wrong thing)
or `notice`. `subos` names the subos whose workspace holds the reference; the
version database is shared by every subos of the home.

### 7.6 What a package is: `package_info` and `search_packages` (2026.10.19.2)

`package_info`'s `info_panel` carries `package`, and `search_packages` carries
`packages[]` (as data `packages`), with the same facts for each package:

| Field | |
|---|---|
| `package`, `namespace`, `name`, `version`, `index` | its coordinate and the index it resolves in |
| `platform` | the platform this is the release of: `linux`, `macosx`, `windows` or `openkal` (feature `platforms`, 1.28) |
| `description`, `categories`, `keywords`, `archs` | the recipe's (`archs` and `keywords` in search results) |
| `status` | `"dev"`, `"stable"` or `"deprecated"`: the recipe's (before 2026.10.19.2 a recipe read in the worker reported `"dev"`) |
| `extensions` | the recipe's `extensions`, as written: an object keyed by namespace (`xpkg.md` §3.4). Absent when it has none |
| `passed_over` | the newest version was passed over because it needs a newer xlings, and why |
| `versions` | `package_info` only: the platform's concrete versions, newest first, aliases left out (`version` is what `latest` resolves to). Absent when the platform has none (feature `package_versions`) |

A client checks the handshake's feature `package_extensions` before it reads
`extensions` or trusts `status` from a search.

```json
{"kind":"data","dataKind":"packages","payload":[{"package":"luban:labwc","namespace":"luban","name":"labwc","version":"0.20.0-r2","index":"xim","description":"...","categories":["luban-desktop"],"status":"stable","extensions":{"luban":{"tier":2}}}]}
```

### 7.7 What `subos new --from` chose (2026.10.19.2)

Named without a version, a template is the index's newest that this xlings can
use. Two data events say when it is not simply that, each once per command:

- `passed_over` `{"package", "version", "message"}`: a newer version needs a
  newer xlings (since 2026.10.16.2);
- `installed_only` `{"package", "version", "message"}`: the index has no such
  package and the version installed here is used (feature `installed_only`).

When the index cannot be read at all, nothing is chosen: an `error` names
`xlings update`, or naming a version.

### 7.8 The library's operations as capabilities (1.22, 2026.12.19.1)

Each operation of libxlings is a capability that emits the record the library
reads ([libxlings](libxlings.md) §3); the two are one function of the core.

| Capability | Arguments | Record |
|---|---|---|
| `network_endpoints` | `{}` | `network_endpoints` `{"endpoints": [{"resource", "region", "url"}]}` |
| `probe_url` | `url`, `socket_timeout_ms` (1 to 3000) | `network_probe` `{"host", "status", "http_status", "elapsed_seconds", "proxy", "reachable"}` |
| `adopt_index` | `name`, `snapshot` | `index_adopted` `{"name", "dir", "state": "placed" \| "kept", "reason"}` |
| `index_mirror` | `{}` | `index_mirror` `{"mirror"}` |
| `set_index_mirror` | `mirror` | `index_mirror` `{"mirror", "changed"}` |
| `index_status` | `ttl_seconds` (default `index.refresh_ttl`) | `index_status` `{"indexes": [{"name", "dir", "present", "revision"}], "checked_seconds_ago", "fresh"}` |
| `collect_store` | `dry_run` | `store_collected` `{"dry_run", "removed": [{"name", "version", "path", "bytes"}], "bytes"}` |
| `store_upstreams` | `{}` | `store_upstreams` `{"upstreams": [{"home", "store", "namespaces"}]}` |
| `set_store_upstreams` | `upstreams` (each `home`, absolute; `store`; `namespaces`) | `store_upstreams` `{"upstreams", "changed"}` |
| `store_duplicates` | `{}` | `store_duplicates` `{"duplicates": [{"local", "upstream"}]}` |
| `link_to_upstream` | `local`, `upstream` | `store_linked` `{"local", "upstream"}` |
| `download_packages` | `targets`, `to` | `bundle_written` `{"dir", "archives", "bytes", "index_snapshots", "failed"}`; `install_packages` takes `bundle`, such a directory, for that call |
| `list_repos` | `{}` | `repo_list` `{"repos": [{"name", "url", "scope", "artifact_bases"}], "override"}` |
| `add_repo` | `name`, `url` | `repo_added` `{"name", "url", "updated"}` (1.22; before it, no record) |
| `remove_repo` | `name` | `repo_removed` `{"name"}` (1.22; before it, no record) |
| `system_status` | `{}` | `system_info`, `binding_state` (unchanged; the library's `Home::status`) |
| `init_home` | `indexes` (each `name`, `url`, `dir`, `store`, `source`, `artifact`), `mirror`; 1.24+: `bundle`, a directory `download_packages` wrote, whose index snapshots answer what the creation asks of an index | `home_created` `{"home", "created", "indexes"}` |
| `install_declared` | `reconfig`, `bundle` | `scope_change`, as `install_packages` (1.24) |
| `environment_info` | `name` (empty: the one in force) | `environment_info` `{"environment", "dir", "bin", "runtime", "variables": [{"binding", "declarations": [{"var", "op", "value"}]}], "description", "note"}` |
| `pin_runtime` | `runtime` (`glibc@VERSION`, `glibc@latest`) | `runtime_pinned` `{"runtimes": [{"tag", "package", "version"}]}` |

`download` (the command, and `libxlings::store::download`) emits `bundle_written`
`{"dir", "archives", "bytes", "index_snapshots", "failed"}`. `link_to_upstream`
is refused unless the pair is one `store_duplicates` finds at that moment: the
same name, version and packaging revision, the local one a directory of this
home's stores.

`adopt_index` never replaces a copy the home did not place (a git checkout, or a
directory with neither `.xlings-index-version` nor `.xlings-index-snapshot`): the
record says `kept` and why. An index the home does not configure is
`E_NOT_FOUND`. `index_status`'s `checked_seconds_ago` is absent when the home has
never checked its indexes; one check asks every index.

### 7.9 The home of a system that its owner enters (1.26, 2026.12.29.2)

A system has a home of its own at a path of its own (`/xlings`). What is in that home is xlings';
who starts programs in it may be the system's owner. `domain_prepare {"at": "/xlings"}` makes the
home, or brings the client, the package sources, the index and what was read of it up to those of
the home it is called on, and emits one `domain` record. It starts nothing and records no system.

| Field | Meaning |
|---|---|
| `home` | where the home lies on this machine |
| `at` | the path it is to be found at inside |
| `downloads` | a directory to be found at `<at>/data/runtimedir`, shared because an archive is checked wherever it came from; absent when it is not shared |
| `sets` | the variables a program in it is given, of an environment otherwise cleared |
| `passes` | the names passed on where the caller has them |

When it has answered, `<home>/tmp` and `<home>/data/runtimedir` are there, for the owner to give as
`/tmp` and to show `downloads` over, and `<home>/bin/xlings` is the client that was asked: that of a
release runs with nothing else of this machine in view.

The owner then starts `<at>/bin/xlings` in an environment of its own, with its `/` as the new
system's, and every verb for the system goes to that client. The system a verb is for is the owner's
to name (`XLINGS_ACTIVE_SUBOS`); it is not in `passes`, for the caller's is a SubOS of another home. A machine whose own home is at `at`
is refused: its packages are shared through a view that exists only while xlings starts the
program itself.

### 7.10 The generations of a system (1.27, 2026.12.31.1)

A change of a system's packages is one generation: its `/usr`, its content table and its selection
belong to one number, and one pointer decides which is in effect. `xlings install` and `remove`
make a generation and take it at once; these four keep the two apart, so that the owner of a system
tries what it is given before it is in effect.

| Capability | Input | Record |
|---|---|---|
| `prepare_generation` | `subos`, `change`, `asked_by`, `reason`, `bundle` | `generation` with `state: "prepared"`, or `"current"` where the change changes nothing |
| `take_generation` | `subos`, `number`, `expected` | `generation` with `state: "current"` and `previous`, or `generation_refused` |
| `drop_generation` | `subos`, `number` | `generation` with `state: "dropped"`, or `generation_refused` |
| `keep_generation` | `subos`, `number`, `keep` | `generation` with `kept`, or `generation_refused` |

- **`change`** is `{"install": [..], "remove": [..], "update": [..], "edition": ".."}`. The four are
  given together where they belong together, and the result is one generation. `"update": ["*"]` is
  every package that no other one was installed with, except those the edition brought: they move
  with `edition`, the edition to move to (`<version>` of its own, or `<ns>:<name>[@<version>]`). A
  system made without one (`subos new <name> --rootfs --owner ..`) takes its first the same way.
- **What is fetched** is fetched before the home is locked: other commands of the home do not wait
  for it, and what was fetched for a change that fails is there for the next one.
- **An edition** is part of its generation: going back to a generation goes back to the edition it
  is of. A package that moves with the edition serves the programs its version before served; one
  that is new in it takes no program from another package.
- **Prepared** is whole: every link, file and record is there, and nothing in effect has changed,
  the declaration and the lock of the system included. The record's `root` is where the generation
  can be tried, `usr` its `/usr`, `base` the generation it was made from, and `packages` what
  differs, `{"package", "from", "to"}`. A change that fails leaves nothing of itself.
- **`expected`** is required: the generation the caller believes to be in effect (0: none). One made
  meanwhile is not overwritten: the answer is `generation_refused` with `why: "moved"`, `current`
  and `expected`, and the change is prepared again. The other reasons are `absent`, `in_effect`,
  `kept` and `broken`.
- **Going back** is taking an earlier number. It changes the content; what is written in `/etc`,
  `/home` and `/var`, and the declaration, stay. `previous` in `environment_info` is the generation
  the one in effect was made from, not the number before it.
- **`next_run`** in a prepared generation lists the new programs that find a library by the list of
  libraries alone (`{"program", "library"}`). A run that goes on keeps the list it began with, so
  they start from the next run on.
- **What is kept** is the owner's to say where the system states `"enters": "owner"`; elsewhere
  xlings keeps the one in effect, the marked ones and the newest five.

`environment_info` of a system adds `generations`:
`{"current", "previous", "all": [{"number", "base", "state", "created", "reason", "kept", "asked_by"}]}`.
Clauses `ROOT-GEN-PREPARED`, `RUN-STARTS-LATER`.

### 7.1 Capabilities that need the user's confirmation (2026.9.26.1+)

A SubOS's home is user data; deleted, it cannot be recovered. These two
capabilities act only when the caller passes `"yes": true` (meaning **the user
has confirmed**); without it nothing changes, the answer is `E_INVALID_INPUT` with
exitCode 2, the `message` names the directory that would be deleted or taken over
and how much it holds, and the `hint` says this is the user's decision:

| Capability | When it needs `yes` |
|---|---|
| `remove_subos` | always: it deletes the SubOS's home and every file in it |
| `create_subos` | when the target directory exists and is not empty (an unregistered SubOS directory, or an existing one passed as `dir`): `yes` means the user agrees to take it over as it is |

What an agent does: tell the user what the `message` says, and call again with
`"yes": true` only after they agree. Never add `yes` to make the call succeed.

```jsonc
// xlings interface remove_subos --args '{"name":"dev"}'
{"kind":"error","code":"E_INVALID_INPUT","recoverable":true,
 "message":"removing subos 'dev' deletes /home/u/.xlings/subos/dev (home 2.5 GB in 30256 file(s)); nothing was removed",
 "hint":"this needs the user's confirmation. Tell the user what would be deleted; if they ask for it, call remove_subos again with \"yes\": true"}
{"kind":"result","exitCode":2}
```

Every deletion that happens appends a line to
`<XLINGS_HOME>/logs/destructive.ndjson`: the path, the size, how it was confirmed
(`terminal` / `-y` / `yes:true`), the command line and the parent process.

### 7.2 Removed fields

`install_packages` / `plan_install`'s `noDeps` said "Skip dependency installation"
and never did (dependencies were always installed). Since 2026.9.26.1 it is gone
from the schema; `"noDeps": true` is refused (`E_INVALID_INPUT`, exitCode 2), and
`false` or absent behaves as before.

### 7.3 `install_packages`'s `reconfig` (1.4+)

A payload is shared by the whole home, while "configured in a scope (a SubOS or
a project)" is that scope's fact. Since 2026.9.29.1 each scope records
`configured` (`"<ns>:<name>@<version>": <revision>`) in its own `.xlings.json`
([`.xlings.json`](xlings-json.md)). A node's config is not run again when both
hold:

1. the record's revision equals the recipe's current revision;
2. every ledger entry the payload owns is in this scope's `installed[]`.

When the whole closure satisfies both, `install_packages` only activates and
rebuilds the routing table once, and `install_targets` reports
`already_present` as usual.

| Field | Type | Meaning |
|---|---|---|
| reconfig | boolean | `true`: every node in the plan runs config again (the behaviour before 2026.9.29.1). Default `false` |

No record means "not configured": config runs and writes the record, so older
homes migrate on their own. A recipe that changes what its config does raises
`revision`; each scope reconfigures the next time an install touches the package.

## 8. Errors

- **At start-up** (e.g. an unknown capability): an `error` line, then `result`
  (exitCode 1), then exit.
- **While running**: `error` events in the stream; `recoverable=true` means the
  run continues; `recoverable=false` is usually followed by the `result` line.
- **A refusal said as a `diagnostic`** (§6.3.3) that ends the call is also its `error`: `E_UNSUPPORTED`, the message
  the refusal's code and summary, the `hint` its first action's command (*2026.12.29.1*). Before, a call that emitted
  no `error` of its own ended in `E_INTERNAL`, "no error detail on the stream". A version that no entry has
  (`xvm.constraint_unsatisfied`) is `E_NOT_FOUND` (*2026.12.29.2*): the index may predate it.
- **Arguments missing `inputSchema.required`**: `E_INVALID_INPUT`, exitCode 1, the
  capability not run (§3.3.1).
- **A confirmation needed and not given** (2026.9.26.1+): `E_INVALID_INPUT`,
  exitCode 2, nothing changed (§7.1).
- **A dependency that cannot be resolved** (2026.9.26.1+): the `message` starts
  with the dependency chain, e.g. `xim:xmake@3.1.1 -> ncurses: ...`; one failure is
  reported once.
- **An internal exception**: `E_INTERNAL`, exitCode 1.
- **An unpacking failure** (2026.9.20.1+): no longer always `E_INTERNAL` — a
  corrupt archive or an unsupported entry is `E_INVALID_INPUT` (the `hint` says the
  cache was cleared and a retry downloads again); write failures follow §6.1.4.
  Before, `ExtractError`'s kind was lost on the way, and a client could not tell
  "retry" from "free disk space" (openxlings/xlings#376).
- **Cancelled**: exitCode 130.
- **Refused by policy**: exitCode 2. The command was valid and nothing went wrong,
  but xlings will not do it. It is separate from 1 because a client does different
  things: 1 is "something went wrong", 2 is "I will not do this unless you
  explicitly override".

### 8.1 `remove_package` refusing for reverse dependencies (2026.8.8.1+)

When removing the target would break an installed package of the active SubOS
that **directly depends** on it, `remove_package` refuses: it sends
`remove_blocked`, then ends with exitCode 2. Since 1.8 the question is about the
version being removed, and each dependent says why (`reason`):

| reason | when |
|---|---|
| `linked` | it resolved this payload and loads from it: its record names the payload with library directories, one of its scripts (`bin/`, `etc/`) names the payload's path, or it has no record and the payload has libraries |
| `unsatisfied` | it only runs the target's programs, and no other installed version meets the constraint it declared |

A dependent that resolved another version is not affected. One that only runs
the programs and still has a version meeting its constraint does not block (the
CLI names the version that stays).

```json
{"kind":"data","dataKind":"remove_blocked","payload":{
  "subos":"default","name":"glibc","version":"2.39",
  "required_by":[{"name":"xim:binutils","version":"2.42","reason":"linked"},
                 {"name":"xim:llvm","version":"22.1.8","reason":"linked"}]}}
{"kind":"result","exitCode":2}
```

`{"force": true}` skips the check (`remove_plan` / `remove_summary` as usual).

Only **direct** dependants count: a dependant's libdirs enter its payload's RPATH
closure only when declared directly, so a package one hop away has this payload on
no search path, and removing it cannot affect that package through the loader.

### 8.2 Removing every older version (1.8+)

`{"target":"mcpp","older_than":"2026.10.1"}` removes every installed version of
`mcpp` strictly older than the bound, across the home's SubOS, except what is
still in use. It first sends the plan:

```json
{"kind":"data","dataKind":"remove_plan","payload":{
  "name":"mcpp","older_than":"2026.10.1","dry_run":false,"bytes":1843200000,
  "remove":[{"version":"2026.9.30.2","bytes":61440000}],
  "keep":[{"version":"2026.9.10.2","reason":"active in subos 'default'"},
          {"version":"2026.9.3.1","reason":"linked by xim:huxerui@0.3.0"}]}}
```

A version is kept when it is active in a SubOS or a known project, is the
running xlings, or is linked by a dependent (§8.1); a version string that is not
a version is kept and says so. `"dry_run": true` ends there. Otherwise it needs
`"yes": true` (without it, exitCode 2 and nothing changes), then removes each
version and records it in `logs/destructive.ndjson`.

## 9. A complete session

```
$ xlings interface install_packages --args '{"targets":["node@22"],"yes":true}'
```

stdout (one JSON per line):

```json
{"kind":"progress","phase":"resolving","percent":0,"message":"resolving node@22"}
{"kind":"progress","phase":"downloading","percent":25,"message":"node-v22.4.0-linux-x64.tar.xz"}
{"kind":"progress","phase":"downloading","percent":80,"message":"node-v22.4.0-linux-x64.tar.xz"}
{"kind":"log","level":"info","message":"extracting node-v22.4.0-linux-x64.tar.xz"}
{"kind":"progress","phase":"installing","percent":90,"message":"linking shims"}
{"kind":"data","dataKind":"install_summary","payload":{"success":1,"failed":0}}
{"kind":"data","dataKind":"install_targets","payload":{"targets":[{"request":"node@22","namespace":"xim","name":"node","version":"22.4.0","revision":0,"status":"installed","payload_dir":"/home/u/.xlings/data/xpkgs/xim-x-node/22.4.0"}]}}
{"kind":"result","exitCode":0}
```

After `kind: result` the client may close stdin and exit.

## 10. Running a command in a SubOS

`subos_exec` takes `argv` (no shell quoting) and joins the SubOS's running session
when there is one (`subos_start`). Output is sent as `dataKind: subos_exec_output` chunks.
`payload.stream` is `stdout` or `stderr`, `payload.data` the chunk, which may not
end with a newline. An ordinary chunk is UTF-8; a chunk with
`payload.encoding: base64` is decoded first, then its bytes joined to its stream.
A UTF-8 character split across chunks is decoded after joining. The final
`result.exitCode` is the command's own; 125 when it never started, 126 / 127 when
it cannot run / is not found, 124 on a timeout, 128+n for signal n; stdin is not given to the command,
and a `cancel` on the control channel ends the call with `E_CANCELLED` and 130.

```json
{"kind":"data","dataKind":"subos_exec_output","payload":{"stream":"stdout","data":"ready"}}
{"kind":"data","dataKind":"subos_exec_output","payload":{"stream":"stderr","encoding":"base64","data":"/w=="}}
{"kind":"result","exitCode":0}
```

### 10.1 A system in a prefix domain (2026.10.19.2)

A command for a system that lives in a private prefix domain runs there. Asked
through the interface (`subos_command`), it runs in the domain as
`interface subos_command` too and its events -- `data`, `progress`, `log`,
`error` -- come back as this call's (feature `domain_relayed`). Before,
`rollback --list`, `config`, `status`, `ps`, `stop` and the other routed
commands printed their answer on a stdout no reader of NDJSON saw: `luban
history` of such a system was empty. Commands that hand the terminal to a
program (`exec`, `use`, `start`, `log`) are not relayed.

## Network diagnosis (1.13+)

Feature `read_only_queries` guarantees that `interface --version`, `--list`,
`network_endpoints`, `probe_url`, `system_status` and `payload_status` do not
initialize, adopt, upgrade or journal into the selected home. A client that
must preserve an older home probes the handshake in an isolated temporary
home first and skips these queries when the feature is absent.

`network_endpoints` accepts `{}` and emits `dataKind: network_endpoints` with
`payload.endpoints`: entries have `resource`, `region` and `url`. Discovery uses
the same artifact-pointer/Git-source resolver and declared region bases as index
fetching. It does not choose a mirror by latency, clone an index or install tools.
Local index sources produce no endpoint. Custom and project sources are retained.

`probe_url` accepts a required string `url` and optional integer
`socket_timeout_ms` (default 2000, accepted range 1–3000). It emits
`dataKind: network_probe` with `host`, `status`, `http_status`, `elapsed_seconds`,
`proxy` and `reachable`. A diagnosed network failure still returns exit 0; malformed
arguments return 2. `status` distinguishes `reachable`, `reachable_limited`, `timeout`,
`http`, `tls`, `dns`, `proxy`, `connect`, `transfer`, `local`,
`unsupported_transport` and `unsupported_credentials` where the transport can
identify the cause. The result never includes proxy credentials, URL userinfo,
paths or query strings. A successful bounded read of the resource is required;
a host accepting a TCP connection is insufficient.

The probe uses the downloader's HTTPS client, proxy SubOS and TLS checking.
Numeric loopback HTTP uses the downloader's loopback transport for local fixtures;
other plain HTTP is reported as unsupported. Body reads stop at 64 KiB. The socket
budget is not a total DNS/redirect deadline: clients own a wall-clock deadline
and stop the child when it expires. Clients needing several probes share one
budget across discovery and all children. A probe never selects or disables a
source on its own.

`XLINGS_DOWNLOAD_CONNECT_TIMEOUT` and `XLINGS_DOWNLOAD_IDLE_TIMEOUT` are positive
integer seconds, at most 86400. They shorten the caller's existing connect/read
socket budgets; they never increase them. Empty or invalid values preserve the
caller's defaults. Heartbeats on the interface are independent of socket reads
and cannot renew a download's read budget. A socket budget does not bound an
entire index refresh or installation; a client retains its total process deadline.
A program that holds a home through libxlings states them for the call; they reach its
downloads as they reach the programs the call starts (*2026.12.21.1*).

Install `download_progress.payload.files` entries additionally carry `sourceHost`
(authority without credentials, path or query) and `sourceAttempt` (1-based
candidate attempt, zero before a transfer). A mirror retry resets its byte count.
A source change itself emits progress even before any body byte arrives.
Index resources use a 120-second total transfer budget per attempt, independent
of byte progress. Package downloads retain the caller's total process budget.
