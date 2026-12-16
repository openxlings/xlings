# Agents and the Machine Interface

**English** | [简体中文](zh/50-agents-and-machine-interface.md)

Two independent axes: **who reads** the output (a person or an agent) and **how
it is drawn** (text, `--json`, the NDJSON interface). The audience is declared,
never guessed.

## Agent mode

```bash
export XLINGS_AGENT_MODE=1     # or --agent on any command; 0 turns it off
```

In agent mode a command **never waits for input**. A question it cannot answer
becomes a structured error that lists the candidates and the exact option that
answers it, and the command exits 2. Output is plain (no colour, no animation).

```bash
xlings subos remove work --agent     # exit 2: a deletion needs -y, said in the error
xlings subos remove work --agent -y  # the user asked for it: deleted
```

In agent mode an error's first line names its code
(`[error] xim.subos_absent: no subos named 'work'`); the indented lines under it are
facts, then the commands that are the next step. The format of a diagnostic is
[specs/diagnostics](specs/diagnostics.md).

## Learning the commands: `--agent-skill-doc`

Every command answers `--agent-skill-doc` with a sheet written for agents: when
to use it, examples to copy, what it reads and writes, its usual refusals. The
sheets are built into the binary, so they describe the xlings that runs, and
they need no home, project or network. The root's lists every command's.

```bash
xlings --agent-skill-doc
xlings install --agent-skill-doc
xlings subos exec --agent-skill-doc
```

`xlings --command-reference-json` prints the command tree with each command's
effect (`read`, `reversible`, `irreversible`, `external`) and scope (`home`,
`subos`, `host`). A usage error names the closest command or option and the
help to read, and exits 2; another package manager's verb (`uninstall`, `add`,
`upgrade`) is answered with xlings's command, never run.

Every diagnostic has a stable code, listed with its ways out in
[Diagnostic codes](generated/diagnostic-codes.md) (`xlings --diagnostic-codes-json`). In agent
mode the first line starts with the code; each way's command runs as written.
`XLINGS_TRACE=diag` writes each diagnostic's whole record (code, facts, actions) to stderr as one
JSON line, and the interface carries it as the `diagnostic` event.

## Exit status

| status | meaning |
|---|---|
| 0 | success |
| 1 | the command ran and failed |
| 2 | a usage error, or refused before anything ran (a confirmation nobody could give) |
| 13 | only the owner can do it, or the SubOS's policy refuses |
| 75 | a request is queued for the owner's approval |
| 124 | `subos exec --timeout` ran out |
| 125 | `subos exec` or `subos use` failed before entering |

`subos exec` otherwise exits with the status of the command it ran; the rest of
its codes are in [10](10-subos.md). A unit test holds this table to the one the
root sheet prints.

## `--json`

Commands that report state take `--json` and print one JSON document:

```bash
xlings subos status work --json
xlings subos log work --json
xlings index list --json
xlings self doctor --isolation --json
```

## The NDJSON interface

`xlings interface` is a stable protocol over stdin and stdout: one JSON object
per line, every line flushed as it is written. Version **1.13**; the full
contract is [specs/interface-ndjson-v1](specs/interface-ndjson-v1.md).

```bash
xlings interface --version     # {"protocol_version":"1.13"}
xlings interface --list        # every capability, with its JSON Schema
xlings interface install_packages --args '{"targets":["gcc@16.1.0"],"yes":true}'
xlings interface install_packages --args-file ./args.json
```

### Network diagnosis

`network_endpoints` discovers configured remote index resources locally.
`probe_url` checks one resource using the downloader's transport and returns a
sanitized structured result. Neither initializes the home nor installs tools.
Feature `read_only_queries` also guarantees that status queries and the
interface handshake leave the selected home unchanged.
The client owns the total deadline, including endpoint discovery and DNS;
`socket_timeout_ms` only bounds socket operations. The full fields and limits
are in [the protocol](specs/interface-ndjson-v1.md#network-diagnosis-113).

### Events (stdout)

| kind | fields | |
|---|---|---|
| `progress` | `phase`, `percent`, `message` | progress |
| `log` | `level`, `message` | a log line |
| `data` | `dataKind`, `payload` | structured data |
| `prompt` | `id`, `question`, `options`, `defaultValue` | a question for the client |
| `error` | `code`, `message`, `recoverable`, `hint` | an error |
| `heartbeat` | `ts` | after 5 idle seconds |
| `result` | `exitCode`, `data` | the last line |

```json
{"kind":"progress","phase":"download","percent":42,"message":"fetching gcc@16.1.0"}
{"kind":"error","code":"NotFound","message":"unknown capability: foo","recoverable":false,"hint":"run `xlings interface --list`"}
{"kind":"result","exitCode":0,"data":{"installed":true}}
```

### Requests (stdin)

| action | fields | |
|---|---|---|
| `cancel` | — | stop |
| `pause` / `resume` | — | pause and continue |
| `prompt-reply` | `id`, `value` | answer a prompt |

```json
{"action":"prompt-reply","id":"confirm-1","value":"yes"}
```

### Running commands in a SubOS

```bash
xlings interface subos_exec --args '{"name":"agent-ws","sandbox":true,"argv":["make","test"],"timeout":"10m"}'
xlings interface subos_events --args '{"name":"agent-ws","kind":"perm"}'
```

`subos_exec` streams the command's stdout and stderr as they come, in separate
fragments (invalid UTF-8 is marked and base64-encoded); `cancel` stops it.

## Core and surfaces are separate

Core code returns structured results and asks questions only through one port;
it never branches on the audience and never assembles user-facing text. What a
person sees, what `--json` prints, and what the interface streams are three
renderings of the same result — so they do not drift apart.
