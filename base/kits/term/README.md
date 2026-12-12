# term (`luban.term`)

A terminal's screen from the bytes a program writes, and the keys it is sent: text, control
characters and the escape sequences shells and full-screen programs use (xterm's meaning for each)
in, a grid of cells and the replies a program waits for out. What it does not speak is counted, not
guessed.

A kit of base: the standard library only. Luban OS' console (`host/luban-os`) and the desktop's
terminal use it; neither owns it (design `2026-12-12-luban-repos-and-desktop-design.md` §3.2).
