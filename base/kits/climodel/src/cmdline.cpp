module luban.climodel.cmdline;

import std;
import mcpplibs.cmdline;
import luban.climodel;

namespace luban::climodel {

namespace cl = mcpplibs::cmdline;

namespace {

cl::Level level_of_(spec::Level level) {
    switch (level) {
        case spec::Level::Common: return cl::Level::common;
        case spec::Level::More:   return cl::Level::more;
        case spec::Level::Expert: return cl::Level::expert;
    }
    return cl::Level::common;
}

// The parser's own: `--help` and `--agent-skill-doc` on every command,
// `--version` on the root (a subcommand's `--version`, `interface --version`,
// is the command's).
bool builtin_(const spec::OptionSpec& option, bool root) {
    for (const auto alias : spec::option_aliases(option))
        if (alias == "--help" || alias == "-h" || alias == "--agent-skill-doc" ||
            (root && alias == "--version")) return true;
    return false;
}

std::string long_name_(const spec::OptionSpec& option) {
    for (const auto alias : spec::option_aliases(option))
        if (alias.starts_with("--")) return std::string(alias);
    const auto aliases = spec::option_aliases(option);
    return aliases.empty() ? std::string() : std::string(aliases.front());
}

// The values a Tab offers for an argument or an option's value: the
// program's provider, asked as the engine in luban.climodel asks it.
cl::DescribedCandidates candidates_(const completion::Provider& provider, completion::Request request) {
    return [provider, request = std::move(request)](std::string_view prefix, const cl::CompletionContext&) {
        std::vector<cl::completions::Candidate> out;
        for (auto& c : provider(request))
            if (c.value.starts_with(prefix)) out.push_back({std::move(c.value), std::move(c.description)});
        return out;
    };
}

void fill_(cl::App& app, const spec::CommandSpec& command, const std::string& path, const Binder& bind,
           const completion::Provider& provider) {
    const bool root = path.empty();
    std::string words = path;
    std::ranges::replace(words, '.', ' ');
    (void)app.description(command.description);
    for (const auto& alias : command.aliases) (void)app.alias(alias);
    (void)app.level(level_of_(command.level));
    if (!command.effect.empty()) (void)app.annotate("effect", command.effect);
    if (!command.scope.empty()) (void)app.annotate("scope", command.scope);
    for (const auto& option : command.options) {
        if (builtin_(option, root)) continue;
        auto opt = option_of(option);
        if (provider && opt.takes_value_)
            (void)opt.complete(candidates_(provider, {words, "", long_name_(option)}));
        (void)app.option(std::move(opt));
    }
    for (const auto& argument : command.arguments) {
        auto arg = cl::Arg(argument.name).help(argument.description).required(argument.required)
                       .repeatable(argument.variadic).trailing(argument.trailing);
        if (provider) (void)arg.complete(candidates_(provider, {words, argument.name, ""}));
        (void)app.arg(std::move(arg));
    }
    for (const auto& child : command.children) {
        cl::App sub(child.name);
        fill_(sub, child, root ? child.name : path + "." + child.name, bind, provider);
        (void)app.subcommand(std::move(sub));
    }
    if (bind && !root) bind(app, path);
}

}  // namespace

cl::Option option_of(const spec::OptionSpec& option) {
    std::string longName;
    char shortName = 0;
    std::string value;
    bool optional = false;
    std::string_view syntax = option.syntax;
    // `-n, --lines <N>`: names separated by ", ", the value after a space.
    while (!syntax.empty()) {
        const auto end = syntax.find_first_of(", ");
        const auto word = syntax.substr(0, end);
        if (word.starts_with("--")) longName = std::string(word.substr(2));
        else if (word.size() == 2 && word[0] == '-') shortName = word[1];
        else if (word.starts_with('<') && word.ends_with('>')) value = std::string(word.substr(1, word.size() - 2));
        else if (word.starts_with('[') && word.ends_with(']')) optional = true;
        if (end == std::string_view::npos) break;
        syntax.remove_prefix(end + 1);
        while (!syntax.empty() && (syntax.front() == ' ' || syntax.front() == ',')) syntax.remove_prefix(1);
    }
    cl::Option opt = longName.empty() ? cl::Option(shortName) : cl::Option(std::string_view(longName));
    if (!longName.empty() && shortName) (void)opt.short_name(shortName);
    (void)opt.help(option.description).global(option.global).level(level_of_(option.level));
    if (!value.empty() && !optional) (void)opt.takes_value().value_name(value);
    return opt;
}

cl::App to_cmdline(const spec::CommandSpec& root, std::string_view version, const Binder& bind,
                   const completion::Provider& provider) {
    cl::App app(root.name);
    (void)app.version(version);
    fill_(app, root, "", bind, provider);
    if (!root.synonyms.empty()) (void)app.synonyms(root.synonyms);
    return app;
}

}  // namespace luban::climodel
