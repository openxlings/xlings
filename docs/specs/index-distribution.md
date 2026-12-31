# Index Distribution

> Status: in force since 0.4.52 (artefacts), 0.4.54 (combined pointers),
> 2026.9.16.1 (region chains, bounded network). Implemented in
> `libxlings/src/core/xim/indexfetch.cppm`, `libxlings/src/core/xim/repo.cppm` (`sync_all_repos`),
> `libxlings/src/core/config.cppm` (resource servers); built and published by
> `tools/build_xim_index_artifact.sh` and `tools/publish_xim_index.sh`.

How an index's content reaches a user's machine. What an index contains is
[the xpkg format](xpkg.md); which snapshot a client may use is the
[index version contract](index-version-contract.md).

## 1. An index is a versioned artefact, not a clone

An index is downloaded over HTTP as an **artefact with a version and a sha256**,
through the same download path as any resource — with its latency ordering and
stall watchdog — instead of `git clone` at run time. git remains the fallback.

Why not git: a git transfer cannot resume, gets no CDN, had no stall detection (a
handshake that completes and then goes silent waited hundreds of seconds), and
cloning 1.7 MB of history to read a 13 KB tree is waste. No mainstream package
manager clones an index from GitHub at run time.

| | git clone (≤ 0.4.51) | artefact |
|---|---|---|
| transport | git packfile: no resume, no CDN | HTTP tar.gz: resumable, CDN-able |
| resilience | proxies in a fixed order, no stall detection | latency ordering, stall watchdog, fall through each candidate |
| integrity | trusts the git origin | **pinned by the pointer's sha256**: any mirror may be untrusted, a lagging one is refused |
| size | 1.7 MB and history for a 13 KB tree | ~95 KB (main), 6–8 KB (sub-indexes) |
| offline / first start | needs the network | can be bundled |

## 2. The artefact contract

```
xim-index[-<sub>]-<ver>.tar.gz        # the index tree (pkgs/, .xpkgindex.json, xim-indexrepos.lua, ...; no .git)
xim-index-pointers.json               # the combined pointer file for every index
```

- **Pointers = one combined file** (a repository file, overwritten by a git push),
  holding every index:
  `{"format_version": 2, "indexes": {"xim": {...}, "awesome": {...}, ...}, "client_latest": {...}}`.
  One fetch returns every pointer (GitCode rate-limits raw requests made in quick
  succession), and a repository file can be overwritten where a GitCode release
  asset cannot. Its fields and history are the
  [index version contract](index-version-contract.md), §4.
- **An artefact is a release asset with a unique version**: created once, never
  overwritten. An index artefact is published once its content is final — a
  second publication under the same name cannot replace the first on GitCode.
- Published to `xlings-res/xim-index` on GitHub and GitCode.
- A custom source's base serves `<last path segment of the base>-pointers.json`.

An index directory managed as an artefact carries `.xlings-index-version` and is
never cloned again.

## 3. Fetching

```
the candidates: the region's servers (the chosen one first), then those of the other regions
  -> the artefact's ordered by measured latency; the pointer's as they are
  -> each candidate in turn (any failure, HTTP 404 included, tries the next);
     one of another host beside it where it has said nothing for 3 s, and the
     first that gives the file is taken
  -> the pointer -> the artefact it names, verified by sha256
  -> unpacked and swapped in atomically (data/xim-pkgindex)
  -> where no candidate gave the artefact: each once more, two seconds later
  -> on failure: the repository itself (git, §6)
```

Index candidates use **GitCode and GitHub directly**, never GitHub proxies: those
often accept the connection and do not serve the resource, sort first on latency,
and cost a timeout each. Every region falls back to the others (2026.12.31.1):
`CN` asks GitCode and then GitHub, `GLOBAL` GitHub and then GitCode. Before, only
`CN` had a second host, and where GitHub did not answer the index was cloned through
a proxy. A host that does not answer is not asked again in the
command (§6); one that times out amid a transfer is tried last (a 404 changes
nothing).

The sha256 comes from the pointer, so a mirror serving an older tarball is
refused and the next candidate used: **correctness never depends on a mirror
being current**.

