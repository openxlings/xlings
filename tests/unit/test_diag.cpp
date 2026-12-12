// One problem, one severity marker.
//
// The defect these guard against is structural, not cosmetic: `log::` has four
// levels and all four answer "how bad is this", so a call site with a detail to
// add could only emit another line at the same level. Measured before this
// module existed: 74 of 313 error/warn literals (24%) were indented
// continuations, each paying for its own `[error]`/`[warn]` marker.
//
// `render()` therefore produces ONE string with embedded newlines, and the
// tests below assert that shape directly rather than capturing a log stream --
// the logger's own continuation indent is already covered by test_log_line.cpp.
import std;
import xlings.core.diag;
import xlings.libs.json;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using xlings::diag::Action;
using xlings::diag::Diagnostic;
using xlings::diag::Fact;
using xlings::diag::Level;

namespace {

Diagnostic sample_() {
    return Diagnostic{
        .level   = Level::Error,
        .code    = "xvm.not_in_subos",
        .summary = "llvm is not installed in this subos (default)",
        .facts   = { Fact{ "installed elsewhere", "22.1.8, 20.1.7" } },
        .actions = { Action{ "install it here", "xlings install llvm@22.1.8" } },
    };
}

std::size_t line_count_(std::string_view s) {
    return static_cast<std::size_t>(std::ranges::count(s, '\n')) + 1;
}

}  // namespace

// ─── Shape ─────────────────────────────────────────────────
UTest Diag__RendersOneBlockNotSeveralMessages{"Diag.RendersOneBlockNotSeveralMessages", [] {
    const auto text = xlings::diag::render(sample_());
    // Summary first, on its own line: it has to stand alone, because a
    // frontend that shows only one line shows this one.
    expect(static_cast<bool>(text.starts_with("llvm is not installed in this subos (default)")));
    // Facts and actions are continuations of the SAME message.
    expect(eq(line_count_(text), 3u));
    expect(ne(text.find("installed elsewhere"), std::string::npos));
    expect(ne(text.find("xlings install llvm@22.1.8"), std::string::npos));
}};

UTest Diag__DetailRowsAlignOnTheWidestLabel{"Diag.DetailRowsAlignOnTheWidestLabel", [] {
    Diagnostic d = sample_();
    d.facts.push_back(Fact{ "x", "short" });

    const auto text = xlings::diag::render(d);
    // "installed elsewhere" is the widest label; the narrow one is padded to
    // match, so the value column is straight. A hardcoded indent is what
    // `xvm::render()` used to do, and it landed detail at column 18 because
    // the logger was already indenting by the tag width.
    const auto wide = text.find("installed elsewhere");
    const auto narrow = text.find("\n  x ");
    expect(fatal(ne(wide, std::string::npos)));
    expect(fatal(ne(narrow, std::string::npos)));

    const auto valueColumnOf = [&](std::size_t labelStart, std::size_t labelLen) {
        const auto lineStart = text.rfind('\n', labelStart);
        const auto base = (lineStart == std::string::npos) ? 0 : lineStart + 1;
        auto i = labelStart + labelLen;
        while (i < text.size() && text[i] == ' ') ++i;
        return i - base;
    };
    expect(eq(valueColumnOf(wide, std::string_view{"installed elsewhere"}.size()), valueColumnOf(narrow + 3, 1)));
}};

UTest Diag__SourceIsRenderedFirstBecauseItAnswersWhereThisCameFrom{"Diag.SourceIsRenderedFirstBecauseItAnswersWhereThisCameFrom", [] {
    Diagnostic d = sample_();
    d.source = "./.xlings.json  ->  workspace.mcpp";

    const auto text = xlings::diag::render(d);
    const auto from = text.find("from");
    const auto fact = text.find("installed elsewhere");
    expect(fatal(ne(from, std::string::npos)));
    expect(fatal(ne(fact, std::string::npos)));
    // A version the user never typed is unactionable until they know who asked
    // for it, so the origin outranks the evidence.
    expect(lt(from, fact));
    expect(ne(text.find("./.xlings.json"), std::string::npos));
}};

UTest Diag__NothingChangedIsRenderedOnlyWhenPromised{"Diag.NothingChangedIsRenderedOnlyWhenPromised", [] {
    expect(eq(xlings::diag::render(sample_()).find("nothing was changed"), std::string::npos));

    Diagnostic d = sample_();
    d.nothingChanged = true;
    expect(ne(xlings::diag::render(d).find("nothing was changed"), std::string::npos));
}};

// ─── Invariants ────────────────────────────────────────────
UTest Diag__ValidDiagnosticPasses{"Diag.ValidDiagnosticPasses", [] {
    expect(!static_cast<bool>(xlings::diag::validate(sample_()).has_value()));
}};

UTest Diag__ProblemWithoutAWayOutIsRejected{"Diag.ProblemWithoutAWayOutIsRejected", [] {
    Diagnostic d = sample_();
    d.actions.clear();
    // The rule `xvm::errors.cppm` already stated for its own hints, made
    // general: an error nobody can act on is not finished.
    expect(static_cast<bool>(xlings::diag::validate(d).has_value()));

    d.level = Level::Warn;
    expect(static_cast<bool>(xlings::diag::validate(d).has_value()));

    // A Note is a courtesy; there may genuinely be nothing to do.
    d.level = Level::Note;
    expect(!static_cast<bool>(xlings::diag::validate(d).has_value()));
}};

