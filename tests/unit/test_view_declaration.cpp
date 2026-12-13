// A project's declaration, xlings.toml (design 2026-12-11 §5.3, docs/specs/xlings-toml.md): what it
// reads, what it refuses with its line, and the file written from a person's .xlings.json.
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

}  // namespace

UTest ViewDeclaration__TheKeysAreReadInTheLoadersShape{"ViewDeclaration.TheKeysAreReadInTheLoadersShape", tag{"area:scope"}, clause{"SCOPE-BASE"}, [] {
    const auto file = file_("xlings.toml", R"(# the tools
base = "develop"
mirror = "CN"
ui_mode = "cli"

[workspace]
mcpp = "2026.12.7.2"
node = { linux = "24.21.0", default = "22.11.0" }

[[index_repos]]
name = "mine"
url = "https://example.invalid/index.git"
)");
    const auto d = view::read(file);
    expect(fatal(static_cast<bool>(d))) << (d ? "" : d.error());
    expect(eq(static_cast<int>(d->base.kind), static_cast<int>(view::Base::Kind::Named)));
    expect(eq(d->base.name, std::string("develop")));
    expect(d->project);
    expect(eq(d->settings["mirror"].get<std::string>(), std::string("CN")));
    expect(eq(d->settings["uiMode"].get<std::string>(), std::string("cli")));
    expect(eq(d->settings["workspace"]["mcpp"].get<std::string>(), std::string("2026.12.7.2")));
    expect(eq(d->settings["workspace"]["node"]["default"].get<std::string>(), std::string("22.11.0")));
    expect(eq(d->settings["index_repos"][0]["name"].get<std::string>(), std::string("mine")));

    const auto none = view::read(file_("xlings.toml", "base = \"none\"\nproject = false\n"));
    expect(fatal(static_cast<bool>(none)));
    expect(eq(static_cast<int>(none->base.kind), static_cast<int>(view::Base::Kind::None)));
    expect(!none->project);
    const auto shell = view::read(file_("xlings.toml", "[workspace]\n"));
    expect(fatal(static_cast<bool>(shell)));
    expect(eq(static_cast<int>(shell->base.kind), static_cast<int>(view::Base::Kind::Shell)));
}};

UTest ViewDeclaration__WhatItCannotReadIsNamedWithItsLine{"ViewDeclaration.WhatItCannotReadIsNamedWithItsLine", tag{"area:scope"}, clause{"SCOPE-LEGACY-FILE"}, [] {
    const auto refused = [](std::string_view content, std::string_view says) {
        const auto d = view::read(file_("xlings.toml", content));
        expect(fatal(!static_cast<bool>(d))) << content;
        expect(ne(d.error().find(says), std::string::npos)) << d.error();
    };
    refused("[workspace]\nmcpp = \n", "xlings.toml:2");          // not TOML: its line
    refused("\n\ncolour = \"red\"\n", ":3: 'colour' is not a key");  // an unknown key, never ignored
    refused("[isolation]\nnetwork = \"no\"\n", "network is true or false");
    refused("[isolation]\nwrite = \".\"\n", "write is a list of paths");
    refused("[isolation]\ndevices = []\n", "'devices' is not a key of [isolation]");
    refused("[vars]\nA = 1\n", "A is a value, or { prepend = ");
    refused("[workspace]\nnode = { solaris = \"1\" }\n", "node's value is a version, or a table");
    refused("base = 3\n", "base is a home environment's name");
}};

UTest ViewDeclaration__APersonsJsonIsWrittenAsTheSameToml{"ViewDeclaration.APersonsJsonIsWrittenAsTheSameToml", tag{"area:scope"}, clause{"SCOPE-LEGACY-FILE"}, [] {
    const Json legacy = {
        {"subos", "mine"},
        {"workspace", {{"mcpp", "2026.12.7.2"}, {"node", {{"linux", "24.21.0"}, {"default", "22.11.0"}}}}},
        {"mirror", "CN"},
        {"uiMode", "tui"},
        {"index_repos", Json::array({{{"name", "mine"}, {"url", "https://example.invalid/i.git"}}})},
        {"XLINGS_RES", {{"GLOBAL", Json::array({"https://example.invalid/res"})}}},
        {"versions", Json::object()},
    };
    const auto text = view::from_legacy(legacy);
    expect(fatal(static_cast<bool>(text))) << (text ? "" : text.error());
    // Read back, it declares what the person's file did.
    const auto d = view::read(file_("xlings.toml", *text));
    expect(fatal(static_cast<bool>(d))) << (d ? "" : d.error()) << "\n" << *text;
    expect(eq(static_cast<int>(d->base.kind), static_cast<int>(view::Base::Kind::None)));
    expect(eq(d->settings["workspace"], legacy["workspace"]));
    expect(eq(d->settings["mirror"], legacy["mirror"]));
    expect(eq(d->settings["uiMode"], legacy["uiMode"]));
    expect(eq(d->settings["index_repos"], legacy["index_repos"]));
    expect(eq(d->settings["XLINGS_RES"], legacy["XLINGS_RES"]));
    expect(!static_cast<bool>(d->settings.contains("versions")));
    expect(eq(view::legacy_local_name(legacy), std::string("mine")));
    // A key the mapping does not have converts nothing, and is named.
    const auto unmapped = view::from_legacy(Json{{"workspace", Json::object()}, {"colour", "red"}});
    expect(fatal(!static_cast<bool>(unmapped)));
    expect(eq(unmapped.error(), std::string("colour")));
}};

UTest ViewDeclaration__EachLayerReadsItsOwnKeys{"ViewDeclaration.EachLayerReadsItsOwnKeys", tag{"area:scope"}, clause{"SCOPE-BASE"}, [] {
    using view::Declares;
    // An environment of the home declares its tools; the home, its settings (XT-3).
    const auto env = view::read(file_("xlings.toml", "[workspace]\nmcpp = \"2026.12.7.2\"\n"), Declares::Environment);
    expect(fatal(static_cast<bool>(env))) << (env ? "" : env.error());
    expect(eq(env->settings["workspace"]["mcpp"].get<std::string>(), std::string("2026.12.7.2")));
    const auto home = view::read(file_("xlings.toml", "mirror = \"CN\"\nlang = \"zh\"\n"), Declares::Home);
    expect(fatal(static_cast<bool>(home))) << (home ? "" : home.error());
    expect(eq(home->settings["mirror"].get<std::string>(), std::string("CN")));

    // A key of another layer is refused with where it goes, never ignored.
    const auto refused = [](std::string_view content, Declares of, std::string_view says) {
        const auto d = view::read(file_("xlings.toml", content), of);
        expect(fatal(!static_cast<bool>(d))) << content;
        expect(ne(d.error().find(says), std::string::npos)) << d.error();
    };
    refused("mirror = \"CN\"\n", Declares::Environment, ":1: mirror is the home's setting");
    refused("base = \"none\"\n", Declares::Environment, "base is a project's key");
    refused("[workspace]\nmcpp = \"1\"\n", Declares::Home, "declared per environment, in subos/<name>/xlings.toml");
    refused("project = false\n", Declares::Home, "project is a project's key");
    refused("[vars]\nA = \"1\"\n", Declares::Environment, "set with `xlings config --var`; [vars] is a project's");
}};
