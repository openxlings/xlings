# openhal

Devices: which GPUs, displays, audio endpoints and input devices a machine
has, and what each can do.

```cpp
import openhal;

template <openhal::Source S>
void show(const S& source) {
    if (auto gpus = source.list(openhal::Kind::Gpu))
        for (const auto& d : *gpus) std::println("{} ({})", d.name, d.id);
    else
        std::println("could not read: {}", gpus.error().reason);
}
```

The specification is [`SPEC.md`](SPEC.md); `openhal.conformance` checks a
source against it, and (0.5) a granter: a device given is given whole, or is
unavailable with its reason. openhal is written from two views (SPEC §1.1): the
HAL view, a program using a device through an interface on the bus, and the
kernel view, the devices a machine gives a kernel and the nodes an environment
is given. 0.5 adds terminals and GPUs as devices and giving a device (part three). It depends on nothing but the C++ standard library.

Implementations: `openhal-host` (Linux, macOS, Windows).
