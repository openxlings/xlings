import std;
import xlings.cli.completion;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using namespace xlings::cli::completion;

namespace {

bool has(const std::vector<Candidate>& candidates, std::string_view value) {
    return std::ranges::any_of(candidates, [&](const Candidate& candidate) {
        return candidate.value == value;
    });
}

Provider no_values = [](const Request&) { return std::vector<Candidate>{}; };

std::vector<Candidate> complete_words(std::vector<std::string> words,
                                      const Provider& provider = no_values) {
    return complete(std::span<const std::string>(words), provider);
}

} // namespace

Suite Completion__OffersRootCommandsAndGlobalOptions{"Completion.OffersRootCommandsAndGlobalOptions", [] {
    auto candidates = complete_words({""});
    expect(static_cast<bool>(has(candidates, "install")));
    expect(static_cast<bool>(has(candidates, "subos")));
    expect(static_cast<bool>(has(candidates, "self")));
    expect(static_cast<bool>(has(candidates, "--agent")));
}};

Suite Completion__FiltersByPrefix{"Completion.FiltersByPrefix", [] {
    auto candidates = complete_words({"su"});
    expect(static_cast<bool>(has(candidates, "subos")));
    expect(!static_cast<bool>(has(candidates, "install")));
}};

Suite Completion__ResolvesNestedSubcommands{"Completion.ResolvesNestedSubcommands", [] {
    auto candidates = complete_words({"subos", ""});
    expect(static_cast<bool>(has(candidates, "use")));
    expect(static_cast<bool>(has(candidates, "new")));
    expect(static_cast<bool>(has(candidates, "remove")));
    expect(static_cast<bool>(has(candidates, "--yes")));  // global, valid on every command
}};

Suite Completion__OffersOnlyOptionsOnceDashTyped{"Completion.OffersOnlyOptionsOnceDashTyped", [] {
    auto candidates = complete_words({"subos", "use", "--"});
    expect(static_cast<bool>(has(candidates, "--global")));
    expect(static_cast<bool>(has(candidates, "--sandbox")));
    expect(!static_cast<bool>(has(candidates, "new")));
}};

// The cursor on a positional asks the provider, and the request names the
// command path and the argument so the provider can decide what to answer.
Suite Completion__AsksProviderForPositionalWithContext{"Completion.AsksProviderForPositionalWithContext", [] {
    Request seen;
    Provider provider = [&](const Request& request) {
        seen = request;
        return std::vector<Candidate>{{"probe", "subos"}};
    };
    auto candidates = complete_words({"subos", "use", ""}, provider);
    expect(eq(seen.command, "subos use"));
    expect(eq(seen.argument, "name"));
    expect(static_cast<bool>(seen.option.empty()));
    expect(static_cast<bool>(has(candidates, "probe")));
}};

// A value-taking option consumes the following token, so it must not be
// mistaken for a positional.
Suite Completion__OptionValueConsumesItsToken{"Completion.OptionValueConsumesItsToken", [] {
    Request seen;
    Provider provider = [&](const Request& request) {
        seen = request;
        return std::vector<Candidate>{};
    };
    complete_words({"subos", "use", "--shell", "bash", ""}, provider);
    expect(eq(seen.argument, "name"));
}};

// Completing an option's value routes to the provider by option name.
Suite Completion__AsksProviderForOptionValue{"Completion.AsksProviderForOptionValue", [] {
    Request seen;
    Provider provider = [&](const Request& request) {
        seen = request;
        return std::vector<Candidate>{{"en", ""}, {"zh", ""}};
    };
    auto candidates = complete_words({"config", "--lang", "e"}, provider);
    expect(eq(seen.option, "--lang"));
    expect(static_cast<bool>(seen.argument.empty()));
    expect(static_cast<bool>(has(candidates, "en")));
    expect(!static_cast<bool>(has(candidates, "zh")));  // filtered by the "e" prefix
}};

// The last argument is variadic for `install`, so the provider keeps being
// asked after the declared slots are used up.
Suite Completion__RepeatsVariadicArgument{"Completion.RepeatsVariadicArgument", [] {
    Request seen;
    Provider provider = [&](const Request& request) {
        seen = request;
        return std::vector<Candidate>{{"node", ""}};
    };
    complete_words({"install", "gcc", ""}, provider);
    expect(eq(seen.argument, "packages"));
}};

// `--opt=value` carries its own value: the word after it is the next
// positional, not the option's value.
Suite Completion__InlineOptionValueDoesNotConsumeTheNextWord{"Completion.InlineOptionValueDoesNotConsumeTheNextWord", [] {
    Request seen;
    Provider provider = [&](const Request& request) {
        seen = request;
        return std::vector<Candidate>{};
    };
    complete_words({"subos", "use", "--shell=bash", ""}, provider);
    expect(eq(seen.argument, "name"));
    expect(static_cast<bool>(seen.option.empty()));
}};

// The cursor inside `--opt=` completes the value and answers with the whole
// word, which is what a shell replacing the full token needs.
Suite Completion__CompletesTheValueOfAnInlineOption{"Completion.CompletesTheValueOfAnInlineOption", [] {
    Provider provider = [](const Request& request) {
        if (request.option == "--lang") {
            return std::vector<Candidate>{{"en", ""}, {"zh", ""}};
        }
        return std::vector<Candidate>{};
    };
    auto candidates = complete_words({"config", "--lang=e"}, provider);
    expect(static_cast<bool>(has(candidates, "--lang=en")));
    expect(!static_cast<bool>(has(candidates, "--lang=zh")));
}};

// After `--` nothing is an option or a subcommand any more.
Suite Completion__OffersNoOptionsAfterTheTerminator{"Completion.OffersNoOptionsAfterTheTerminator", [] {
    auto candidates = complete_words({"subos", "--", "-"});
    expect(static_cast<bool>(candidates.empty()));
    candidates = complete_words({"subos", "--", ""});
    expect(!static_cast<bool>(has(candidates, "use")));
    expect(!static_cast<bool>(has(candidates, "--yes")));
}};
