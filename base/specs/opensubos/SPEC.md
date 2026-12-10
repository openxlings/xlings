# opensubos Specification, version 0.1 (draft)

> Status: draft (checkpoint S1 of the ecosystem design `.agents/docs/2026-12-11-ecosystem-unified-design.md`
> §5, §6, §24.5). Owner: the shared base repository (`luban-os/base`, `specs/opensubos`); until the first export
> point it lives in xlings' split branch under `base/specs/opensubos`. The declarations (types and constants) are
> one package, `opensubos`, that imports only the standard library; xlings and Luban link the same one.

## 0. How to read this

- Clauses are numbered `<chapter>.<n>` and use **must**, **must not** and **may**. Explanatory text is set apart
  from clauses and binds nothing.
- Every **must** names the conformance case that covers it, in brackets; the ID is the one in the requirement
  ledger. A **must** without a case does not pass review.
- An optional part is a named capability (opencaps). An implementation states which it provides; a user decides by
  capability, never by version or platform.
- Every format two programs read carries a `schema`. A reader that meets a newer one refuses and names what to
  upgrade; "could not read" is never "empty".
- The specification names no implementation. Back ends, runners and formats are rows of tables whose shape is
  specified here.

## 1. Model

1.1 A **SubOS** is an environment: content, a view of it, and a kernel it runs on.

| Dimension | Values | Who answers |
|---|---|---|
| content | the workspace (which packages and versions), variables, policy, identity, user data | the content's owner (a package manager for packages and variables; the environment's owner for the rest) |
| view (level) | `overlay`, `sandbox`, `root`, `machine` | the environment's owner |
| kernel | the host's own, or another one in a machine | the environment's owner |

1.2 **Conformance levels.** An implementation conforms to one or more levels; each level has its group of cases.

| Level | A process sees | Mechanism |
|---|---|---|
| `overlay` | the host, plus this environment's program names and variables | a table of program names (shims) |
| `sandbox` | only the granted directories and network | a confined process tree (chapter 13) |
| `root` | its own root: a generation of `/usr`, `/etc`, an identity | a root and a session |
| `machine` | another kernel | a machine (chapter 15) |

1.3 An instance declares its **kind** when it is made: `view` (levels `overlay` and `sandbox`) or `rootfs` (it can
be presented as `/`: levels `root` and `machine`). [ROOT-ROLE-TABLE]

1.4 A **role** is a fact of the running machine: the instance that is `/` now is the `host`; the ones the boot
configuration names are `boot entries`. Every operation on an instance (enter, remove, policy, packages, copy,
boot, export, rollback) must be decided by one table of operation × kind × role, which gives a reason and the
command to run instead when it refuses. [ROOT-ROLE-TABLE]

1.5 **VIEW-KERNEL-EQ.** The same content declaration must give the same root view on every kernel an implementation
supports. [VIEW-KERNEL-EQ]

## 2. The instance directory

2.1 An instance is one directory. Its files belong either to the content's side or to the environment's side:

| File | Side | Schema |
|---|---|---|
| `xlings.toml` (optional) | declaration (a person) | chapter 11 |
| `.xlings.json` | content: selections and records | chapter 10 |
| `instance.json` | environment: kind, presenter, creation facts | `schema` |
| `policy.json` | environment: the policy | chapter 4 |
| `usr`, `etc`, `generations/` | environment: a root's tree (kind `rootfs`) | chapter 8 |

2.2 Each side writes only its own files. A reader of the other side's file must refuse a newer `schema` and name the
program to upgrade. [SHARED-FORMAT-SCHEMA]

2.3 An instance's user data (its home) is the user's: only a confirmed deletion of the instance removes it; derived
state (payloads, shims, generations, registrations) may be rebuilt by any flow. [SUBOS-USERDATA-DELETE]

2.4 `instance.json` names the **presenter**: `overlay` (the content owner writes shims itself) or the name of a
presenter a package declares (chapter 6, interface B). The record must not contain a command. [PRESENTER-BY-NAME]

## 3. The content table

3.1 The **content table** of a scope is a versioned map from logical paths to payloads, plus variables, composed by
one function from the scope's chain (chapter 9). Each entry carries its **origin**: the layer, the file and the
key. [SCOPE-PIN-PRECEDENCE]

3.2 Entries:

