# openhal Specification, version 0.5 (parts two and three: draft)

## 1. Scope

openhal describes devices: which GPUs, displays, audio endpoints and input
devices a machine has, and what each can do. It is the hardware's view: a
program asks *which* device, and several are there at once. Version 0.1
defines enumeration; 0.2 adds audio streams; 0.3 makes displays, input and
clipboards devices on a bus -- a window, a virtual display and a physical one
alike (§6). 0.4 adds part two (§8, §9, draft): the profile of a machine a guest
kernel boots on, and the interface a hypervisor back end implements. 0.5 states the
two views the parts are (§1.1) and adds part three (§10 to §12, draft): terminals
and GPUs as devices, and giving a device to a program or an environment.

### 1.1 Two views

openhal is written from two sides of one device, and the parts follow them.

| View | Who uses the device | How | Part |
|---|---|---|---|
| **HAL** | a program, in user space: a desktop, a player, a terminal emulator, an ok image | a versioned interface on the bus (`device/<kind>/<n>`), served by a provider; the program loads no driver | one, three |
| **kernel** | a kernel: a guest's, or the one an environment's programs reach directly | a device of a machine (virtio, part two), or a device node an environment is given | two, three (§12) |

The HAL view is the position a hardware abstraction layer has above a kernel in
a phone's system: the program speaks a stable interface and the provider speaks
the driver. One kind of device has a shape in each view:

| Kind | HAL view | Kernel view |
|---|---|---|
| display, input | `openhal.display`, `openhal.input` (§6) | virtio-gpu's scanout, virtio-input |
| audio | `openhal.audio` (§5) | virtio-snd |
| terminal | `openhal.terminal` (§10) | the machine's console (virtio-console, §8.4) |
| gpu | `openhal.gpu` (§11) | virtio-gpu with a 3D context (§8.5); a device node given to an environment (§12) |

