#!/usr/bin/env python3
"""Runs a command on a pseudo-terminal and says what a person would have seen.

    terminal.py [--size COLSxROWS] [--at SECONDS:EVENT]... [--raw FILE] [--screen] -- COMMAND...

EVENT is a size (`90x12`: the window is changed), `^C`, or `type:TEXT` (typed at the keyboard, with Enter). `--raw` keeps the
bytes the terminal received; `--screen` prints the text that is left, and nothing else. Without it one
JSON object is printed:

    exit      the command's exit status (negative: the signal that ended it)
    ms        how long it ran
    screen    the text left on the terminal, its scrollback included
    frames    how often the row of the region that counts its items was written
    regions   the most copies of the region that stood on the terminal at once
    rows      the most rows the region had
    over      rows of text wider than the window they were written in
    inplace   how often a row was written again where it stood
    same      how often such a row was written with the text it already had
    cursor    whether the cursor was hidden at any time
    modes     whether the terminal's modes are what they were before (null where the system took it away)

The region is recognised by its last row, which counts its items (`42%  3 of 12`, `5 of 12 installed`), and which
nothing else writes.
A row is measured in display columns: a character of East Asian width W or F takes two.
"""
import codecs, fcntl, json, os, pty, re, select, signal, struct, subprocess, sys, termios, time, unicodedata

COUNT = re.compile(r"%  \d+ of \d+|\d+ of \d+ installed")
CONTROL = re.compile(r"\x1b\[([?>]?)([\d;]*)([A-Za-z])|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[78=>]")


def columns(text):
    return sum(0 if unicodedata.combining(c) else 2 if unicodedata.east_asian_width(c) in "WF" else 1 for c in text)


class Screen:
    """Rows of cells with a scrollback; a window over its last rows, which cursor movement cannot leave."""

    def __init__(self, cols, rows):
        self.cols, self.height = cols, rows
        self.lines, self.x, self.y = [[]], 0, 0
        self.frames = self.regions = self.rows = self.over = 0
        self.hidden = False
        self.drawn_at = None
        self.rewritten = False   # a row erased and written again in place, not counted yet
        self.was = ""            # what that row said
        self.inplace = self.same = 0

    def top(self):
        return max(0, len(self.lines) - self.height)

    def resize(self, cols, rows):
        self.cols, self.height = cols, rows
        self.y = max(self.y, self.top())

    def put(self, c):
        width = columns(c)
        if self.x + width > self.cols:
            self.over += 1
            self.newline()
            self.x = 0
        row = self.lines[self.y]
        while len(row) < self.x:
            row.append(" ")
        row[self.x:self.x + max(width, 1)] = [c] + [""] * (width - 1)
        self.x += width

    def newline(self):
        self.y += 1
        if self.y == len(self.lines):
            self.lines.append([])

    def text(self):
        return ["".join(r).rstrip() for r in self.lines]

    def drawn(self):
        """A row of the region was written to its end: counted where it is the one that counts the items."""
        if self.rewritten:
            self.inplace += 1
            self.same += "".join(self.lines[self.y]).rstrip() == self.was
        if COUNT.search("".join(self.lines[self.y])):
            self.frames += 1
            if self.drawn_at is not None:
                self.rows = max(self.rows, self.y - self.drawn_at + 1)
        self.rewritten = False

    def look(self):
        """Called where output pauses: what stands on the terminal now."""
        counted = [i for i, l in enumerate(self.text()) if COUNT.search(l)]
        self.regions = max(self.regions, len(counted))

    def feed(self, data):
        i = 0
        while i < len(data):
            m = CONTROL.match(data, i)
            if m:
                i = m.end()
                # A row written in place ends where the cursor leaves it; its colours do not end it.
                if self.rewritten and m.group(3) in ("A", "B", "J"):
                    self.drawn()
                # A cursor going up begins an update: what stands now stood between two. Inside one, a row
                # that moved up can be on the terminal twice until what is below it is erased.
                if m.group(3) == "A":
                    self.look()
                self.control(m)
                continue
            c = data[i]
            i += 1
            if c == "\r":
                if self.rewritten and self.x > 0:
                    self.drawn()
                self.x = 0
            elif c == "\n":
                self.drawn()
                self.newline()
                self.look()
            elif c >= " ":
                self.put(c)

    def control(self, m):
        kind = m.group(3)
        if m.group(1):
            self.hidden = self.hidden or (m.group(2) == "25" and kind == "l")
            return
        n = max(int((m.group(2) or "1").split(";")[0] or 1), 1)
        if kind == "A":
            self.y = max(self.top(), self.y - n)
            self.drawn_at = self.y   # a region is redrawn from its first row
        elif kind == "B":
            self.y = min(len(self.lines) - 1, self.y + n)
        elif kind == "K":
            self.was = "".join(self.lines[self.y]).rstrip()
            self.lines[self.y] = self.lines[self.y][:self.x]
            self.rewritten = True
        elif kind == "J":
            self.lines[self.y] = self.lines[self.y][:self.x]
            del self.lines[self.y + 1:]
            self.drawn_at = self.y


