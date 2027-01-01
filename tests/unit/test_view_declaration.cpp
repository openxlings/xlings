// A scope's declaration, xlings.toml (design 2026-12-15, docs/specs/xlings-toml.md): the closed vocabulary of
// its tables, what it refuses with its line and the nearest name, and the file written from a person's .xlings.json.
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

fs::path file_(std::string_view name, std::string_view content) {
    const auto dir = fs::temp_directory_path() / std::format("xtest-declaration-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    tk::write_file(dir / name, content);
    return dir / name;
}

// A file that is refused: the message names `says`, and the error carries the parts a diagnostic needs.
view::ReadError refused_(std::string_view content, view::Declares of, std::string_view says) {
    const auto d = view::read(file_("xlings.toml", content), of);
    expect(fatal(!static_cast<bool>(d))) << content;
    expect(ne(d.error().message.find(says), std::string::npos)) << d.error().message;
    return d.error();
}

}  // namespace

UTest ViewDeclaration__TheTablesAreReadInTheLoadersShape{"ViewDeclaration.TheTablesAreReadInTheLoadersShape", tag{"area:scope"}, clause{"SCOPE-BASE"}, [] {
    const auto file = file_("xlings.toml", R"(# the tools
[subos]
name = "app"
version = "0.3.0"
authors = ["a", "b"]

[dependencies]
mcpp = "2026.12.7.2"
gcc = "^16"
node = { linux = "24.21.0", default = "22.11.0" }
"myteam:cpp-tools" = ">=1.2 <2"

[[index]]
name = "mine"
url = "https://example.invalid/index.git"

[extensions.luban]
settings = { desktop = "lxqt" }
)");
    const auto d = view::read(file);
    expect(fatal(static_cast<bool>(d))) << (d ? "" : d.error().message);
    expect(fatal(d->subos.has_value()));
    expect(eq(d->subos->name, std::string("app")));
    expect(eq(d->subos->version, std::string("0.3.0")));
    expect(eq(d->subos->kind, std::string("view")));
    expect(eq(d->subos->authors.size(), std::size_t{2}));
    // `[dependencies]` is the loader's workspace; a constraint is kept as written.
    expect(eq(d->settings["workspace"]["mcpp"].get<std::string>(), std::string("2026.12.7.2")));
    expect(eq(d->settings["workspace"]["gcc"].get<std::string>(), std::string("^16")));
    expect(eq(d->settings["workspace"]["node"]["default"].get<std::string>(), std::string("22.11.0")));
    expect(eq(d->settings["workspace"]["myteam:cpp-tools"].get<std::string>(), std::string(">=1.2 <2")));
    expect(eq(d->settings["index_repos"][0]["name"].get<std::string>(), std::string("mine")));
    expect(eq(d->extensions["luban"]["settings"]["desktop"].get<std::string>(), std::string("lxqt")));

    // A file with no table at all is a project that declares nothing.
    const auto empty = view::read(file_("xlings.toml", ""));
    expect(fatal(static_cast<bool>(empty)));
    expect(!empty->subos.has_value());
    expect(empty->settings["workspace"].empty());
}};

