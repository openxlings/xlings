# xdesk-base

The parts of the xdesk desktop that need nothing but C++ and the operating
system, each usable on its own:

| Module | What |
|---|---|
| `xdesk.apps` | the applications on the system (desktop entries): found, searched, started |
| `xdesk.config` | a desktop's settings: a profile's defaults and a person's own (INI under the XDG config directories); what a person keeps between sessions -- `state.json` (each workspace's arrangement, the applications' rules) and `keys.json` -- in JSON read and written here |

A terminal's screen (`luban.term`) is base's kit, since Luban uses it too; the system is reached
through `mcpplibs.os`. Where windows go is `xdesk-layout`; what draws or serves Wayland is `xdesk-compositor`.