| Entry | Fields |
|---|---|
| program | `name`, `identity` (chapter 10), `file` (relative to the payload root), `format`, `runner` (chapter 7) |
| library, header, file | `identity`, `src` (relative to the payload root), `dst` (relative to the root: `usr/`, `etc/` or `share/`) |
| variable | `name`, `op` (`set`, `prepend`), `value`, `source` (`user`, `package`) |

3.3 A **generation** is a content table with an integer number that only rises. A presenter is given a generation;
a failed presentation must leave the previous generation in effect. [PRESENT-KEEPS-PREVIOUS]

3.4 Derived state (shims, a root's `/usr`, cached tables) must not take part in deciding what is in effect; it may
be rebuilt from declarations, selections and the store at any time. [DERIVED-REBUILD]

## 4. Policy

4.1 A **policy** is what an environment's owner allows: a preset, overrides, rules and policy packages. Its input
and output are those of one decision function `decide(policy, operation) → allow | ask | deny`, with a reason.

4.2 The same `decide` must be used for the early answer inside an environment and for the verdict outside it; the
outside verdict is the one that counts. [BROKER-SAME-DECIDE]

4.3 Policy belongs to the `sandbox`, `root` and `machine` levels. An `overlay` implementation has no policy.

## 5. Intent

5.1 An **intent** is what a confined process tree is asked to be, before any back end decides how: the directories
it may read and write (each a source, a name inside and a mode — the shape of an openkal pre-open), whether it has
a network, which job it belongs to, which variables pass. A policy and a call are lowered to an intent by one
function; a back end turns an intent into its own plan and never reads the policy. [INTENT-EQ]

5.2 The lowering is a golden: the same policy and call give byte-identical intents on every host (the intent-eq
fixtures). [INTENT-EQ]

5.3 A grant that may not be given is a refusal in the intent, with its reason; the process tree is then not
started. [ENV-SANDBOX-UNAVAILABLE]

## 6. Interfaces A, B, C

| Interface | Direction | Content |
|---|---|---|
| A packages | the environment's owner calls the content owner | install a plan into a scope; remove; query; preview; the scope's content table |
| B presentation | the content owner calls the scope's owner | a new generation of the content table, to be made what processes see |
| C delegation | a program inside an environment calls outside | an operation it cannot do, with its argv and three streams, judged by the environment's policy |

6.1 **Interface A** is NDJSON over standard streams (the transport of `docs/specs/interface-ndjson-v1.md` §2 to §6).
Every capability takes a `Scope` (chapter 9) and declares in its `outputSchema` the record kinds it emits
(chapter 14). [CAPABILITY-RECORD-CONTRACT]

6.2 **Interface B.** The content owner writes and numbers the generation, then runs the presenter and waits for it.
A presenter is a short process; it must not call interface A (the caller of A is waiting on this change).
[PRESENT-KEEPS-PREVIOUS]

6.3 A presenter's command comes only from an installed package's declaration:
`presents = { <name> = { command = { "${program}", "__present", "${scope}" } } }`. A project's scope is always
`overlay`; another presenter is valid only for an instance inside the home. [PRESENTER-BY-NAME]

6.4 **Interface C.** An environment gives the programs it starts the local endpoint of its broker in one variable.
Without that variable the program is on the host. A request is the argv and the three streams; the answer is an
exit code. A request waiting for the owner's approval exits 75 with its id; a refusal exits 13. [BROKER-SAME-DECIDE]

6.5 **Versions.** Both directions state what they provide and need as opencaps capabilities and compare them in
the handshake; an unmet need names the side to upgrade. [CAPS-HANDSHAKE]

## 7. The format table

7.1 A **program format** is the name of a startable file's format. `native` and `ok` are built-in rows; other
formats are strings a package introduces by declaring that it runs them (`runs`).

7.2 Every platform's native format has a full name `<system>-<architecture>` (`linux-x86_64`, `macos-arm64`,
`windows-x86_64`); `native` is an alias of the full name of the kernel the environment runs on. [FORMAT-FULL-NAME]

7.3 A **runner** is a program that starts a format, with a command template. The table maps a format to its default
runner and is layered along the scope's chain. [RUNNER-SCOPE-CONFIG]

7.4 Resolution is one function: an exact runner version is that version; otherwise the scope's configured runner
for the format, else the built-in row, else the active version of the program in the scope that declares it runs
the format; a candidate that does not meet the program's condition is replaced by the highest installed version
that does, or the run fails as "needs install". [RUNNER-RESOLVE]