**What a refresh ends with (2026.12.28.1).** Each index is `updated`, `unchanged` (the snapshot here is the one the pointer
names for this client), `skipped` (the time limit of §6), or `failed`: nothing was fetched, and the copy that was here
serves. A failed index is told as `not refreshed`, with the reason, and never as up to date; the next command asks
again. Clauses `INDEX-NOT-REFRESHED`, `INDEX-ASKED-AGAIN`.

`xlings update` ends with what was asked for:

| Index | Not refreshed |
|---|---|
| the main index | exit code 1 |
| one the home, the project or a client configures (`index_repos`), a sub-index it pins included | exit code 1 |
| a sub-index the main index declares (`awesome`, `scode`, `d2x`) | exit code 0; told with the reason |
| any, skipped by `XLINGS_UPDATE_TIMEOUT` | exit code 0; told with the reason |

`xlings update <package>`, and an install that refreshes the index on its way, tell it and go on with the index there
is; their exit code is their own work's. The time of the last check is recorded when every index that was asked for
answered, so one that cannot be had and was not asked for does not send every command to the network.

## 4. Which source an index uses

`XLINGS_INDEX_SOURCE=git|artifact|auto` (default `auto`):

| Index | `auto` |
|---|---|
| the official main index (remote, the official repository URL), new or already an artefact | **artefact** |
| an official default sub-index (in the main index's `xim-indexrepos.lua`, URL not overridden, not local) | **artefact** |
| an existing **git** main index (an old checkout, a fixture) | stays git |
| a sub-index the user added, overrode, or points at `file://` | git / a local link |

A default sub-index is recognised by "**in the Lua defaults, with the same URL**"
(of any region the file states, whichever the mirror is: `SUBINDEX-ANY-REGION`),
not by "absent from the JSON" — every sync writes the defaults back to
`xim-indexrepos.json`.

## 5. A region is an order of preference, not a choice

Every region object in configuration, `{"GLOBAL": ..., "CN": ...}`, reads as an
**ordered chain of candidates: the mirror decides the order, not the set**.

```
mirror=CN       ->  CN -> GLOBAL -> the rest (in declared order)
mirror=""       ->  GLOBAL -> the rest
unknown mirror  ->  GLOBAL -> the rest
```

| Key | Read as | Note |
|---|---|---|
| `index_repos[].artifact` | **the whole chain** | a failed pointer fetch at the first base (403, 429, offline) tries the next region; git only when all fail |
| `xim.index-base` | **the whole chain** | a self-hosted or offline base gets regional fallback too; once the overrides are exhausted it **never** silently returns to the official servers |
| `["artifact"]` in `xim-indexrepos.lua` | **the whole chain** | a sub-index declares its own artefact source |
| `xim.mirrors.index-repo`, git URLs in `xim-indexrepos.lua` | **the first only** | these name a **git remote**; a clone has one origin |

- Each base derives **its own pointer file name**: two mirror repositories with
  different names would otherwise ask each other for the wrong file.
- A region object **round-trips**: `xim-indexrepos.json` writes back the object,
  not the entry chosen this time.
- `xlings index list` (and `artifact_bases` in `--json`, `list_repos` in the
  interface) shows the order that will be tried.

**The artefact is the mechanism and git the fallback**: the region chain decides
when git's turn comes, never whether there is one.

## 6. Every network step is bounded

| Step | Bound | Override |
|---|---|---|
| a route: one source by way of one host (2026.12.31.1) | 10 s until it answers, all its addresses and attempts together; 20 s without a byte. The same for an index, a package and a file a hook asks for | `XLINGS_DOWNLOAD_CONNECT_TIMEOUT`, `XLINGS_DOWNLOAD_IDLE_TIMEOUT` (they shorten it) |
| one attempt at an index's file | 120 s (index files are small, and there is always another candidate) | `XLINGS_INDEX_HTTP_TIMEOUT=<connect>:<max>`, `off` for the download defaults |
| an HTTP stall | an average below 10 KB/s for 15 s moves to the next candidate | `XLINGS_DOWNLOAD_LOW_SPEED=off\|<bytes>:<secs>` |
| a repository read by xlings (2026.12.23.1) | 10 s until its host takes a connection; a connection that carries nothing for 60 s is given up, as a server computes its answer before the first byte, and for 20 s where another address of the repository is tried after it | `XLINGS_GIT_NETWORK_TIMEOUT=<secs>\|off` |
| a repository read by the machine's git | `GIT_HTTP_LOW_SPEED_LIMIT=1000`, `GIT_HTTP_LOW_SPEED_TIME=60`, `GIT_TERMINAL_PROMPT=0` | `XLINGS_GIT_NETWORK_TIMEOUT=<secs>\|off`; **values the operator set are kept** |
| the refresh for a name the index here does not have (2026.12.31.1) | 20 s in all | — |
| one `xlings update` | 300 s in total; past it the remaining sources are **skipped** and named (their local copies stay) | `XLINGS_UPDATE_TIMEOUT=<secs>\|off` |

**A host that does not answer (2026.12.31.1)** is given up once: the command does
not ask it again, for another index or package either, and says so with the time
it was waited for (`github.com did not answer in 10 s`, `could not be reached`
where the connection was refused at once). One that has given something in this
command is not given up by a later wait. Indexes with one reason are told in one
line. From two seconds on, a wait is said while it lasts, with the host and the
seconds; and where no progress is shown, what has come is said the same way, for an
archive and for a repository, again each time the transfer has lasted twice as long
(`receiving from github.com, 5.0 MB, 30 s`). Clause `ROUTE-BOUND`.

**The answer does not wait for the network.** A name the index here does not have
may have been published since, so the index is refreshed once, within the bound
of the table; without an answer the command ends as for a name that does not
exist, and says the age of the index it looked in and the hosts that did not
answer. Clause `ANSWER-FIRST`.

The git bound is needed because a TCP reachability probe passes for a connection
whose handshake completes and which then goes silent; git's own low-speed pair
aborts a transfer averaging zero bytes.

**Who reads a repository (2026.12.23.1).** An index kept as a repository, and a
package whose source is a `.git` URL, are read by xlings itself, over the
connections of every other download: the same proxy, the same trusted roots, its
progress shown, a stop honoured. No git is needed on the machine. Of a person's
git configuration, `url.<base>.insteadOf`, `http.proxy` and `http.sslCAInfo`
apply, on every system; it is never written. The machine's git is asked where the
library does not serve:

| What | The machine's git |
|---|---|
| an address other than `https`, `http`, `file` and a directory (`ssh://`, `git@host:`) | reads it; a missing one is installed (`xim:git`) unless `XLINGS_NO_AUTO_INSTALL_GIT=1` |
| a repository that asks for a login, or a certificate git was told to accept | is tried where there is one: it may know the credentials |
| files of Git LFS | clones the repository where it can; else their pointers are in place, and that is said |
| anything else that fails (the network, a missing branch, the disk, a stop) | is not asked: it is the same for both |

`XLINGS_COMPACT_GIT_BIN=<path>` states a git that reads every repository in the
library's place. Clause `GIT-SOURCE`.

## 7. Self-hosting and offline

`XLINGS_INDEX_BASE_URL` (environment) or `xim.index-base` in `.xlings.json` (a
string or `{GLOBAL, CN}`) sets the base for pointers and artefacts. A self-hosted
server serves two kinds of static file under it: `xim-index-pointers.json` and
`xim-index[-<sub>]-<ver>.tar.gz`. A local directory or `file://` base serves
offline installs, private mirrors and tests.

A release package bundles `data/xim-pkgindex` as an artefact (no `.git`, with
`.xlings-index-version`), so a fresh install starts on artefacts.

## 8. Compatibility with older clients

Clients up to 0.4.53 read a release-asset pointer, `xim-index[-<sub>]-latest.json`,
not the combined repository file. Publishing still updates that asset on GitHub
(GitCode cannot overwrite; those clients fall back to GitHub), so an old client's
`xlings self update` sees the newest release; after the upgrade it reads the
combined pointer.
