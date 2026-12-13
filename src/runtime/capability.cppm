export module xlings.runtime.capability;

import std;

import xlings.runtime.event_stream;
import luban.runtime.cancellation;

namespace xlings::capability {

export using Params = std::string;
export using Result = std::string;

export struct CapabilitySpec {
    std::string name;
    std::string description;
    std::string inputSchema;      // JSON Schema
    std::string outputSchema;     // JSON Schema
    bool destructive { false };
    bool asyncCapable { true };
    // A read: it changes nothing, and what it answers is its records.
    bool reads { false };
    // The record kinds it emits (data events; interface-ndjson-v1 §7). The listing declares them in
    // its outputSchema (`x-records`); rendering events (styled_list, info_panel, tip, ...) are never
    // records. A read capability declares at least one, and emits each.
    std::vector<std::string> records {};
};

export struct Capability {
    virtual ~Capability() = default;
    virtual auto spec() const -> CapabilitySpec = 0;
    virtual auto execute(Params params, EventStream& stream) -> Result = 0;
    // Cancellable variant — default delegates to 2-arg version; override for cancel support
    virtual auto execute(Params params, EventStream& stream, luban::runtime::CancellationToken* cancel) -> Result;
};

export class Registry {
private:
    std::unordered_map<std::string, std::unique_ptr<Capability>> capabilities_;

public:
    void register_capability(std::unique_ptr<Capability> cap);

    auto get(std::string_view name) -> Capability*;

    auto list_all() -> std::vector<CapabilitySpec>;
};

}  // namespace xlings::capability
