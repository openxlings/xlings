// xlings.guard and xlings.observe (modules/runtime, C1): the confirmation token, the Asker
// port, the journal and redaction. Both were lifted out of src/core with
// their behaviour unchanged; these pin that behaviour at the new seam.
import std;
import xlings.guard;
import xlings.observe;
import xlings.libs.json;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace g = xlings::guard;
namespace o = xlings::observe;
namespace fs = std::filesystem;

namespace {

struct ScriptedAsker : g::Asker {
    g::Reply reply;
    int asked = 0;
    g::Reply ask(const g::Question&) override { ++asked; return reply; }
};

fs::path temp_dir(std::string_view name) {
    auto d = fs::temp_directory_path() / std::format("xlings-guard-observe-{}-{}", name,
        std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(d);
    return d;
}

}  // namespace

Suite Guard__AutoYesConfirmsWithoutAskingAndRecordsTheSpelling{"Guard.AutoYesConfirmsWithoutAskingAndRecordsTheSpelling", [] {
    ScriptedAsker asker;
    auto a = g::ask(asker, {.id = "x", .question = "?"}, true, "-y");
    expect(eq(a.outcome, g::Outcome::Confirmed));
    expect(fatal(static_cast<bool>(a.token)));
    expect(eq(a.token->how(), "-y"));
    expect(eq(asker.asked, 0));
}};

Suite Guard__OnlyAnExplicitYesConfirms{"Guard.OnlyAnExplicitYesConfirms", [] {
    ScriptedAsker yes;
    yes.reply = {.kind = g::Reply::Kind::Chosen, .value = "y"};
    auto a = g::ask(yes, {.id = "x", .question = "?"}, false, "-y");
    expect(eq(a.outcome, g::Outcome::Confirmed));
    expect(eq(a.token->how(), "terminal"));

    ScriptedAsker no;
    no.reply = {.kind = g::Reply::Kind::Chosen, .value = "n"};
    expect(eq(g::ask(no, {.id = "x"}, false, "-y").outcome, g::Outcome::Declined));

    ScriptedAsker cancelled;
    cancelled.reply = {.kind = g::Reply::Kind::Cancelled};
    expect(eq(g::ask(cancelled, {.id = "x"}, false, "-y").outcome, g::Outcome::Declined));

    ScriptedAsker nobody;
    auto n = g::ask(nobody, {.id = "x"}, false, "-y");
    expect(eq(n.outcome, g::Outcome::NobodyToAsk));
    expect(!static_cast<bool>(n.token));
}};

Suite Guard__IsWithinIsLexical{"Guard.IsWithinIsLexical", [] {
    expect(static_cast<bool>(g::is_within("/h/subos/a/home", "/h/subos/a")));
    expect(static_cast<bool>(g::is_within("/h/subos/a", "/h/subos/a/")));
    expect(!static_cast<bool>(g::is_within("/h/subos/ab", "/h/subos/a")));
    expect(!static_cast<bool>(g::is_within("/h/subos/a/../b", "/h/subos/a")));
}};

Suite Observe__JournalAppendsReadsAndRotates{"Observe.JournalAppendsReadsAndRotates", [] {
    auto dir = temp_dir("journal");
    auto file = dir / "logs" / "events.ndjson";
    o::JournalLimits limits{.max_bytes = 200, .keep = 2};
    for (int i = 0; i < 20; ++i)
        expect(fatal(static_cast<bool>(o::append_checked(file, {.kind = o::Kind::Lifecycle, .fields = {{"n", i}}}, limits))));
    expect(static_cast<bool>(fs::exists(file)));
    expect(static_cast<bool>(fs::exists(fs::path(file.string() + ".1"))));
    expect(!static_cast<bool>(fs::exists(fs::path(file.string() + ".3"))));
    auto lines = o::read(file);
    expect(fatal(!static_cast<bool>(lines.empty())));
    expect(eq(lines.back()["n"], 19));
    expect(eq(lines.back()["kind"], "lifecycle"));
    expect(static_cast<bool>(lines.back().contains("ts")));
    fs::remove_all(dir);
}};

Suite Observe__AppendNeverThrowsOnAnUnwritablePath{"Observe.AppendNeverThrowsOnAnUnwritablePath", [] {
    // A path whose parent is a regular file cannot be created.
    auto dir = temp_dir("unwritable");
    std::ofstream(dir / "file") << "x";
    const auto file = dir / "file" / "sub" / "events.ndjson";
    expect(!static_cast<bool>(o::append_checked(file, {.kind = o::Kind::Ops})));
    expect(!static_cast<bool>(o::append_json_checked(file, {{"probe", true}})));
    expect(nothrow([&] { o::append(file, {.kind = o::Kind::Ops}); }));
    fs::remove_all(dir);
}};

Suite Observe__RedactionKeepsNamesOnly{"Observe.RedactionKeepsNamesOnly", [] {
    auto names = o::redact_env({{"GITHUB_TOKEN", "secret-value"}, {"PATH", "/bin"}});
    expect(eq(names, (std::vector<std::string>{"GITHUB_TOKEN", "PATH"})));
    expect(static_cast<bool>(o::looks_secret("GITHUB_TOKEN")));
    expect(static_cast<bool>(o::looks_secret("aws_secret_access_key")));
    expect(!static_cast<bool>(o::looks_secret("PATH")));
    expect(!static_cast<bool>(o::looks_secret("LANG")));
}};

Suite Observe__DestructiveRecordIsNeverRotatedAndCarriesIdentity{"Observe.DestructiveRecordIsNeverRotatedAndCarriesIdentity", [] {
    auto home = temp_dir("destructive");
    o::destructive::set_identity("9.9.9", "xlings subos remove x -y");
    o::destructive::record(home, {.op = "subos-remove", .path = home / "subos" / "x",
                                  .bytes = 10, .files = 1, .confirmedBy = "-y"});
    auto lines = o::read(o::destructive::log_path(home));
    expect(fatal(eq(lines.size(), 1u)));
    expect(eq(lines[0]["op"], "subos-remove"));
    expect(eq(lines[0]["xlings"], "9.9.9"));
    expect(eq(lines[0]["confirmedBy"], "-y"));
    expect(eq(o::destructive::human_bytes(2048), "2.0 KB"));
    fs::remove_all(home);
}};

Suite Observe__FailedRotationDoesNotPretendToStoreAnEvent{"Observe.FailedRotationDoesNotPretendToStoreAnEvent", [] {
    auto dir = temp_dir("rotation-error");
    auto file = dir / "events.ndjson";
    expect(fatal(static_cast<bool>(o::append_checked(file, {.fields = {{"original", true}}}))));
    fs::create_directories(dir / "events.ndjson.1");
    std::ofstream(dir / "events.ndjson.1" / "keep") << "existing evidence";
    expect(!static_cast<bool>(o::append_checked(file, {.fields = {{"next", true}}},
                                    {.max_bytes = 1, .keep = 1})));
    const auto lines = o::read(file, false);
    expect(fatal(eq(lines.size(), 1u)));
    expect(static_cast<bool>(lines.front().contains("original")));
    fs::remove_all(dir);
}};

Suite Observe__ADeviceThatOpensButCannotFlushReportsFailure{"Observe.ADeviceThatOpensButCannotFlushReportsFailure", [] {
    if (!fs::exists("/dev/full")) skip((std::ostringstream{} << "requires a full-device fixture").str());
    expect(!static_cast<bool>(o::append_json_checked("/dev/full", {{"probe", true}}, {.max_bytes = 0})));
    expect(nothrow([&] { o::append_json("/dev/full", {{"probe", true}}, {.max_bytes = 0}); }));
}};
