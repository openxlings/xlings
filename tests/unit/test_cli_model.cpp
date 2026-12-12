// The shared command-line model (modules/cli): a tree declared once, help
// shown by level, suggestions for a mistyped word.
import xlings.test.support;
import std;
import luban.climodel;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace spec = luban::climodel::spec;
using spec::Level;

namespace {

const spec::CommandSpec& tree() {
    static const spec::CommandSpec value{
        .name = "tool",
        .description = "a tool",
        .options = {{"--json", "machine-readable output", true},
                    {"--expert-flag", "only for experts", true, Level::Expert}},
        .children = {
            {.name = "new", .description = "make one", .arguments = {{"name", "its name", true}, {"kind", "which kind"}}},
            {.name = "enter", .description = "go in", .arguments = {{"name", "its name", true}}},
            {.name = "export", .description = "make an image", .arguments = {{"name", "", true}, {"file", "", true}},
             .level = Level::More},
            {.name = "install", .description = "install to a disk", .arguments = {{"device", "", true}},
             .level = Level::Expert},
        },
    };
    return value;
}

}  // namespace

UTest CliModel__HelpShowsTheCommonCommandsAndSaysHowToSeeTheRest{"CliModel.HelpShowsTheCommonCommandsAndSaysHowToSeeTheRest", tag{"area:cli"}, clause{"LUBAN-CLI-LEVELS"}, [] {
    const auto common = spec::render_help(tree(), tree(), "tool", Level::Common);
    expect(ne(common.find("new <name> [kind]"), std::string::npos)) << common;
    expect(ne(common.find("enter <name>"), std::string::npos)) << common;
    expect(eq(common.find("export"), std::string::npos)) << common;
    expect(eq(common.find("install"), std::string::npos)) << common;
    expect(eq(common.find("--expert-flag"), std::string::npos)) << common;
    expect(ne(common.find("more: tool help --all"), std::string::npos)) << common;

    const auto more = spec::render_help(tree(), tree(), "tool", Level::More);
    expect(ne(more.find("export <name> <file>"), std::string::npos)) << more;
    expect(eq(more.find("install"), std::string::npos)) << more;
    expect(ne(more.find("everything: tool help --all --expert"), std::string::npos)) << more;

    const auto all = spec::render_help(tree(), tree(), "tool", Level::Expert);
    expect(ne(all.find("install <device>"), std::string::npos)) << all;
    expect(eq(all.find("help --all"), std::string::npos)) << "nothing held back, nothing to point at\n" << all;
}};

UTest CliModel__AMistypedCommandOrOptionGetsTheNearestNames{"CliModel.AMistypedCommandOrOptionGetsTheNearestNames", tag{"area:cli"}, clause{"LUBAN-CLI-SUGGEST"}, [] {
    expect(eq(spec::suggest(tree(), tree(), "entr"), std::vector<std::string>{"enter"}));
    expect(eq(spec::suggest(tree(), tree(), "exprot").front(), "export"));
    expect(eq(spec::suggest(tree(), tree(), "--jsn"), std::vector<std::string>{"--json"}));
    expect(static_cast<bool>(spec::suggest(tree(), tree(), "zzzzzz").empty()));
}};

UTest CliModel__ValidationWalksTheTreeItIsGiven{"CliModel.ValidationWalksTheTreeItIsGiven", tag{"area:cli"}, clause{"LUBAN-CLI-LEVELS"}, [] {
    const std::array<std::string_view, 3> ok{"new", "box", "--json"};
    expect(static_cast<bool>(spec::validate_in(tree(), tree(), ok, "tool")));
    const std::array<std::string_view, 1> missing{"enter"};
    auto r = spec::validate_in(tree(), tree(), missing, "tool");
    expect(fatal(!static_cast<bool>(r)));
    expect(eq(r.error().message, "missing argument for `tool enter`"));
    const std::array<std::string_view, 1> unknown{"nope"};
    expect(!static_cast<bool>(spec::validate_in(tree(), tree(), unknown, "tool")));
}};
