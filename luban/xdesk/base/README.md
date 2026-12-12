# xdesk-base

The parts of the xdesk desktop that need nothing but C++ and the operating
system, each usable on its own:

| Module | What |
|---|---|
| `xdesk.apps` | the applications on the system (desktop entries): found, searched, started |
| `xdesk.config` | a desktop's settings: a profile's defaults and a person's own (INI under the XDG config directories); what a person keeps between sessions -- `state.json` (each workspace's arrangement, the applications' rules) and `keys.json` -- in JSON read and written here |

The system calls (`luban.sysio`) and a terminal's screen (`luban.term`) are base's kits, since Luban
uses them too. Where windows go is `xdesk-layout`; what draws or serves Wayland is `xdesk-compositor`.
