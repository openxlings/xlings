module libxlings.network;

import std;
import xlings.core.xim.trust;

namespace libxlings::network {

void set_trust_adopter(std::function<bool(const std::filesystem::path& bundle)> adopt) {
    xlings::xim::trust::set_adopter(std::move(adopt));
}

}  // namespace libxlings::network
