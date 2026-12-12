// openhal-host where it has no device source (an image): it says so. The manifest selects this unit.
module openhal.host;

import std;
import openhal;

namespace openhal::host::native {
std::string_view name() { return "none"; }
Listing list(Kind) { return std::unexpected(Unreadable{"openhal-host has no device source for this platform"}); }
}  // namespace openhal::host::native
