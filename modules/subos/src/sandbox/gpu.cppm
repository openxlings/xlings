// GPU device passthrough for bwrap sandbox (`--gpu`).
//
// bwrap's `--dev /dev` creates a fresh tmpfs at /dev with only a hard-
// coded minimal whitelist (null/zero/random/tty/...). Custom character
// devices on the host — notably NVIDIA's /dev/nvidia*, /dev/nvidia-uvm,
// /dev/nvidiactl, /dev/nvidia-modeset and DRM's /dev/dri/* — are NOT
// part of that whitelist and therefore invisible inside the sandbox.
//
// Which nodes this machine has is the host door's answer (`devices gpu`,
// luban.hostdoor.host: H2 of the openkal layered design), not this
// module's: it only turns that answer into bwrap's words -- `--dev-bind`
// for each node (the only flag bwrap accepts for character devices), a
// read-only bind for each view beside them (/sys, for libcuda and nvml to
// enumerate GPUs through /sys/bus/pci/devices).
//
// Refs: .agents/docs/2026-05-22-subos-sandbox-gpu-passthrough.md
module;

export module xlings.subos.gpu;

import std;

export namespace xlings::subos::gpu {

inline std::vector<std::string> passthrough_args(const std::vector<std::string>& nodes,
                                                 const std::vector<std::string>& views) {
    std::vector<std::string> out;
    for (const auto& node : nodes) out.insert(out.end(), {"--dev-bind", node, node});
    for (const auto& view : views) out.insert(out.end(), {"--ro-bind", view, view});
    return out;
}

} // namespace xlings::subos::gpu
