# Roots and Generations

**English** | [简体中文](zh/12-roots-and-generations.md)

A SubOS can be presented **as `/`**: its `/usr` is a view of package payloads,
and its `/etc`, `/home` and `/var` are the machine's own state. The same
declaration can be entered as a sandbox, exported as a container image or a disk,
or booted by a kernel. This is what [Luban](https://github.com/luban-os/luban/blob/main/docs/README.md) builds on; this
chapter is the xlings side.

## A root and its owner

A root is its owner's. xlings owns its content -- which packages it has, at
which versions, installed and configured. Its owner (Luban) decides what the
root is and runs its life: its rollback, its images and its boot. The tree of the
root -- its generations of `/usr`, its `/etc` -- is made by the program that
changes the content, in process, with the root format of base's SubOS service
(`luban.subos.service`). The owner file (`instance.json`: `kind`, `owner`, `enters`) is
written when the root is made; it names no program to run. Presenting starts no
program: the links, `/etc` and the library cache of the loader are written from
the content, also on a machine that could not enter the root.

```bash
luban new box --edition core                 # a root; luban hands xlings its owner file
xlings subos use box                          # enter: uid 0, its own /usr and /etc
xlings subos exec box -- sh -c 'gcc hello.c && ./a.out'
xlings subos exec box -- xlings install -y nginx   # installed inside: in its /usr/bin at once
xlings subos status box                       # the generation, the history, name conflicts
```

`xlings subos new <name> --rootfs` requires `--owner <json>` declaring `"kind":"rootfs"`;
without it the command refuses (`subos.luban_tier`) and names the owner's command.

`"enters": "owner"` states that the owner starts programs in the root, by means of
its own. Making such a root asks nothing of this machine, and `subos use`, `start`
and `exec` answer with the owner's command. Without the key xlings enters it, and a
machine that needs a one-time setup for that is asked before anything is fetched.

| Part | What |
|---|---|
| `/usr` | a generation: a tree of links into payloads — the registered programs and libraries first, then each active package's `bin/` and `lib/` (busybox's applets land in `/usr/bin` this way) |
| `/etc` | filled where missing from the packages' factory files (`usr/share/factory/etc`); system users only added |
| `/home`, `/var`, `/root` | the machine's; no generation changes them |

## Presenting

Every command that changes a root's workspace (`install`, `use`, `remove`) is
presented once, at its end, whatever the number of packages: a rollback goes back
to before the command. xlings writes the next generation of the content table (programs, links, the
view of this home the root sees, the workspace) and the root's presenter makes
it the root. The presenter commits a new generation of `/usr`
(`<subos>/root` points at `root.gen/<k>`; a switch is one rename; a placed
generation is never edited), lays the tree out and fills `/etc`. A presentation
that fails leaves the root at the generation it had; then the packages of the
command are presented one by one: the one the root refuses, and those that need
it, are reported and put back as they were, and the others stay.

A root is presented in process: no program of another product is started. An
owner file that names a presenter (`presenter` in `instance.json`) is the
extension point for views the subsystem does not know: the command a package
declares with `presents = { <name> = ... }` runs on the instance directory
instead, and a presenter no installed package declares is refused. A root an older luban made names `luban`
as its presenter; that name is read as the subsystem's own, so such a root keeps being presented.

`xlings install`, `remove` and `use` make a generation and take it in one step. Its `/usr`, its content table and its
selection belong to one number, and one pointer decides which is in effect: a command that is interrupted leaves the
one before. An owner that tries a change first has it prepared and takes it afterwards
([the interface](specs/interface-ndjson-v1.md), §7.10; 2026.12.31.1).

What is in effect is the generation, not the declaration. After a rollback `xlings list` shows the packages of the
generation, and beside them those that are only declared, with the command for either way:

```text
  ◆ xim:fish@4.9.3      not in effect · declared  Friendly interactive shell
  bring what is declared and not in effect into it: xlings install xim:fish@4.9.3
  declare it no longer: xlings remove xim:fish@4.9.3
```

`xlings subos upgrade` moves a root to another edition as one generation: its packages, its files and the record of the
edition. A package that moves serves the programs its version before served; a package the user moved stays theirs. What
fails leaves the root as it was, and what was fetched is there for the next attempt.

## Rollback, export and boot

These are the presenter's (Luban: [environments](https://github.com/luban-os/luban/blob/main/docs/03-environments.md),
[images](https://github.com/luban-os/luban/blob/main/docs/05-images.md),
[machines](https://github.com/luban-os/luban/blob/main/docs/06-machine.md)):

```bash
luban history box                       # the generations
luban rollback box                      # back one: only the pointer moves
luban rollback box --to 3
luban export box box.tar.gz             # docker import / podman import / wsl --import
luban export box box.iso                # a live ISO: the root in memory
luban write box /dev/sdb                # over that whole drive: a machine starts from it
```

A rollback moves the pointer to an earlier generation, whose selection of packages
goes with it. An export carries the system home
xlings writes for it (`subos __export-home`): the instance becomes the image's
default SubOS, with every payload of its closure and a static xlings.
`xlings subos rollback`, `export` and `boot` name the luban command that does it.

## Domains: where the home is inside the image

On Linux an ordinary user can name the home path an image will have (`--domain`):
xlings builds in a private namespace the user owns, installs the packages at that
logical path, and keeps the data in the user's home. This needs a working bwrap
and user namespaces.

`luban new` makes every Luban system this way: its home is `/xlings` inside,
it shares no payload with the host's SubOS. The systems are Luban's: on the host
`xlings subos list` counts them in one line, `luban ls` lists them, and a command
of xlings that names one changes nothing and gives the `luban` command for it
(`luban enter box -- xlings install jq`). Inside one, its own
xlings sees it and its views, never the domain's other systems. A system
carries its own runtime in its generation (`usr/lib/xlings-abi`), seen at
`/xlings/abi`: two systems on two glibc versions share the same payloads.

## A distribution of your own

```bash
luban new mydistro --edition core
xlings subos exec mydistro -- xlings install -y nginx
xlings subos pack mydistro --as myns:mydistro@1.0      # a SubOS package for your index
xlings subos diff box mydistro                         # what differs
```

[32](32-authoring-a-subos-template.md) and [Luban: editions](https://github.com/luban-os/luban/blob/main/docs/02-editions.md)
cover writing one as a template.

## The system layer

On a multi-user machine an administrator can install packages once for everyone;
each user's own versions come first:

```bash
sudo xlings install --system gcc cmake      # into /xlings, owned by root
cmake --version                              # a user: after their own packages, before the host's
```