UTest ViewDeclaration__TheOtherTablesAreReadToo{"ViewDeclaration.TheOtherTablesAreReadToo", tag{"area:scope"}, clause{"SCOPE-ENVS"}, [] {
    const auto d = view::read(file_("xlings.toml", R"([envs]
ANDROID_HOME = "${home}/Android/Sdk"
PATH = { prepend = "${projectdir}/tools" }

[runners]
ok = "xim:okrun@0.7.3"

[bindings."editor"]
git = "follow"

[bindings."llama.cpp"]
ggml = "bound"

[policy]
extends = "private"
grants = ["gpu"]
net = "none"
mounts = ["${home}/Android/Sdk:ro", "tools:/opt/tools:rw"]
no_degrade = true
)"));
    expect(fatal(static_cast<bool>(d))) << (d ? "" : d.error().message);
    expect(eq(d->settings["envs"]["PATH"]["prepend"].get<std::string>(), std::string("${projectdir}/tools")));
    expect(eq(d->settings["runners"]["ok"].get<std::string>(), std::string("xim:okrun@0.7.3")));
    // The nested form is flattened to the loader's `<package>.<dependency>`.
    expect(eq(d->settings["bindings"]["editor.git"].get<std::string>(), std::string("follow")));
    expect(eq(d->settings["bindings"]["llama.cpp.ggml"].get<std::string>(), std::string("bound")));
    expect(eq(d->settings["policy"]["extends"].get<std::string>(), std::string("private")));
    expect(eq(d->settings["policy"]["grants"][0].get<std::string>(), std::string("gpu")));
    expect(d->settings["policy"]["no_degrade"].get<bool>());
}};

UTest ViewDeclaration__WhatItCannotReadIsNamedWithItsLine{"ViewDeclaration.WhatItCannotReadIsNamedWithItsLine", tag{"area:scope"}, clause{"SCOPE-LEGACY-FILE"}, [] {
    using view::Declares;
    refused_("[dependencies]\nmcpp = \n", Declares::Project, "xlings.toml:2");               // not TOML: its line
    // The shortest texts a parser may read past its tokens on: refused like any other, with their line.
    for (const auto* text : {"[}", "[[[", "m=[}", "e=\"\"\n[."}) refused_(text, Declares::Project, "is not TOML");
    refused_("[dependencies]\nnode = { solaris = \"1\" }\n", Declares::Project, "platform 'solaris' is not linux, macosx, windows, openkal or default");
    refused_("[dependencies]\nnode = { linux = \"1\", path = \"x\" }\n", Declares::Project, "names a SubOS by");
    refused_("[dependencies]\ngcc = \">=\"\n", Declares::Project, "is not a version or a constraint");
    refused_("[dependencies]\n\"a:b:c\" = \"1\"\n", Declares::Project, "is not a package");
    refused_("[envs]\nA = 1\n", Declares::Project, "A is a value, or { prepend = ");
    refused_("[runners]\ndemo = { command = [\"x\"] }\n", Declares::Project, "is `native` or a runner's package");
    refused_("[bindings]\n\"editor.git\" = \"follow\"\n", Declares::Project, "write [bindings.\"editor\"] with git = \"follow\" under it");
    refused_("[bindings.editor]\ngit = \"linked\"\n", Declares::Project, "is `bound` or `follow`");
    refused_("[subos]\nname = \"-x\"\n", Declares::Project, "name is letters, digits");
    refused_("[subos]\nkind = \"vm\"\n", Declares::Project, "kind is `view` or `rootfs`");
    refused_("[subos]\nfrom = \"luban:core\"\n", Declares::Project, "set kind = \"rootfs\" with it");
    refused_("[policy]\nnet = \"lan\"\n", Declares::Project, "net is `host`, `nat`, `none` or `proxy`");
    refused_("[policy]\nnet = \"proxy\"\n", Declares::Project, "needs proxy");
    refused_("[policy]\nmounts = \"/\"\n", Declares::Project, "mounts is a list");
    refused_("[policy]\ngrants = [\"teleport\"]\n", Declares::Project, "'teleport' is not a grant");
    refused_("[policy]\nextends = \"legacy\"\n", Declares::Project, "extends is a preset");
}};

UTest ViewDeclaration__AWordNearAKnownOneIsNamed{"ViewDeclaration.AWordNearAKnownOneIsNamed", tag{"area:scope"}, clause{"SCOPE-LEGACY-FILE"}, [] {
    using view::Declares;
    // The vocabulary is closed: an unknown table stops the commands, with the nearest name (distance two at most).
    auto e = refused_("[env]\nA = \"1\"\n", Declares::Project, "'env' is not a table xlings.toml has");
    expect(eq(e.did_you_mean, std::string("envs")));
    expect(eq(e.key, std::string("env")));
    expect(eq(e.line, 1));
    expect(eq(e.code, std::string("scope.declaration_unreadable")));
    e = refused_("[dependencies]\ngcc = \"16\"\n\n[polcy]\n", Declares::Project, "did you mean policy");
    expect(eq(e.line, 4));
    e = refused_("[policy]\nnetwork = \"host\"\n", Declares::Project, "'network' is not a key of [policy]");
    expect(eq(e.did_you_mean, std::string("net")));
    // A name the vocabulary replaced says what it became.
    refused_("[workspace]\nmcpp = \"1\"\n", Declares::Project, "[workspace] is [dependencies]");
    refused_("[vars]\nA = \"1\"\n", Declares::Project, "[vars] is [envs]");
    refused_("[isolation]\nnetwork = false\n", Declares::Project, "[isolation] is [policy]");
    refused_("base = \"none\"\n", Declares::Project, "base is gone");
    refused_("project = false\n", Declares::Project, "project is gone");
    refused_("mirror = \"CN\"\n", Declares::Project, "a person's setting: [xlings] in the home's xlings.toml");
    refused_("colour = \"red\"\n", Declares::Project, "'colour' is not a table xlings.toml has");
}};

UTest ViewDeclaration__AGrantBeyondThePresetsLimitIsRefusedNamingBothLines{"ViewDeclaration.AGrantBeyondThePresetsLimitIsRefusedNamingBothLines", tag{"area:scope"}, clause{"ENV-SANDBOX-DECLARED"}, [] {
    using view::Declares;
    const auto e = refused_("[policy]\nextends = \"locked\"\ngrants = [\"gpu\"]\n", Declares::Project,
                            "grant gpu is not within the locked preset's limit (extends, line 2); it allows no grant");
    expect(eq(e.code, std::string("env.grant_not_allowed")));
    expect(eq(e.line, 3));
    // Within the limit: the default preset allows it.
    expect(static_cast<bool>(view::read(file_("xlings.toml", "[policy]\ngrants = [\"gpu\"]\n"))));
}};

UTest ViewDeclaration__EachFileReadsItsOwnTables{"ViewDeclaration.EachFileReadsItsOwnTables", tag{"area:scope"}, clause{"SCOPE-BASE"}, [] {
    using view::Declares;
    // An environment of the home declares its tools and boundary; the home, its settings (D113).
    const auto env = view::read(file_("xlings.toml", "[dependencies]\nmcpp = \"2026.12.7.2\"\n"), Declares::Environment);
    expect(fatal(static_cast<bool>(env))) << (env ? "" : env.error().message);
    expect(eq(env->settings["workspace"]["mcpp"].get<std::string>(), std::string("2026.12.7.2")));
    const auto home = view::read(file_("xlings.toml", "[xlings]\nmirror = \"CN\"\nlang = \"zh\"\nui_mode = \"cli\"\n"), Declares::Home);
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error().message);
    expect(eq(home->settings["mirror"].get<std::string>(), std::string("CN")));
    expect(eq(home->settings["uiMode"].get<std::string>(), std::string("cli")));

    // A table of another file is refused with where it goes, never ignored.
    refused_("[xlings]\nmirror = \"CN\"\n", Declares::Project, "a person's settings: the home's xlings.toml");
    refused_("[xlings]\nmirror = \"CN\"\n", Declares::Environment, "a person's settings");
    refused_("[dependencies]\nmcpp = \"1\"\n", Declares::Home, "is declared per environment, in subos/<name>/xlings.toml");
    refused_("[envs]\nA = \"1\"\n", Declares::Environment, "set with `xlings config --env`; [envs] is a project's");
    refused_("[[index]]\nname = \"x\"\n", Declares::Environment, "[[index]] is a project's or the home's");
    refused_("[xlings]\nthem = \"x\"\n", Declares::Home, "'them' is not a setting of [xlings]");
    refused_("[xlings]\nmirrer = \"x\"\n", Declares::Home, "did you mean mirror");
}};

