module libxlings.version;

import std;
import xlings.core.config;

namespace libxlings {

std::string_view release() { return xlings::Info::VERSION; }

}  // namespace libxlings