def main():
    args = sys.argv[1:]
    cols, rows, events, raw, screen_only = 80, 24, [], None, False
    while args and args[0] != "--":
        flag = args.pop(0)
        if flag == "--size":
            cols, rows = map(int, args.pop(0).split("x"))
        elif flag == "--at":
            at, what = args.pop(0).split(":", 1)
            events.append((float(at), what))
        elif flag == "--raw":
            raw = args.pop(0)
        elif flag == "--screen":
            screen_only = True
        else:
            sys.exit(f"terminal.py: {flag}: no such option")
    command = args[1:]
    events.sort()

    screen = Screen(cols, rows)
    main_fd, term_fd = pty.openpty()
    fcntl.ioctl(term_fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    before = termios.tcgetattr(term_fd)

    def own_the_terminal():
        os.setsid()
        fcntl.ioctl(0, termios.TIOCSCTTY, 0)

    start = time.monotonic()
    child = subprocess.Popen(command, stdin=term_fd, stdout=term_fd, stderr=term_fd, preexec_fn=own_the_terminal)
    received, pending, decoder = b"", "", codecs.getincrementaldecoder("utf-8")("replace")
    ended = size = settles = None
    while True:
        now = time.monotonic() - start
        while events and events[0][0] <= now:
            _, what = events.pop(0)
            if what.startswith("type:"):
                os.write(main_fd, what[5:].encode() + b"\r")
                continue
            if what == "^C":
                os.write(main_fd, b"\x03")
                continue
            # A frame composed for the old size may still be on its way: until it has come the screen is as
            # large as the larger of the two.
            size = tuple(map(int, what.split("x")))
            screen.resize(max(screen.cols, size[0]), max(screen.height, size[1]))
            fcntl.ioctl(term_fd, termios.TIOCSWINSZ, struct.pack("HHHH", size[1], size[0], 0, 0))
            settles = now + 0.25
        if settles is not None and now >= settles:
            screen.resize(*size)
            settles = None
        ready, _, _ = select.select([main_fd], [], [], 0.05)
        if ready:
            data = os.read(main_fd, 65536)
            if not data:   # macOS takes the terminal away as its session ends, and says so on every read
                child.wait()
                break
            received += data
            pending += decoder.decode(data)
            # A read may end inside a sequence: what follows its ESC waits for the rest.
            tail = pending.rfind("\x1b")
            cut = tail if tail >= 0 and not CONTROL.match(pending, tail) else len(pending)
            screen.feed(pending[:cut])
            pending = pending[cut:]
        elif child.poll() is not None:
            break
        if ended is None and child.poll() is not None:
            ended = time.monotonic()
        if now > 300:
            os.killpg(child.pid, signal.SIGKILL)
    ms = int(((ended or time.monotonic()) - start) * 1000)
    try:
        same = termios.tcgetattr(term_fd)[:4] == before[:4]
    except termios.error:   # the terminal is gone (macOS): nothing is left to ask
        same = None

    if raw:
        with open(raw, "wb") as f:
            f.write(received)
    screen.look()
    text = screen.text()
    while text and not text[-1]:
        text.pop()
    if screen_only:
        print("\n".join(text))
        sys.exit(child.returncode if child.returncode >= 0 else 128 - child.returncode)
    print(json.dumps({"exit": child.returncode, "ms": ms, "screen": text, "frames": screen.frames, "regions": screen.regions,
                      "rows": screen.rows, "over": screen.over, "inplace": screen.inplace, "same": screen.same, "cursor": screen.hidden, "modes": same}, ensure_ascii=False))


if __name__ == "__main__":
    main()
