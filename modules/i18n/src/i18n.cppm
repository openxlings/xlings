// xlings.i18n: base's i18n (luban-os/base libs/i18n) as xlings' programs use it --
// the same mechanism as every program (design 2026-10-19 §7), with xlings'
// own words the default domain ("xlings": its keys predate dotted domains)
// and the system's language read through luban.platform (Windows' user
// locale too).
export module xlings.i18n;

import std;
export import luban.i18n;
import luban.platform;

export namespace xlings::i18n {

using ::luban::i18n::Entry;
using ::luban::i18n::Term;
using ::luban::i18n::register_catalogue;
using ::luban::i18n::domains;
using ::luban::i18n::catalogue;
using ::luban::i18n::speaks;
using ::luban::i18n::set_override_env;
using ::luban::i18n::set_language;
using ::luban::i18n::language;
using ::luban::i18n::tr;
using ::luban::i18n::trf;
using ::luban::i18n::check;
using ::luban::i18n::pick;
using ::luban::i18n::register_glossary;
using ::luban::i18n::glossary;
using ::luban::i18n::explain;
using ::luban::i18n::normalize;
using ::luban::i18n::fallback_chain;

// Every key xlings' English catalogue defines (the domain "xlings").
[[nodiscard]] std::span<const Entry> english_catalogue();

}  // namespace xlings::i18n

// In the interface: its initializer runs before any importer's, and it links
// or the program does not.
namespace {
// Before anything asks: xlings' domain is the default one, the system's
// language is the platform's.
[[maybe_unused]] const bool installed_ = [] {
    ::luban::i18n::set_default_domain("xlings");
    ::luban::i18n::set_system_language_source([] { return luban::platform::get_system_language(); });
    return true;
}();
}  // namespace
