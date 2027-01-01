module xlings.core.diag;

import std;
import xlings.core.log;
import xlings.core.platforms;
import xlings.core.version_order;
import xlings.core.diag.codes;
import luban.journal;
import nlohmann.json;

namespace xlings::diag {

namespace {
bool gShowCodes_ = false;
std::function<void(const Diagnostic&)> gObserver_;
std::function<bool(const Diagnostic&)> gFront_;
}  // namespace

void set_observer(std::function<void(const Diagnostic&)> observer) { gObserver_ = std::move(observer); }

void set_front(std::function<bool(const Diagnostic&)> front) { gFront_ = std::move(front); }

void show_codes(bool shown) { gShowCodes_ = shown; }

namespace {
// As a person reads it, whoever is told: a release's platform is beside its version, and a command can be run as it stands.
Diagnostic said_(Diagnostic d) {
    d.summary = platforms::said(d.summary), d.source = platforms::said(d.source);
    for (auto& fact : d.facts) fact.label = platforms::said(fact.label), fact.value = platforms::said(fact.value);
    for (auto& action : d.actions) action.label = platforms::said(action.label), action.command = platforms::said(action.command);
    return d;
}
}  // namespace

void emit(const Diagnostic& given) {
    const auto d = said_(given);
    // The invariants are checked HERE, not only in the unit test.
    //
    // `validate()` was written first and called only from tests, which meant it
    // constrained the diagnostics the test author invented and none of the ones
    // the product actually emits. Checking on the real path makes it apply to
    // every call site, including ones added later by someone who never reads
    // this file.
    //
    // Reported at debug rather than enforced: a malformed diagnostic still
    // carries a message the user needs, and refusing to print it would turn a
    // style violation into a silent failure -- which is the whole bug class
    // this module exists to remove. `-v` and every e2e run surface it.
    if (auto why = validate(d)) {
        log::debug("[diag] '{}' violates the diagnostic contract: {}",
                   d.code.empty() ? "<no code>" : d.code, *why);
    }

    // And against its row of the code table (§6.4.1), the same way: the scenarios that run every
    // way fail on it, the user still gets the diagnostic.
    if (auto why = luban::diag::check(codes::table(), d)) {
        log::debug("[diag] {}", *why);
    }
    // The whole record, for whoever asks (`XLINGS_TRACE=diag`) and for the operation's journal.
    if (luban::journal::trace_enabled("diag")) luban::journal::trace("diag", to_json(d).dump());
    luban::journal::ops::event("diagnostic", to_json(d));

    const auto text = gShowCodes_ && !d.code.empty() ? d.code + ": " + render(d) : render(d);
    // Note is deliberately info-level: it must not be amber, and it must vanish under `-q` like any
    // other courtesy. The whole point of the level is that it is NOT a warning.
    const auto level = d.level == Level::Error ? log::Level::Error : d.level == Level::Warn ? log::Level::Warn : log::Level::Info;
    log::record(level, text, [&] { return gFront_ && gFront_(d); });
    if (gObserver_) gObserver_(d);
}

[[nodiscard]] Fact candidates(std::string label,
                              std::vector<std::string> versions,
                              std::size_t cap,
                              std::string_view more) {
    version_order::sort_desc(versions);
    return listed(std::move(label), versions, cap, more);
}

[[nodiscard]] Fact listed(std::string label, std::span<const std::string> values,
                          std::size_t cap, std::string_view more) {
    std::string value;
    const auto shown = std::min(cap, values.size());
    for (std::size_t i = 0; i < shown; ++i) {
        if (i) value += ", ";
        value += values[i];
    }
    if (values.size() > shown) {
        // Say what was dropped. A truncated list that looks complete is the
        // failure mode this project keeps rediscovering.
        value += std::format(", +{} more", values.size() - shown);
        if (!more.empty()) value += std::format(" ({})", more);
    }
    if (value.empty()) value = "(none)";
    return Fact{ std::move(label), std::move(value) };
}

}  // namespace xlings::diag
