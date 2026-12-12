# sysio (`luban.sysio`)

What a program needs of the operating system to speak another program's wire protocol itself
(Wayland, opensal.wire): descriptors and `poll`, local sockets that carry descriptors beside the
bytes, shared memory and a mapped file, starting and ending a program. Values in, values out; a
failure is a value, never an exception.

Used by the desktop (xdesk: its compositor and its programs) and by Luban's `opensal-wlr` -- two users,
so it is base's (design `2026-12-12-luban-repos-and-desktop-design.md` §3.2). `mcpplibs.os` starts
programs and carries its own channels; it does not speak a foreign protocol's descriptor passing or
hand out anonymous shared memory, which is why this kit exists.

The system's headers are in the per-target units the manifest selects (`posix.cpp` with `linux.cpp`
or `macos.cpp`; `windows.cpp`, where each call fails as a value). No preprocessor.