7.5 An environment's format table decides which formats it starts natively (a system may register `ok` with its
kernel). [FORMAT-NATIVE-REGISTER]

## 8. The root format

8.1 A root (kind `rootfs`) has `/usr` as the mount point of a generation, recorded in `etc/xlings/usr`
(opencaps `root-layout` level 2).

8.2 `/etc` is the root's own; the files a root needs to boot are written by rules of this chapter (`passwd`,
`group`, `hosts`, the loader cache) and checked by one function. [ROOT-CHECK]

8.3 `boot.json` names the default, fallback and trial boot entries; it has a `schema`. [ROOT-BOOT-JSON]

## 9. Scope

9.1 A **scope** is a value:

```
Scope {
  id         home:<name> | project:<directory>
  declares   the person-written file (chapter 11): a project's root (required); a home layer (optional)
  state      the command-written directory: a home environment's subos/<name>/; a project's <p>/.xlings/
  base       the scope it stacks on, or none
  presenter  overlay, or a presenter's name (6.3)
}
```

9.2 A scope is resolved by one function from the command line, the process environment and the working directory,
in this order: an explicit scope (`--subos`, `-g`), the project, the process's active environment, the home's
active environment. [SCOPE-BASE]

9.3 A scope's **chain** is, top down: the project, its base, the home's global layer, the built-in defaults. The
content table, the format table and the variables are composed along it. [SCOPE-BASE]

9.4 Only the scope module opens a scope's files. [lint: scope paths]

9.5 **Facts.** Every implementation of every level must keep these for the scopes it presents:

| | Fact | Case |
|---|---|---|
| F1 | A writing command whose scope is not the one the shell is in says it first; every result record carries `scope` | `SCOPE-BASE` |
| F2 | A registration that does not resolve to a payload is not installed | `SCOPE-FOREIGN-RECORD` |
| F3 | "in the store" and "in the scope" are two facts; an install never ends on the first alone | `SCOPE-STORE-HIT-REGISTERS` |
| F4 | What is installed can be reached: every program name in the content table has an entry point the dispatch reads from the same table | `DOCTOR-SCOPE-REACH` |
| F5 | The exit code tells the truth: it comes from a check of the new content table against what was asked | `SCOPE-TXN-POSTCONDITION` |

