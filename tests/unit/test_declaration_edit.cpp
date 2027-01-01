// The writer of xlings.toml's [dependencies] (design 2026-12-15 D118, V64): an entry is added, changed or
// removed and every other byte of the file stays; what it cannot do without risking the file it refuses,
// with the line to write by hand.
import std;
import xlings.core.view.declaration;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace edit = xlings::view::edit;

namespace {

std::string with_set_(std::string_view text, std::string key, std::string value, std::vector<std::string> aliases = {}) {
    const auto r = edit::apply(text, {.kind = edit::Change::Kind::Set, .key = std::move(key), .aliases = std::move(aliases), .value = std::move(value)});
    expect(fatal(static_cast<bool>(r))) << (r ? "" : r.error());
    return r->text;
}

std::string with_remove_(std::string_view text, std::string key, std::vector<std::string> aliases = {}) {
    const auto r = edit::apply(text, {.kind = edit::Change::Kind::Remove, .key = std::move(key), .aliases = std::move(aliases)});
    expect(fatal(static_cast<bool>(r))) << (r ? "" : r.error());
    return r->text;
}

constexpr std::string_view kHand = R"(# the tools of app -- keep this order
[subos]
name = "app"   # the name

[dependencies]
# the compiler
gcc   = "16.1.0"   # pinned for the release
cmake = '^4'
node  = { linux = "24.21.0", default = "22.11.0" }
"myteam:cpp-tools" = "1.2"

[envs]
PATH = { prepend = "${projectdir}/tools" }   # tools first

[policy]
net = "none"
)";

}  // namespace

UTest DeclarationEdit__AnEntryIsAddedWhereTheTableEnds{"DeclarationEdit.AnEntryIsAddedWhereTheTableEnds", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, [] {
    const auto after = with_set_(kHand, "ninja", "1.12.1");
    // The file differs by the one line, after the table's last entry; every other byte is the person's.
    auto expected = std::string(kHand);
    const auto at = expected.find("\n\n[envs]");
    expected.insert(at + 1, "ninja = \"1.12.1\"\n");
    expect(eq(after, expected));
    const auto r = edit::apply(kHand, {.key = "ninja", .value = "1.12.1"});
    expect(eq(static_cast<int>(r->outcome.kind), static_cast<int>(edit::Outcome::Kind::Added)));
    expect(eq(r->outcome.line, 11));
    // A package of another index is a quoted key.
    expect(ne(with_set_(kHand, "fixture:tool", "2.0.0").find("\"fixture:tool\" = \"2.0.0\"\n"), std::string::npos));
}};

UTest DeclarationEdit__AnEntryIsChangedInPlaceKeepingItsComment{"DeclarationEdit.AnEntryIsChangedInPlaceKeepingItsComment", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, [] {
    const auto after = with_set_(kHand, "gcc", "16.2.0");
    auto expected = std::string(kHand);
    expected.replace(expected.find("\"16.1.0\""), 8, "\"16.2.0\"");
    expect(eq(after, expected));
    // A literal-quoted value is replaced by a quoted one, its neighbours and spacing untouched.
    const auto cmake = with_set_(kHand, "cmake", "^5");
    expect(ne(cmake.find("cmake = \"^5\"\n"), std::string::npos));
    expect(ne(cmake.find("gcc   = \"16.1.0\"   # pinned for the release"), std::string::npos));
    // The same value again changes nothing.
    const auto same = edit::apply(kHand, {.key = "gcc", .value = "16.1.0"});
    expect(fatal(static_cast<bool>(same)));
    expect(eq(same->text, std::string(kHand)));
    expect(eq(static_cast<int>(same->outcome.kind), static_cast<int>(edit::Outcome::Kind::Unchanged)));
    // Another spelling of the same package is the entry: the quoted key keeps its spelling.
    const auto aliased = with_set_(kHand, "cpp-tools", "1.3", {"myteam:cpp-tools"});
    expect(ne(aliased.find("\"myteam:cpp-tools\" = \"1.3\"\n"), std::string::npos));
    expect(eq(aliased.find("cpp-tools = \"1.3\"\n\n"), std::string::npos));
}};

UTest DeclarationEdit__AnEntryIsRemovedAndNothingElseMoves{"DeclarationEdit.AnEntryIsRemovedAndNothingElseMoves", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, [] {
    const auto after = with_remove_(kHand, "cmake");
    auto expected = std::string(kHand);
    const auto at = expected.find("cmake = '^4'\n");
    expected.erase(at, std::string("cmake = '^4'\n").size());
    expect(eq(after, expected));
    // Removing the platform-declared entry is the person's request, and removes the line.
    expect(eq(with_remove_(kHand, "node").find("node  ="), std::string::npos));
    // Nothing to remove: the text is as it was.
    const auto absent = edit::apply(kHand, {.kind = edit::Change::Kind::Remove, .key = "ninja"});
    expect(fatal(static_cast<bool>(absent)));
    expect(eq(absent->text, std::string(kHand)));
}};

