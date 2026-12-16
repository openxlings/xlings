// A project's SubOSes beside one another (design 2026-12-15 D123, D124, docs/specs/xlings-toml.md): the
// default `xlings.toml` and the variants `xlings.<name>.toml` built on it, implicitly or by a `path` the
// file names; what they contribute to one another, the constraints that must hold at once, and the conflicts,
// cycles and missing files that stop a command with the file named.
import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.view.declaration;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace view = xlings::view;
using Json = nlohmann::json;

namespace {

// A directory of project files.
fs::path project_(std::initializer_list<std::pair<std::string_view, std::string_view>> files) {
    const auto dir = fs::temp_directory_path() / std::format("xtest-compose-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    for (const auto& [name, content] : files) tk::write_file(dir / name, content);
    return dir;
}

std::string names_(const std::vector<fs::path>& files) {
    std::string out;
    for (const auto& f : files) out += (out.empty() ? "" : " ") + f.filename().string();
    return out;
}

}  // namespace

UTest ViewCompose__ANameIsAFileAndAFileIsAName{"ViewCompose.ANameIsAFileAndAFileIsAName", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    expect(eq(view::declaration_file("/p").generic_string(), std::string("/p/xlings.toml")));
    expect(eq(view::declaration_file("/p", "ci").generic_string(), std::string("/p/xlings.ci.toml")));
    expect(eq(view::lock_file("/p/xlings.toml").generic_string(), std::string("/p/xlings.lock")));
    expect(eq(view::lock_file("/p/xlings.ci.toml").generic_string(), std::string("/p/xlings.ci.lock")));
    expect(eq(view::variant_of("xlings.ci.toml").value_or("-"), std::string("ci")));
    expect(eq(view::variant_of("xlings.dev-2.toml").value_or("-"), std::string("dev-2")));
    for (const auto* not_one : {"xlings.toml", "xlings..toml", "xlings.a.b.toml", "xlings.-x.toml", "xlings.ci.json", "other.ci.toml"})
        expect(!view::variant_of(not_one).has_value()) << not_one;
    const auto dir = project_({{"xlings.toml", ""}, {"xlings.ci.toml", ""}, {"xlings.docs.toml", ""}, {"xlings.a.b.toml", ""}, {"notes.toml", ""}});
    expect(eq(view::variants(dir).size(), std::size_t{2}));
    expect(eq(view::variants(dir).front(), std::string("ci")));
    expect(eq(view::variants(dir).back(), std::string("docs")));
}};

UTest ViewCompose__TwoConstraintsAreOneThatHoldsForBoth{"ViewCompose.TwoConstraintsAreOneThatHoldsForBoth", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto joined = [](std::string_view a, std::string_view b) { return view::join_constraints(a, b).value_or("-"); };
    expect(eq(joined("^16", "^16"), std::string("^16"))) << "the same text stays as written";
    expect(eq(joined("^16", "16.1"), std::string(">=16.1 <16.2")));
    expect(eq(joined(">=2 <5", ">=3"), std::string(">=3 <5")));
    expect(eq(joined("1.0.0", "^1"), std::string("1.0.0"))) << "an exact version that satisfies the other is the one";
    expect(eq(joined("^1", "1.2.3"), std::string("1.2.3")));
    expect(eq(joined("2.0.0", "^1"), std::string("-"))) << "an exact version outside the other";
    expect(eq(joined("1.0.0", "2.0.0"), std::string("-")));
    expect(eq(joined("<2", ">=2"), std::string("-"))) << "an empty interval";
    expect(eq(joined(">=2", "<=2"), std::string(">=2 <=2"))) << "one version is not empty";
    expect(eq(joined("latest", "latest"), std::string("latest")));
    expect(eq(joined("latest", "1.0.0"), std::string("-"))) << "a name the index keys holds with nothing else";
}};

UTest ViewCompose__AVariantIsBuiltOnTheDefaultWithoutSayingSo{"ViewCompose.AVariantIsBuiltOnTheDefaultWithoutSayingSo", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({
        {"xlings.toml", "[subos]\nname = \"app\"\n\n[dependencies]\ngcc = \"^16\"\nnode = \"22.1.0\"\n\n[envs]\nA = \"1\"\n\n[policy]\nextends = \"private\"\n"},
        {"xlings.ci.toml", "[subos]\nname = \"app-ci\"\n\n[dependencies]\ngcc = \">=16.1\"\npytest = \"8\"\n\n[envs]\nB = \"2\"\n"},
    });
    const auto ci = view::compose(dir / "xlings.ci.toml");
    expect(fatal(static_cast<bool>(ci))) << (ci ? "" : ci.error().message);
    expect(ci->implicit);
    expect(eq(names_(ci->files), std::string("xlings.ci.toml xlings.toml")));
    const auto& ws = ci->settings["workspace"];
    expect(eq(ws["gcc"].get<std::string>(), std::string(">=16.1 <17"))) << "both constraints hold at once";
    expect(eq(ws["node"].get<std::string>(), std::string("22.1.0"))) << "what only the default declares is the variant's too";
    expect(eq(ws["pytest"].get<std::string>(), std::string("8")));
    expect(eq(ci->settings["envs"]["A"].get<std::string>(), std::string("1")));
    expect(eq(ci->settings["envs"]["B"].get<std::string>(), std::string("2")));
    // The boundary is the file's own: the default's [policy] does not move to a variant that has none.
    expect(!ci->settings.contains("policy"));
    expect(eq(ci->declaration.subos->name, std::string("app-ci")));
    // The default is read alone.
    const auto base = view::compose(dir / "xlings.toml");
    expect(fatal(static_cast<bool>(base)));
    expect(!base->implicit);
    expect(eq(names_(base->files), std::string("xlings.toml")));
    expect(base->settings.contains("policy"));
}};

