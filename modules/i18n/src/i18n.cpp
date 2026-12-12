module xlings.i18n;

import std;
import luban.i18n;
import xlings.platform;

namespace xlings::i18n {

std::span<const Entry> english_catalogue() { return ::luban::i18n::catalogue("xlings", "en"); }

}  // namespace xlings::i18n