UTest DeclarationEdit__AFileWithoutTheTableGetsItAtTheEnd{"DeclarationEdit.AFileWithoutTheTableGetsItAtTheEnd", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, [] {
    expect(eq(with_set_("", "gcc", "16.1.0"), std::string("[dependencies]\ngcc = \"16.1.0\"\n")));
    expect(eq(with_set_("[subos]\nname = \"a\"\n", "gcc", "16"), std::string("[subos]\nname = \"a\"\n\n[dependencies]\ngcc = \"16\"\n")));
    // No final newline: the line ending is added, once.
    expect(eq(with_set_("[subos]\nname = \"a\"", "gcc", "16"), std::string("[subos]\nname = \"a\"\n\n[dependencies]\ngcc = \"16\"\n")));
    // An empty table gets its first entry under the header.
    expect(eq(with_set_("[dependencies]\n\n[envs]\nA = \"1\"\n", "gcc", "16"), std::string("[dependencies]\ngcc = \"16\"\n\n[envs]\nA = \"1\"\n")));
    // The table at the end of a file with no final newline.
    expect(eq(with_set_("[dependencies]\ngcc = \"16\"", "ninja", "1"), std::string("[dependencies]\ngcc = \"16\"\nninja = \"1\"\n")));
}};

UTest DeclarationEdit__ALineEndingIsKept{"DeclarationEdit.ALineEndingIsKept", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, [] {
    const std::string crlf = "[dependencies]\r\ngcc = \"16.1.0\"\r\n\r\n[envs]\r\nA = \"1\"\r\n";
    expect(eq(with_set_(crlf, "ninja", "1"), std::string("[dependencies]\r\ngcc = \"16.1.0\"\r\nninja = \"1\"\r\n\r\n[envs]\r\nA = \"1\"\r\n")));
    expect(eq(with_set_(crlf, "gcc", "16.2.0"), std::string("[dependencies]\r\ngcc = \"16.2.0\"\r\n\r\n[envs]\r\nA = \"1\"\r\n")));
    expect(eq(with_remove_(crlf, "gcc"), std::string("[dependencies]\r\n\r\n[envs]\r\nA = \"1\"\r\n")));
    expect(eq(with_set_("[subos]\r\nname = \"a\"\r\n", "gcc", "16"), std::string("[subos]\r\nname = \"a\"\r\n\r\n[dependencies]\r\ngcc = \"16\"\r\n")));
}};

UTest DeclarationEdit__WhatItCannotDoSafelyItRefusesWithTheLineToWrite{"DeclarationEdit.WhatItCannotDoSafelyItRefusesWithTheLineToWrite", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, [] {
    const auto refused = [](std::string_view text, edit::Change change, std::string_view says) {
        const auto r = edit::apply(text, change);
        expect(fatal(!static_cast<bool>(r))) << text;
        expect(ne(r.error().find(says), std::string::npos)) << r.error();
    };
    // A platform table is the person's to rewrite.
    refused(kHand, {.key = "node", .value = "25"}, "declared by platform on line 9");
    refused(kHand, {.key = "node", .value = "25"}, "write `node = \"25\"` under [dependencies]");
    // Not TOML.
    refused("[dependencies\ngcc = 1\n", {.key = "gcc", .value = "2"}, "the file is not TOML");
    // A dotted-key declaration is a table this editor does not read: appending a header would split it.
    refused("dependencies.gcc = \"16\"\n", {.key = "ninja", .value = "1"}, "alter more of the file");
    // A multi-line value.
    refused("[dependencies]\ngcc = \"\"\"\n16\"\"\"\n", {.key = "gcc", .value = "2"}, "is not one this editor reads");
}};

// The platform beside a version is a key of its own (XT-51): it is written and changed without touching the rest, and an
// entry with one constraint for each platform is not rewritten as one version.
UTest DeclarationEdit__ThePlatformIsWrittenBesideTheVersion{"DeclarationEdit.ThePlatformIsWrittenBesideTheVersion", tag{"area:scope"}, clause{"SCOPE-DECLARATION-EDIT"}, clause{"PLATFORM-STATED"}, [] {
    const auto added = with_set_(kHand, "llvm", "23.1.3+openkal");
    expect(added.contains("llvm = { version = \"23.1.3\", platform = \"openkal\" }\n")) << added;
    const auto moved = with_set_(added, "llvm", "23.1.4+host");
    expect(moved.contains("llvm = { version = \"23.1.4\", platform = \"host\" }\n")) << moved;
    expect(with_set_(moved, "llvm", "23.1.4").contains("llvm = \"23.1.4\"\n"));
    const auto stated = with_set_(kHand, "gcc", "16.1.0+openkal");
    expect(stated.contains("gcc   = { version = \"16.1.0\", platform = \"openkal\" }   # pinned for the release")) << stated;
    expect(!edit::apply(kHand, {.kind = edit::Change::Kind::Set, .key = "node", .value = "25+openkal"}).has_value());
    expect(!with_remove_(added, "llvm").contains("llvm"));
}};