UTest ViewCompose__ABaseNamedByPathReplacesTheDefault{"ViewCompose.ABaseNamedByPathReplacesTheDefault", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({
        {"xlings.toml", "[dependencies]\ngcc = \"^16\"\n"},
        {"xlings.base.toml", "[subos]\nstandalone = true\n\n[dependencies]\nnode = \"22.1.0\"\n"},
        {"xlings.docs.toml", "[dependencies]\nbase = { path = \"xlings.base.toml\" }\nmdbook = \"0.4\"\n"},
        {"xlings.both.toml", "[dependencies]\napp = { path = \"xlings.toml\" }\nbase = { path = \"xlings.base.toml\" }\n"},
    });
    const auto docs = view::compose(dir / "xlings.docs.toml");
    expect(fatal(static_cast<bool>(docs))) << (docs ? "" : docs.error().message);
    expect(!docs->implicit);
    expect(eq(names_(docs->files), std::string("xlings.docs.toml xlings.base.toml")));
    expect(!docs->settings["workspace"].contains("gcc")) << "naming a base is leaving the default";
    expect(docs->settings["workspace"].contains("node"));
    expect(docs->settings["workspace"].contains("mdbook"));
    expect(!docs->settings["workspace"].contains("base")) << "a SubOS is not a package";
    // Several bases, in the order written, each once.
    const auto both = view::compose(dir / "xlings.both.toml");
    expect(fatal(static_cast<bool>(both)));
    expect(eq(names_(both->files), std::string("xlings.both.toml xlings.base.toml xlings.toml")));
    expect(both->settings["workspace"].contains("gcc"));
    expect(both->settings["workspace"].contains("node"));
    // The file's own entry is its own in the reader; the base is named, with the line.
    const auto read = view::read(dir / "xlings.docs.toml");
    expect(fatal(static_cast<bool>(read)));
    expect(eq(read->bases.size(), std::size_t{1}));
    expect(eq(read->bases.front().file, std::string("xlings.base.toml")));
    expect(eq(read->bases.front().line, 2));
    // The default's lock and a variant's are two files.
    expect(eq(view::lock_file(dir / "xlings.docs.toml").filename().string(), std::string("xlings.docs.lock")));
    // A variant is built on the default unless it says it stands alone.
    const auto lone = view::compose(dir / "xlings.base.toml");
    expect(fatal(static_cast<bool>(lone))) << (lone ? "" : lone.error().message);
    expect(eq(names_(lone->files), std::string("xlings.base.toml")));
}};

UTest ViewCompose__ABasedFileIsBuiltOnOnceAcrossADiamond{"ViewCompose.ABasedFileIsBuiltOnOnceAcrossADiamond", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({
        {"xlings.toml", "[dependencies]\ngcc = \"^16\"\n"},
        {"xlings.a.toml", "[dependencies]\nx = { path = \"xlings.toml\" }\nnode = \"22\"\n"},
        {"xlings.b.toml", "[dependencies]\nx = { path = \"xlings.toml\" }\nnode = \"22.1.0\"\n"},
        {"xlings.top.toml", "[dependencies]\na = { path = \"xlings.a.toml\" }\nb = { path = \"xlings.b.toml\" }\n"},
    });
    const auto top = view::compose(dir / "xlings.top.toml");
    expect(fatal(static_cast<bool>(top))) << (top ? "" : top.error().message);
    expect(eq(names_(top->files), std::string("xlings.top.toml xlings.b.toml xlings.a.toml xlings.toml")));
    expect(eq(top->settings["workspace"]["node"].get<std::string>(), std::string("22.1.0")));
}};

UTest ViewCompose__ConstraintsThatCannotBothHoldNameTheirFiles{"ViewCompose.ConstraintsThatCannotBothHoldNameTheirFiles", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({
        {"xlings.toml", "[dependencies]\ngcc = \"^16\"\n"},
        {"xlings.ci.toml", "[dependencies]\n\ngcc = \"<15\"\n"},
    });
    const auto ci = view::compose(dir / "xlings.ci.toml");
    expect(fatal(!static_cast<bool>(ci)));
    expect(eq(ci.error().code, std::string("env.dependency_conflict")));
    expect(eq(ci.error().key, std::string("gcc")));
    expect(eq(ci.error().line, 3));
    for (const auto* piece : {"xlings.toml:", "^16", "xlings.ci.toml:3", "<15", "no version satisfies both"})
        expect(ne(ci.error().message.find(piece), std::string::npos)) << piece << " in " << ci.error().message;
}};