A program written against openkal (the kernel ABI: streams, files, processes and
sessions, a terminal's mode) reaches devices through the HAL view; openkal does
not name a device.

## 2. Form of the contract

2.1 Several implementations live in one program -- one per platform, a fake in
a test, a remote machine's -- so the contract is a C++ concept, `openhal::Source`.

2.2 The specification holds the declarations and the conformance check. It
holds no implementation and depends on nothing but the standard library.

## 3. Enumeration

3.1 A source lists the devices of one kind: `gpu`, `display`, `audio-output`,
`audio-input`, `input`, `terminal` (0.5).

3.2 It answers with the devices (possibly none), or with *could not read* and
its reason. A failure to read is never an empty list.

3.3 A device has a kind, an id, a name for a person, a vendor (possibly
empty) and traits: what it can do, as named values.

3.4 Traits this version names: `resolution` (`<w>x<h>`, a display), `builtin`
(`1`, a display or audio endpoint inside the machine), `driver` (a GPU's
driver interface: `drm`, `nvidia`, `dxg`, `metal`, `dxgi`), `default` (`1`,
the system's default audio endpoint). 0.5: `terminal-kind` (`console`, `virtual`,
`remote`; a terminal); `driver-version` (a GPU's kernel driver version, which a
user-space driver given with it must match, §12.4); `api` (a GPU's interfaces,
comma-separated: `vulkan`, `gl`, `metal`, `d3d12`).

## 4. Conformance

`openhal::conformance::check(source)` compiles only for a type that satisfies
the concept, and when run, holds that:

4.1 the source names itself;

4.2 a kind it cannot read comes with a reason;

4.3 it lists only devices of the kind asked;

4.4 every device has an id and a name;

4.5 ids are unique within a kind;

4.6 the same devices listed twice have the same ids.

## 5. Audio (0.2)

5.1 A stream carries sound one way between a program and an endpoint: out to
an `audio-output`, in from an `audio-input`, the default one unless named.

5.2 Its samples are signed 16-bit little-endian, the channels interleaved, at
the stream's rate; a message holds whole frames.

5.3 A stream is opened (its number, direction, format, endpoint), carries
samples, may be given a volume (0 to 1, muted or not), and is closed. The
side that cannot open it, or ends it, says so with its reason.

5.4 The values cross a boundary as messages: a kind, a length (4 bytes, big
endian), a payload (`openhal.audio`); a side skips a kind it does not know.
What plays or records them -- a host's audio system, a system's sound server
-- is the implementation's.

## 6. Displays, input and clipboards on a bus (0.3)

6.1 A display is a device a desktop draws on: a machine's monitor
(`physical`), a window that shows a desktop (`window`), memory that keeps the
picture and is seen by nobody (`virtual`), another machine's display
(`remote`). A desktop does not care which.

6.2 On openbus a display is a stream endpoint at `device/display/<n>`
(interface `openhal.display@0.3`), its properties `display-kind`, `mode`
(`<w>x<h>@<scale>`, §6.4), `refresh` (frames a second), `input` (`1`: it gives
input), `system` (the system it shows, when it shows one) and `name`.
Opening it is attaching to it; the stream carries opensal.wire both ways --
frames to it, input and events from it -- and the opening's body names the
role asked (§6.3). Closing it is detaching; arriving and leaving is said on
the bus as offers and withdrawals (hotplug).

6.3 A role is `primary` (the desktop takes its size and density), `mirror <n>`
(it shows display `n`'s picture at its own size), or `extend <n>
<left|right|above|below>` (another output, beside display `n`).

6.4 A mode is `<width>x<height>@<scale>` in device pixels and device pixels a
logical pixel (`1920x1080@1.25`); `<width>x<height>` is scale 1.

6.5 Beside it, `device/display/<n>/control` (interface
`openhal.display-control@0.3`) answers one JSON request: `{"op": "describe"}`
(its kind, mode, role, frames shown, when it last showed one); `{"op":
"capture"}` (the picture as PNG, codec raw); `{"op": "record", "frames": N}`
(the next N frames as PNG, one reply each, their times in a header line);
`{"op": "mode", "mode": "<w>x<h>@<scale>"}` (a virtual display's own size);
`{"op": "input", "events": [...]}` (§6.6, a display that gives input).

6.6 Input is a device too, `device/input/<n>` (interface `openhal.input@0.3`):
pointers, keys, text and wheels as steps -- `{"move": [x, y]}`, `{"button":
"left|middle|right", "down": true|false}`, `{"click": [x, y], "button": B,
"count": N}`, `{"wheel": [dx, dy]}`, `{"key": "<chord>"}` (`Super+s`,
`Ctrl+Shift+v`, `Return`), `{"keydown": K}`, `{"keyup": K}`, `{"text": "..."}`
(typed as a window types it: a keyboard's characters as its keys, Shift
around a shifted one, the rest as an input method's text), in logical pixels
of the display they go to. A virtual display's input is
this; a person's and an agent's input reach a desktop the same way.

6.7 A clipboard is a service of its region (luban.clipboard@1, Luban OS
design 2026-10-24 §8): read, write, changed. openhal names it; a platform's
clipboard is one implementation, a desktop's another.

## 7. Matters this version does not settle

Device events of devices that are not on a bus, and any other operation on a
device than those stated. Giving a device to a program or an environment is part
three (0.5, §12).

# Part two: machines (0.4, draft)

Part one describes the devices a machine has. Part two describes a machine
itself: what a guest kernel finds when it boots on one (§8, the machine
profile), and the interface a hypervisor back end implements so that one
portable implementation of the devices runs on every host (§9, the execution
context). Design: `.agents/docs/2026-12-11-ecosystem-unified-design.md` §22,
§24.3, §24.4. Each clause names its conformance case in brackets.

## 8. The machine profile

8.1 **Processors and memory.** A machine gives the guest one or more processors
and one range of memory; the count and the size are given by whoever starts it,
and the guest reads them from the boot information. [MACHINE-PROFILE-BOOT]

8.2 **Boot.** The kernel is placed into memory and started directly: no
firmware, no disk image. The boot information (memory layout, command line,
where the devices are) follows the architecture's boot convention.
[MACHINE-PROFILE-BOOT]

8.3 **Interrupts and timers.** The architecture's standard interrupt
controller and timer, provided by the back end or the kit; the guest needs no
driver written for this machine. [MACHINE-PROFILE-BOOT]

8.4 **Required devices**, each driven as virtio: a console; a random source; the
root, read-only; one writable shared directory; a control channel (a byte
stream). [MACHINE-PROFILE-DEVICES]

8.5 **Optional devices:** network, block, display, input, sound, gpu (0.5:
virtio-gpu with a 3D context, `virgl` for GL or `venus` for Vulkan, the protocol
§11 carries in the HAL view). Each is a named capability; the guest discovers them
through part one's enumeration.

8.6 **Discovery** follows the architecture's convention (a device tree on arm64,
the command line and ACPI-free probing on x86_64), written per architecture
below; the profile states which devices can be found, not how a kernel looks.

| Architecture | Boot convention | Devices found by |
|---|---|---|
| x86_64 | the Linux boot protocol's zero page and command line, 64-bit entry | `virtio_mmio.device=` entries on the command line |
| arm64 | the arm64 image header; a flattened device tree in memory, its address in `x0` | `virtio,mmio` nodes in the device tree |

8.7 **Ending.** The guest may ask to power off or reboot; the machine gives the
host side how it ended (opensubos 15.5). [MACHINE-FAILURE-CODES]

8.8 **Not specified:** how a device is implemented on the host side, which
hypervisor is used, which kernel runs in the guest.

8.9 **Sharing directories.** The root and the writable share are served with
9P2000.L over virtio (`virtio-9p`): one protocol for both, the root exported
read-only. The server opens every name relative to the directory it was given,
so a name the guest sends cannot leave it (opensubos 15.8). A FUSE-over-virtio
share (`virtio-fs`) is a later capability, not part of the required set.
[MACHINE-PATH-CONFINED]

Devices are driven as virtio rather than by a protocol of this specification's
own for two reasons: every kernel has the drivers, and another implementation
that stands on this profile later writes them once.

## 9. The execution context

9.1 **Verbs.** A back end implements five verbs; the hypervisor interfaces of
Linux, macOS and Windows each map onto them directly. [EXEC-CONTEXT-CAPS]

```
create(memory size, processor count) -> machine
map(machine, guest address, host memory range)
vcpu(machine, index)                 -> processor
run(processor)                       -> stop reason
interrupt(machine, line, level)
```

9.2 **Stop reasons.**

| Reason | Meaning | Profile |
|---|---|---|
| `io` | the guest accessed a device address; carries the address, direction and data | machine |
| `halt` | a processor waits for an interrupt (not returned while the back end waits itself) | machine |
| `shutdown` | the guest asked to power off or reboot | machine |
| `interrupted` | the host side asked this processor to stop | both |
| `fault` | an error the back end cannot handle; carries the back end's reason | both |
| `syscall`, `pagefault` | a user context made a system call, or faulted (numbers reserved; not implemented in this version) | user context |

| Clause | Text | Case |
|---|---|---|
| 9.3 | Only integers, byte ranges and opaque handles cross the interface; no type of the host system appears on it | `EXEC-CONTEXT-CAPS` |
| 9.4 | A back end states its version and its capability bits (the processor limit, whether it runs inside another machine, the profiles it supports); what it cannot do is refused at `create`, naming what is missing, never midway through a run | `EXEC-CONTEXT-CAPS` |
| 9.5 | `run` can be interrupted from another thread and then returns `interrupted` | `EXEC-CONTEXT-CAPS` |
| 9.6 | Apart from 8.3's interrupt controller and timer, a back end does not interpret devices: every device access comes back as `io` and is answered by the portable code | `EXEC-CONTEXT-CAPS` |
| 9.7 | Emulation is a back end whose capability bits do not include `hardware`; it passes the same cases as the hardware back ends | `EXEC-CONTEXT-CAPS` |

9.8 **Back ends are rows of a table** (`kvm`, `hvf`, `whp`, and emulation).
Which row is a host's default is decided by its conformance and performance on
that host, not by this specification.

# Part three: devices given (0.5, draft)

Parts one and two say which devices there are and what a machine gives a kernel.
Part three says how a device reaches whoever uses it: a terminal a program runs
on (§10), a GPU a program draws with across a boundary (§11), and a device given
to a program or to an environment (§12). Design:
`.agents/docs/2026-12-11-openkal-layered-architecture-design.md` §4.2 (D28, D30).

## 10. Terminals

10.1 A terminal is a device a program reads what is typed from and writes text to,
of the kind `terminal`: a machine's console (`console`), one a provider makes for a
program and relays (`virtual`, a pseudo-terminal), another machine's (`remote`).
The program on it does not care which.

10.2 On the bus a terminal is a stream endpoint at `device/terminal/<n>`
(interface `openhal.terminal@0.5`), carrying bytes both ways: what the program
writes, out; what is typed, in.

10.3 Beside it, `device/terminal/<n>/control` answers one JSON request:
`{"op": "open", "cols": C, "rows": R}` (a provider of virtual terminals makes one
and answers its number); `{"op": "resize", "cols": C, "rows": R}`;
`{"op": "start", "argv": [...], "env": {...}, "cwd": "..."}` (a program started on
the terminal: it is the program's controlling terminal and its three streams);
`{"op": "describe"}`. A program's end is an event on the control stream, with its
status. [TERMINAL-START]

10.4 **Starting a program on a terminal is the provider's operation**, not one of
openkal's: on one system a pseudo console is attached when a program is started and
is not a stream that can be handed over afterwards, so only whoever starts the
program can put it on the terminal. openkal gives the provider what it needs of the
kernel: a session of its own and the terminal's foreground (openkal 0.26.3, clauses
7.20 and 7.21).

10.5 A machine's console in the kernel view (§8.4) is offered in the HAL view as a
`console` terminal by whoever runs the machine.

## 11. GPUs across a boundary

11.1 A program that has the GPU's driver (a native program of the system) uses
the GPU through it; openhal does not stand between them. A program that cannot
load the driver -- an ok image, which imports no library of the system (openkal
clause 12), a guest kernel's programs -- uses a GPU across a boundary.

11.2 In the HAL view a GPU is a stream endpoint at `device/gpu/<n>` (interface
`openhal.gpu@0.5`). Opening it names the protocol of the commands it carries:
`venus` (Vulkan) or `virgl` (GL), the same two a virtio-gpu 3D context carries in
the kernel view (§8.5). A provider, a renderer on the host with the GPU's driver,
executes them. One renderer serves a guest's virtio-gpu and an ok image's stream
alike. [GPU-PROTOCOL]

11.3 What the program draws reaches a person through a display (§6): the renderer
presents to a display endpoint, or returns frames on the stream for the program to
send there.

11.4 Not settled in 0.5: how memory both sides map is shared (a blob of the
machine's memory in the kernel view; the bus's shared memory in the HAL view), and
synchronisation beyond the command stream's order.

## 12. Giving a device

12.1 A grant names a device (its kind and id, §3.3), a holder -- a program, or an
environment (a SubOS's `sandbox`, `root` or `machine`, opensubos) -- and what the
holder may do with it, as named rights: `render`, `compute`, `display`, `capture`,
`input`, `exclusive`.

12.2 The answer is the grant as given, or *unavailable* with its reason. A grant is
never given in part: a right that cannot be given makes the whole grant unavailable,
naming the right. [GRANT-WHOLE]

12.3 What a grant becomes depends on the view the holder uses the device through:

| Holder | View | The grant is |
|---|---|---|
| a program on the bus | HAL | the endpoint, which the holder may open |
| `sandbox`, `root` | kernel | the device's nodes in the environment (on Linux, a GPU's render and card nodes, and what its driver reads in `/sys`), and the user-space driver the environment's runtime carries (§12.4) |
| `machine` | kernel | a device of the machine (part two, §8.5) |

12.4 A user-space driver must match the kernel driver of the device it drives
(trait `driver-version`). An environment given a GPU in the kernel view therefore
carries that driver as part of its runtime, taken from the host or from the
package index by the driver's family and version -- never copied per program.

12.5 openhal states what a grant is; carrying it out is the host door's (the
host's door for an environment, design §9.3) or the provider's (for a bus
endpoint). A grant that was carried out in part is a failure, reported with what
was not done.