(F6, "a word that looks like an option never becomes data", is the command-line library's.)

9.6 **Transaction.** A command that writes a scope must go through one function: the wanted end state; three
questions (in the store? registered in the scope? in effect?); the steps; a new generation and the presenter; the
check of the new table against the wanted state; the `scope_change` record. No write path returns 0 without the
check. [SCOPE-TXN-POSTCONDITION]

## 10. Records

10.1 A registration records an **identity** and paths **relative to the payload root**, never an absolute path or
a home-prefixed one:

```json
{ "package": "xim:mcpp", "version": "2026.12.7.2", "store": "home",
  "programs": { "mcpp": { "file": "bin/mcpp" } } }
```

10.2 An identity is resolved to a path by the store when the content table is composed; the path is not written
back. A registration another home wrote resolves here or is "not in this home's store", which is an ordinary
"needs install". [SCOPE-FOREIGN-RECORD]

10.3 The kinds of `store`:

| `store` | Identity | Path |
|---|---|---|
| `home` | namespace, package, version | this home's store; a payload taken from an upstream home is a link entry here and is `home` too |
| `system` | as `home` | the store of the system a user view borrows from (a Luban system's `/xlings`) |
| `external` | the absolute path itself | a host program a user registered (an alias outside any payload); it is valid only in the home that wrote it |

10.4 Reading an older record (a path): a path under one of this home's stores becomes that identity; a path the
store's directory shape identifies becomes that identity; anything else is "could not read", named with its fix.
[RECORD-IDENTITY-MIGRATION]

## 11. Declaration

11.1 A person declares an environment in `xlings.toml`. The file means the same at every layer; a declaration comes
before the selections of its layer. [SCOPE-PIN-PRECEDENCE]

11.2 Shared sections (each reader reads the same file):

| Section | Meaning | Read by |
|---|---|---|
| `base` | the scope this one stacks on: not written, `"none"`, or an environment's name | the content owner |
| `[workspace]` | targets and versions, optionally per platform | the content owner |
| `[vars]` | variables (chapter 12) | the content owner; presenters apply them |
| `[runners]` | the runner per format | the content owner |
| `[isolation]` | the intent of a confined environment (chapter 13) | the light-environment kit; presenters |

11.3 A section a reader does not know stops the commands acting on that scope, with the section named; it must not
be ignored. [SCOPE-LEGACY-FILE]

11.4 The content owner's own keys and the mapping of an older file are its own specification (xlings:
`docs/specs/xlings-toml.md`).

## 12. Variables

12.1 Variables are content. Two sources are kept apart: a package's `envs` (removed with the package) and a person's
`vars` for a scope. They are composed into the content table. [SCOPE-VARS]

12.2 For one name: `vars` (upper layer first) > the value already in the process > a package's `set`; `prepend`
joins in front. [SCOPE-VARS]

12.3 The presenter applies them: `overlay` when it dispatches a program; the other levels when they start a process
tree or a session. A declaration changes what runs only through an install. [SCOPE-VARS-PROJECT-INSTALL]

## 13. Light environments

13.1 An **environment** for this chapter is `{ content table, variables, intent }`, and its one operation is
`run(environment, argv, three streams) → exit code`: start a confined process tree and wait for it. The kit that
implements it knows neither packages nor machines. [ENV-SANDBOX-DECLARED]

13.2 Back ends are rows of a table behind one interface (SPI): the kernel abstraction's own confined spawn, external
programs, and what the surrounding environment already provides; a native back end is registered through the same
interface. The first row that can enforce the intent is used. [ENV-SANDBOX-DECLARED]

13.3 When no row can enforce the intent, the program must not start; the diagnostic names what is missing and how
to get it (`env.isolation_unavailable`). It must not run unconfined. [ENV-SANDBOX-UNAVAILABLE]

13.4 Already inside the environment, `run` adds no second layer. [ENV-LAYER-ONLY]

## 14. Result records

14.1 Every capability declares the record kinds it emits. Rendering events (`styled_list`, `table`, `info_panel`,
`tip`, `help`) are not part of the contract; a capability whose only output is rendering does not conform.
[CAPABILITY-RECORD-CONTRACT]

14.2 `installed_packages`: `scope`, and per package `package`, `namespace`, `name`, `version`, `active`,
`programs`, `subos`, optionally `degraded`, `system`, `requested`. [LIST-RECORDS]

14.3 `scope_change`: `scope`, `targets` (each: `package`, `version`, `store`, `registered`, `active`),
`generation`, `satisfied`; a preview gives the same shape with `planned`. [SCOPE-TXN-POSTCONDITION]

14.4 A diagnostic is one shape: `level`, `code`, `summary`, `scope`, `origin`, `facts`, `actions[{label, command}]`,
`nothingChanged`. Every `actions[].command` must run as written and reach its label. [DIAG-ACTIONS-RUNNABLE]

14.5 Records only gain fields; a field never changes meaning.

## 15. The `machine` level

| Clause | Text | Case |
|---|---|---|
| 15.1 | The content table is the guest's root: the same table gives the same root view on `root` and `machine` | `VIEW-KERNEL-EQ` |
| 15.2 | The kernel is content: a package in the content table, its version fixed by the environment's generation | `MACHINE-KERNEL-CONTENT` |
| 15.3 | Variables are put into the program by the machine's first process. `[isolation]` is enforced no weaker than on `sandbox`; a declaration the machine cannot meet (a network the machine has no device for) does not start, with a way out | `MACHINE-ISOLATION` |
| 15.4 | `run(environment, argv, streams)` has the same meaning as on the other levels: the program's exit code comes back unchanged | `MACHINE-RUN-EXIT` |
| 15.5 | The machine's own failures are diagnostics and never pose as the program's exit code: `machine.backend_unavailable`, `machine.boot_timeout`, `machine.kernel_panic`, `machine.channel_lost`, each with a runnable way out; the process exit code is taken from a range reserved for them | `MACHINE-FAILURE-CODES` |
| 15.6 | A machine belongs to one environment: the first run starts it, later runs enter through the control channel, it exits when idle; concurrent first runs start one machine | `MACHINE-SINGLE-START` |
| 15.7 | The control channel accepts only the user who started the machine; the host-side endpoint is protected by that user's permissions | `MACHINE-CHANNEL-OWNER` |
| 15.8 | The host gives the guest only the content table's paths and the declared writable directories; no path the guest names may leave them | `MACHINE-PATH-CONFINED` |

The device profile a machine presents and the execution-context interface its back ends implement are openhal
part two.