UTest ViewCompose__AVariableTwoBasesDisagreeOnIsTheFilesToSettle{"ViewCompose.AVariableTwoBasesDisagreeOnIsTheFilesToSettle", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const std::string left = "[dependencies]\n\n[envs]\nMODE = \"fast\"\n";
    const std::string right = "[dependencies]\n\n[envs]\nMODE = \"safe\"\n";
    const std::string top = "[dependencies]\nl = { path = \"xlings.l.toml\" }\nr = { path = \"xlings.r.toml\" }\n";
    const auto dir = project_({{"xlings.l.toml", left}, {"xlings.r.toml", right}, {"xlings.top.toml", top},
                               {"xlings.sure.toml", top + "\n[envs]\nMODE = \"safe\"\n"}});
    const auto unsettled = view::compose(dir / "xlings.top.toml");
    expect(fatal(!static_cast<bool>(unsettled)));
    expect(eq(unsettled.error().code, std::string("env.dependency_conflict")));
    expect(ne(unsettled.error().message.find("MODE"), std::string::npos)) << unsettled.error().message;
    expect(ne(unsettled.error().message.find("to say which holds"), std::string::npos)) << unsettled.error().message;
    const auto settled = view::compose(dir / "xlings.sure.toml");
    expect(fatal(static_cast<bool>(settled))) << (settled ? "" : settled.error().message);
    expect(eq(settled->settings["envs"]["MODE"].get<std::string>(), std::string("safe")));
}};

UTest ViewCompose__ByPlatformTheConstraintsJoinPerPlatform{"ViewCompose.ByPlatformTheConstraintsJoinPerPlatform", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({
        {"xlings.toml", "[dependencies]\nnode = \"22\"\ngo = { linux = \"1.22.1\" }\n"},
        {"xlings.ci.toml", "[dependencies]\nnode = { linux = \"22.1.0\" }\ngo = { default = \"^1\", windows = \"1.21.0\" }\n"},
    });
    const auto ci = view::compose(dir / "xlings.ci.toml");
    expect(fatal(static_cast<bool>(ci))) << (ci ? "" : ci.error().message);
    const auto& ws = ci->settings["workspace"];
    expect(eq(ws["node"]["linux"].get<std::string>(), std::string("22.1.0")));
    expect(eq(ws["node"]["default"].get<std::string>(), std::string("22")));
    expect(eq(ws["go"]["linux"].get<std::string>(), std::string("1.22.1"))) << "default is what a platform without its own line gets";
    expect(eq(ws["go"]["windows"].get<std::string>(), std::string("1.21.0")));
}};

UTest ViewCompose__ACycleAMissingFileAndAnOddPathAreRefusedWithTheFile{"ViewCompose.ACycleAMissingFileAndAnOddPathAreRefusedWithTheFile", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({
        {"xlings.a.toml", "[dependencies]\nb = { path = \"xlings.b.toml\" }\n"},
        {"xlings.b.toml", "[dependencies]\na = { path = \"xlings.a.toml\" }\n"},
        {"xlings.lost.toml", "[dependencies]\nx = { path = \"xlings.gone.toml\" }\n"},
        {"xlings.far.toml", "[dependencies]\nx = { path = \"../xlings.toml\" }\n"},
        {"xlings.self.toml", "[dependencies]\nx = { path = \"xlings.self.toml\" }\n"},
        {"xlings.extra.toml", "[dependencies]\nx = { path = \"xlings.toml\", version = \"1\" }\n"},
    });
    const auto says = [&](std::string_view file, std::string_view piece) {
        const auto r = view::compose(dir / file);
        expect(fatal(!static_cast<bool>(r))) << file;
        expect(ne(r.error().message.find(piece), std::string::npos)) << r.error().message;
    };
    says("xlings.a.toml", "built on itself");
    says("xlings.lost.toml", "xlings.gone.toml is not here");
    says("xlings.far.toml", "a file beside this one");
    says("xlings.self.toml", "names the file it is in");
    says("xlings.extra.toml", "and nothing else");
}};

UTest ViewCompose__AHomeSubosDoesNotNameSubosesByPath{"ViewCompose.AHomeSubosDoesNotNameSubosesByPath", tag{"area:scope"}, clause{"SCOPE-VARIANT"}, [] {
    const auto dir = project_({{"xlings.toml", "[dependencies]\nx = { path = \"xlings.ci.toml\" }\n"}});
    const auto r = view::read(dir / "xlings.toml", view::Declares::Environment);
    expect(fatal(!static_cast<bool>(r)));
    expect(ne(r.error().message.find("only a project's files do"), std::string::npos)) << r.error().message;
}};
