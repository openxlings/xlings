---
name: xlings-download
description: Use when preparing packages for a machine without a network - write their archives and the index snapshots that resolve them to a directory.
---

# xlings download

Writes the archives the named packages need (with what they depend on) to a
directory, and with `--with-index` the index snapshots that resolve them. On
the other machine `xlings install --from <dir>` installs from it.

## Examples

```
xlings download gcc@16 cmake --to ./bundle --with-index
xlings download node --to ./bundle --host windows-x86_64
xlings download jq --to ./bundle --platform openkal
xlings install --from ./bundle gcc -y
```

## Reads, writes, network

- Reads the synced index; downloads archives from the network.
- Writes only the directory given by `--to` (required); installs nothing.
- `--host <os-arch>` picks the archives of another system; `--platform <name>` takes the packages from that platform
  (`openkal`), with what starts them on the host.

## Refusals

- `xim.download_refused`: a package has no archive for that host; the error
  lists them.
- `xim.download_not_carried`: a note listing what the bundle does not carry;
  an install takes it from elsewhere.

## Related

`install --from` (the other side), `index` (snapshots), `config --add-archives` (a directory of archives).
