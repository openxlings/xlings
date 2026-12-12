module openhal.host;

import std;
import openhal;

namespace openhal::host {

std::string_view Host::name() const { return native::name(); }
Listing Host::list(Kind kind) const { return native::list(kind); }

}  // namespace openhal::host

