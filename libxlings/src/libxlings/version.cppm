// What a program using libxlings asks before it relies on anything else: which contract it is
// linked against and what that contract has. Constants, so the question is answered at compile
// time and by `if constexpr`; no handshake is needed.
export module libxlings.version;

import std;

export namespace libxlings {

// The contract's level. It rises only for a change an existing caller could notice (a removed or
// reshaped name, another meaning); a new name does not raise it, it is listed in `features`.
inline constexpr int api_level = 1;

// What this level offers beyond the names every level has: one word per capability a caller may
// need to test for, stable once published.
inline constexpr std::array<std::string_view, 38> features{
    "events", "package_ref", "home_open", "layout", "index_sync", "index_stage", "index_find",
    "payload_status", "install_plan", "versions", "remove_plan", "installed_list", "network_trust",
    "home_door", "worker", "network_check", "index_adopt", "index_mirror", "index_status",
    "store_collect", "store_upstreams", "store_bundle", "environment_info", "runtime_pin",
    "home_create", "home_upgrade", "scope_project", "home_runner_entry",
    "index_repos", "home_status", "call_variables", "install_keep_selection", "install_declared",
    "home_create_bundle", "store_fetch", "install_stages", "network_trust_roots", "platforms",
};

[[nodiscard]] constexpr bool has_feature(std::string_view name) {
    for (const auto feature : features)
        if (feature == name) return true;
    return false;
}

// The xlings release this library is part of (`YYYY.M.D.N`).
[[nodiscard]] std::string_view release();

}  // namespace libxlings