UTest Diag__SummaryMayNotCarryItsOwnMarkerOrSpanLines{"Diag.SummaryMayNotCarryItsOwnMarkerOrSpanLines", [] {
    Diagnostic d = sample_();
    d.summary = "[xlings:use] llvm is not installed";
    expect(static_cast<bool>(xlings::diag::validate(d).has_value()));

    d = sample_();
    d.summary = "llvm is not installed.";
    expect(static_cast<bool>(xlings::diag::validate(d).has_value()));

    d = sample_();
    d.summary = "llvm is not installed\n  here";
    expect(static_cast<bool>(xlings::diag::validate(d).has_value()));
}};

UTest Diag__CodeIsRequiredSoAFindingCanBeSearchedFor{"Diag.CodeIsRequiredSoAFindingCanBeSearchedFor", [] {
    Diagnostic d = sample_();
    d.code.clear();
    expect(static_cast<bool>(xlings::diag::validate(d).has_value()));
}};

// ─── Candidate lists ───────────────────────────────────────
UTest Diag__CandidatesAreNewestFirstNotMapOrder{"Diag.CandidatesAreNewestFirstNotMapOrder", [] {
    // The real bug: `get_all_versions` walks a std::map, so callers printed
    // `0.0.100` before `0.0.24`. Lexicographic order on version strings is
    // not just ugly, it points the user at the wrong version.
    const auto f = xlings::diag::candidates(
        "available", { "0.0.24", "0.0.100", "0.0.9" }, 6);
    expect(eq(f.value, "0.0.100, 0.0.24, 0.0.9"));
}};

UTest Diag__CandidatesAreCappedAndSayHowManyWereDropped{"Diag.CandidatesAreCappedAndSayHowManyWereDropped", [] {
    std::vector<std::string> many;
    for (int i = 1; i <= 20; ++i) many.push_back(std::format("1.0.{}", i));

    const auto f = xlings::diag::candidates("available", many, 3,
                                            "xlings list foo");
    // Silent truncation reads as "that's all of them" -- the failure mode this
    // project keeps rediscovering. Name the remainder and where to see it.
    expect(eq(f.value, "1.0.20, 1.0.19, 1.0.18, +17 more (xlings list foo)"));
}};

UTest Diag__EmptyCandidateListSaysSoRatherThanRenderingBlank{"Diag.EmptyCandidateListSaysSoRatherThanRenderingBlank", [] {
    const auto f = xlings::diag::candidates("available", {}, 6);
    expect(eq(f.value, "(none)"));
}};

UTest Diag__TheRecordIsTheSameObjectAsTheText{"Diag.TheRecordIsTheSameObjectAsTheText", clause{"DIAG-RECORD"}, [] {
    const Diagnostic d{
        .level = Level::Error,
        .code = "xvm.pinned_version_missing",
        .summary = "the declared version of llvm is not installed",
        .source = "project xlings.toml, [deps] llvm",
        .facts = {Fact{"declared", "22.1.8"}},
        .actions = {Action{"install it", "xlings install"}},
        .nothingChanged = true,
    };
    const auto j = xlings::diag::to_json(d);
    expect(eq(j.at("level").get<std::string>(), "error"));
    expect(eq(j.at("code").get<std::string>(), d.code));
    expect(eq(j.at("summary").get<std::string>(), d.summary));
    expect(eq(j.at("source").get<std::string>(), d.source));
    expect(eq(j.at("facts").at(0).at("value").get<std::string>(), "22.1.8"));
    expect(eq(j.at("actions").at(0).at("command").get<std::string>(), "xlings install"));
    expect(j.at("nothingChanged").get<bool>());
    // A note without a source: no source key, the lists empty, the level said.
    const auto note = xlings::diag::to_json(Diagnostic{.level = Level::Note, .code = "scope.elsewhere", .summary = "s"});
    expect(eq(note.at("level").get<std::string>(), "note"));
    expect(!static_cast<bool>(note.contains("source")));
    expect(static_cast<bool>(note.at("actions").empty()));
}};

UTest Diag__AnObserverHearsEveryDiagnosticAsTheObject{"Diag.AnObserverHearsEveryDiagnosticAsTheObject", clause{"DIAG-RECORD"}, [] {
    std::vector<std::string> heard;
    xlings::diag::set_observer([&](const Diagnostic& d) { heard.push_back(xlings::diag::to_json(d).dump()); });
    xlings::diag::emit(Diagnostic{.level = Level::Note, .code = "scope.elsewhere", .summary = "it went to another subos"});
    xlings::diag::set_observer({});
    xlings::diag::emit(Diagnostic{.level = Level::Note, .code = "scope.elsewhere", .summary = "nobody hears this one"});
    expect(fatal(eq(heard.size(), std::size_t{1})));
    const auto j = nlohmann::json::parse(heard.front());
    expect(eq(j.at("code").get<std::string>(), "scope.elsewhere"));
    expect(eq(j.at("level").get<std::string>(), "note"));
}};