UTest ViewDeclaration__AConstraintIsTheXpkgGrammar{"ViewDeclaration.AConstraintIsTheXpkgGrammar", tag{"area:scope"}, clause{"SCOPE-BASE"}, [] {
    for (const auto* good : {"16.1.0", "16", "16.1", "^16.1", "~16.1", ">=16", ">=16 <17", "1.2.*", "latest", "2026.12.7.2"})
        expect(view::valid_constraint(good)) << good;
    for (const auto* bad : {"", ">=", "^", "a b", "1..2 ??", "<", "16.1.0!"})
        expect(!view::valid_constraint(bad)) << bad;
    for (const auto* good : {"gcc", "xim:gcc", "llama.cpp", "myteam:cpp-tools", "g++"})
        expect(view::valid_dependency_key(good)) << good;
    for (const auto* bad : {"", ":gcc", "a:", "a:b:c", "-gcc", "a b"})
        expect(!view::valid_dependency_key(bad)) << bad;
}};

UTest ViewDeclaration__APersonsJsonIsWrittenAsTheSameToml{"ViewDeclaration.APersonsJsonIsWrittenAsTheSameToml", tag{"area:scope"}, clause{"SCOPE-LEGACY-FILE"}, [] {
    const Json legacy = {
        {"subos", "mine"},
        {"workspace", {{"mcpp", "2026.12.7.2"}, {"node", {{"linux", "24.21.0"}, {"default", "22.11.0"}}}}},
        {"index_repos", Json::array({{{"name", "mine"}, {"url", "https://example.invalid/i.git"}}})},
        {"versions", Json::object()},
    };
    const auto text = view::from_legacy(legacy);
    expect(fatal(static_cast<bool>(text))) << (text ? "" : text.error());
    // Read back, it declares what the person's file did.
    const auto d = view::read(file_("xlings.toml", *text));
    expect(fatal(static_cast<bool>(d))) << (d ? "" : d.error().message) << "\n" << *text;
    expect(fatal(d->subos.has_value()));
    expect(eq(d->subos->name, std::string("mine")));
    expect(eq(d->settings["workspace"], legacy["workspace"]));
    expect(eq(d->settings["index_repos"], legacy["index_repos"]));
    expect(!static_cast<bool>(d->settings.contains("versions")));
    expect(eq(view::legacy_local_name(legacy), std::string("mine")));
    // An entry declared by platform is one inline line, the form the editor reads: a later command
    // that declares another package into the project writes the file (xlings 2026.12.17.1 wrote a
    // `[dependencies.node]` table, and every such command then refused).
    expect(ne(text->find("node = {"), std::string::npos)) << *text;
    expect(eq(text->find("[dependencies.node]"), std::string::npos)) << *text;
    const auto added = view::edit::apply(*text, {.kind = view::edit::Change::Kind::Set, .key = "cmake", .value = "3.31.6"});
    expect(fatal(static_cast<bool>(added))) << (added ? "" : added.error()) << "\n" << *text;
    const auto again = view::read(file_("xlings.toml", added->text));
    expect(fatal(static_cast<bool>(again))) << added->text;
    expect(eq(again->settings["workspace"]["cmake"], Json("3.31.6")));
    expect(eq(again->settings["workspace"]["node"], legacy["workspace"]["node"]));
    // A key the mapping does not have converts nothing, and is named: a person's setting, or the retired project flag.
    for (const auto* key : {"colour", "mirror", "projectScope"}) {
        const auto unmapped = view::from_legacy(Json{{"workspace", Json::object()}, {key, "x"}});
        expect(fatal(!static_cast<bool>(unmapped))) << key;
        expect(eq(unmapped.error(), std::string(key)));
    }
}};

