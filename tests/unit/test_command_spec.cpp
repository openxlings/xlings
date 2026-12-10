import std;
import xlings.cli.spec;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using namespace xlings::cli::spec;

Suite CommandSpec__ResolvesNestedCommandsAndAliases{"CommandSpec.ResolvesNestedCommandsAndAliases", [] {
    expect(ne(find(std::array<std::string_view, 2>{"subos", "use"}), nullptr));
    const auto* alias = find(std::array<std::string_view, 2>{"subos", "ls"});
    expect(fatal(ne(alias, nullptr)));
    expect(eq(alias->name, "list"));
}};

Suite CommandSpec__PublishesImplementedFlags{"CommandSpec.PublishesImplementedFlags", [] {
    const auto* info = find(std::array<std::string_view, 1>{"info"});
    expect(fatal(ne(info, nullptr)));
    expect(static_cast<bool>(std::ranges::any_of(info->options, [](const auto& option) {
        return option.syntax.contains("--all-versions");
    })));
    expect(static_cast<bool>(reference_json().contains("subcommands")));
}};

Suite CommandSpec__ValidatesManualNestedArguments{"CommandSpec.ValidatesManualNestedArguments", [] {
    const auto* self = find(std::array<std::string_view, 1>{"self"});
    expect(fatal(ne(self, nullptr)));
    expect(static_cast<bool>(validate_manual_argv(*self,
        std::array<std::string_view, 2>{"doctor", "--fix"})));
    auto bad = validate_manual_argv(*self,
        std::array<std::string_view, 2>{"doctor", "--bogus"});
    expect(fatal(!static_cast<bool>(bad)));
    expect(static_cast<bool>(bad.error().message.contains("unknown option")));

    const auto* subos = find(std::array<std::string_view, 1>{"subos"});
    expect(fatal(ne(subos, nullptr)));
    expect(static_cast<bool>(validate_manual_argv(*subos,
        std::array<std::string_view, 5>{
            "use", "probe", "--sandbox", "bwrap", "--gpu"})));
    expect(static_cast<bool>(validate_manual_argv(*subos,
        std::array<std::string_view, 1>{"use"})));
    expect(!static_cast<bool>(validate_manual_argv(*subos,
        std::array<std::string_view, 3>{"remove", "probe", "extra"})));
}};

// A diagnostic that names only the leaf sends the user to a different command:
// `xlings subos use` reported as `xlings use` is a real, unrelated command,
// and `xlings self doctor` reported as `xlings doctor` does not exist at all.
Suite CommandSpec__DiagnosticsNameTheInvokedPath{"CommandSpec.DiagnosticsNameTheInvokedPath", [] {
    const auto* subos = find(std::array<std::string_view, 1>{"subos"});
    expect(fatal(ne(subos, nullptr)));
    auto surplus = validate_manual_argv(*subos,
        std::array<std::string_view, 3>{"remove", "probe", "extra"});
    expect(fatal(!static_cast<bool>(surplus)));
    expect(static_cast<bool>(surplus.error().message.contains("xlings subos remove")))
        << surplus.error().message;

    const auto* self = find(std::array<std::string_view, 1>{"self"});
    expect(fatal(ne(self, nullptr)));
    auto unknown = validate_manual_argv(*self,
        std::array<std::string_view, 2>{"doctor", "--bogus"});
    expect(fatal(!static_cast<bool>(unknown)));
    expect(static_cast<bool>(unknown.error().message.contains("xlings self doctor")))
        << unknown.error().message;
}};

// The parser accepts `powershell`, `ps1` and `ps` as shell kinds. A validator
// that recognises only its own five-name whitelist turns a working spelling
// into "surplus positional argument" -- and every future shell kind, sandbox
// backend or storage mode repeats it.
Suite CommandSpec__OptionalValuesAreNotWhitelisted{"CommandSpec.OptionalValuesAreNotWhitelisted", [] {
    const auto* subos = find(std::array<std::string_view, 1>{"subos"});
    expect(fatal(ne(subos, nullptr)));
    for (const auto* kind : {"sh", "bash", "zsh", "fish", "pwsh",
                             "powershell", "ps1", "ps", "nu"}) {
        std::array<std::string_view, 4> argv{"use", "probe", "--shell", kind};
        expect(static_cast<bool>(validate_manual_argv(*subos, argv)))
            << "rejected --shell " << kind;
    }
    // With the SubOS name optional, `--shell probe` is the option's optional
    // value and leaves discovery mode name-less. A named environment remains
    // unambiguous when it precedes the option.
    auto ambiguous = validate_manual_argv(*subos,
        std::array<std::string_view, 3>{"use", "--shell", "probe"});
    expect(fatal(static_cast<bool>(ambiguous)));
    expect(static_cast<bool>(ambiguous->positional.empty()));
    auto named = validate_manual_argv(*subos,
        std::array<std::string_view, 3>{"use", "probe", "--shell"});
    expect(fatal(static_cast<bool>(named)));
    expect(eq(named->positional, (std::vector<std::string>{"probe"})));
}};

// `xlings --help` documents `-y/--yes`, `--agent`, `-v` and `-q` without
// qualification. Refusing them on a subcommand that cannot act on them makes
// the documentation a trap -- and the agent skill's first rule is to always
// pass `--yes`.
Suite CommandSpec__GlobalOptionsAreAcceptedEverywhere{"CommandSpec.GlobalOptionsAreAcceptedEverywhere", [] {
    expect(static_cast<bool>(is_global_option("--yes")));
    expect(static_cast<bool>(is_global_option("-y")));
    expect(static_cast<bool>(is_global_option("--agent")));
    expect(static_cast<bool>(is_global_option("-q")));
    // Not modifiers: they are commands, and accepting them mid-argv would let
    // `xlings subos new foo --version` silently create a subos.
    expect(!static_cast<bool>(is_global_option("--version")));
    expect(!static_cast<bool>(is_global_option("-h")));
    expect(!static_cast<bool>(is_global_option("--fix")));

    for (const auto* family : {"subos", "self", "profile"}) {
        std::array<std::string_view, 1> path{family};
        const auto* command = find(path);
        expect(fatal(ne(command, nullptr))) << family;
        for (const auto& child : command->children) {
            std::vector<std::string_view> argv{child.name};
            for (const auto& argument : child.arguments) {
                if (argument.required) argv.push_back("probe");
            }
            argv.push_back("--yes");
            expect(static_cast<bool>(validate_manual_argv(*command, argv)))
                << family << " " << child.name << " rejected --yes";
        }
    }
}};

// The agent reference replaced hand-written examples that spelled out
// `--yes --agent` on every line. A per-command walk that skips the root node
// drops both flags entirely, leaving the RULES section referring to options
// the reference below it never shows.
Suite CommandSpec__AgentReferenceKeepsGlobalOptions{"CommandSpec.AgentReferenceKeepsGlobalOptions", [] {
    const auto reference = agent_reference();
    expect(static_cast<bool>(reference.contains("--yes")));
    expect(static_cast<bool>(reference.contains("--agent")));
    expect(static_cast<bool>(reference.contains("xlings install")));
}};