// Where packages are taken from is said for the whole SubOS, or for one package beside its version (XT-50, XT-51).
UTest ViewDeclaration__PlatformsAreAnOrderAndAPropertyOfAnEntry{"ViewDeclaration.PlatformsAreAnOrderAndAPropertyOfAnEntry", tag{"area:scope"}, clause{"PLATFORM-ORDER"}, clause{"PLATFORM-STATED"}, [] {
    const auto d = view::read(file_("xlings.toml", R"([subos]
platforms = ["openkal", "host"]

[dependencies]
jq = "1.8.1"
llvm = { version = "^23", platform = "openkal" }
node = { linux = "24", openkal = "22", default = "20" }
)"));
    expect(fatal(static_cast<bool>(d))) << (d ? "" : d.error().message);
    expect(d->subos->platforms == std::vector<std::string>{"openkal", "host"});
    expect(d->settings["platforms"] == Json::array({"openkal", "host"})) << d->settings.dump();
    expect(eq(d->settings["workspace"]["jq"].get<std::string>(), "1.8.1"));
    expect(eq(d->settings["workspace"]["llvm"].get<std::string>(), "^23+openkal"));
    expect(eq(d->settings["workspace"]["node"]["openkal"].get<std::string>(), "22"));
    (void)refused_("[subos]\nplatforms = \"openkal\"\n", view::Declares::Project, "platforms is the order packages are taken from");
    (void)refused_("[subos]\nplatforms = [\"beos\"]\n", view::Declares::Project, "'beos' is not a platform");
    (void)refused_("[subos]\nplatforms = [\"host\", \"host\"]\n", view::Declares::Project, "host is in platforms twice");
    (void)refused_("[dependencies]\nllvm = { version = \"23\", platform = \"beos\" }\n", view::Declares::Project, "llvm's platform 'beos' is not");
    (void)refused_("[dependencies]\nllvm = { platform = \"openkal\" }\n", view::Declares::Project, "version = ");
    (void)refused_("[dependencies]\nllvm = { version = \"23\", platform = \"openkal\", linux = \"22\" }\n", view::Declares::Project, "and nothing else");
}};
