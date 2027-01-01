module xlings.libapi;

import std;
import xlings.core.utils;
import luban.diag;
import xlings.runtime;
import libxlings.home;
import libxlings.events;
import xlings.core.config;
import xlings.core.log;
import xlings.core.said;
import xlings.core.diag;
import xlings.core.view.declaration;
import luban.journal;
import luban.platform;
import luban.subos.home_view;

namespace xlings::libapi {

namespace {

std::mutex gOne_;
std::mutex gClaim_;
std::optional<std::filesystem::path> gHome_;   // the home the core resolved
std::filesystem::path gRaw_;                    // the path it was asked by

std::filesystem::path normal_(const std::filesystem::path& p) {
    std::error_code ec;
    auto a = std::filesystem::absolute(p, ec).lexically_normal();
    if (a.has_filename() == false && a.has_parent_path()) a = a.parent_path();
    return a;
}

const char* code_of_(ErrorCode code) {
    switch (code) {
        case ErrorCode::InvalidInput: return "libxlings.invalid_input";
        case ErrorCode::NotFound:     return "libxlings.not_found";
        case ErrorCode::Network:      return "libxlings.network";
        case ErrorCode::DiskFull:     return "libxlings.disk_full";
        case ErrorCode::Permission:   return "libxlings.permission";
        case ErrorCode::Cancelled:    return "libxlings.cancelled";
        case ErrorCode::NeedsRoot:    return "libxlings.needs_administrator";
        case ErrorCode::Unsupported:  return "libxlings.unsupported";
        case ErrorCode::ForeignMachine: return "libxlings.foreign_machine";
        case ErrorCode::Internal:     return "libxlings.internal";
    }
    return "libxlings.internal";
}

LogLevel level_of_(log::Level level) {
    switch (level) {
        case log::Level::Debug: return LogLevel::debug;
        case log::Level::Info:  return LogLevel::info;
        case log::Level::Warn:  return LogLevel::warn;
        case log::Level::Error: return LogLevel::error;
    }
    return LogLevel::info;
}

// A line as an event. One of work still going on is without the mark its plain text has.
LogEvent said_(const log::Line& line, std::string_view plain) {
    const bool passing = line.form == log::Form::Pulse;
    return {.level = level_of_(line.level), .message = std::string(passing ? line.text : plain), .passing = passing};
}

}  // namespace

std::string current_environment() { return Config::recorded_active_subos(); }

std::string Outcome::first(std::string_view kind) const {
    for (const auto& d : data)
        if (d.kind == kind) return d.json;
    return {};
}

namespace {
// `environment` none: a project scope, whose SubOS is the project's own (Config::use_project); no
// environment of the home is put in force.
Outcome run_(std::optional<std::string_view> environment, const libxlings::Call& call, const Body& body);

// A call's variables for its length: stated as the core states its own (to the programs it starts,
// never into this program's environment once the library holds a home, D7), and each taken back
// to what it was after the call.
class Stated_ {
public:
    explicit Stated_(const std::vector<libxlings::Variable>& variables) {
        for (const auto& [name, value] : variables) {
            before_.emplace_back(name, utils::env_value(name));
            if (value) utils::set_env(name, *value);
            else utils::unset_env(name);
        }
    }
    ~Stated_() {
        for (auto it = before_.rbegin(); it != before_.rend(); ++it) {
            if (it->second) utils::set_env(it->first, *it->second);
            else utils::unset_env(it->first);
        }
    }
    Stated_(const Stated_&) = delete;
    Stated_& operator=(const Stated_&) = delete;

private:
    std::vector<libxlings::Variable> before_;
};
}  // namespace

Outcome run(std::string_view environment, const libxlings::Call& call, const Body& body) {
    return run_(environment, call, body);
}

void hear(const libxlings::Call& call, const std::function<void()>& body) {
    std::lock_guard one(gOne_);
    // The call's variables are in force here too (XLINGS_LOCK_TIMEOUT for a wait for the state lock), and
    // never this program's environment: the library has not claimed a home yet, so it is said here (D7).
    utils::embed_environment();
    const Stated_ stated(call.variables);
    log::set_sink([&](const log::Line& line, std::string_view plain) {
        if (call.observer) call.observer(Event{said_(line, plain)});
    });
    body();
    log::set_sink({});
}

namespace {
Outcome run_(std::optional<std::string_view> environment, const libxlings::Call& call, const Body& body) {
    std::lock_guard one(gOne_);
    const auto& observer = call.observer;
    const Stated_ stated(call.variables);
    Outcome out;
    std::recursive_mutex heard;   // events, lines and problems may come from the threads an operation starts; the observer is called one at a time

    // Lines the operation writes go to the observer, not the terminal.
    log::set_sink([&](const log::Line& line, std::string_view plain) {
        std::lock_guard lock(heard);
        if (observer) observer(Event{said_(line, plain)});
    });
    // A diagnostic is also the observer's, as the machine interface's `diagnostic` record (§6.3.3):
    // a program reading either transport hears the same notes, warnings and refusals.
    diag::set_observer([&](const diag::Diagnostic& d) {
        std::lock_guard lock(heard);
        out.problems.push_back(d);
        if (observer) observer(Event{DataEvent{"diagnostic", diag::to_json(d).dump()}});
    });

    // The scope is the one asked: an environment named, else the home's own current one. Never the
    // process's environment variable or working directory (those are the command line's inference).
    const auto previous = environment
        ? Config::set_active_subos_override(environment->empty() ? current_environment() : std::string(*environment))
        : Config::set_active_subos_override(std::string{});

    EventStream stream;
    stream.set_structured(true);
    stream.set_interactive(false);
    stream.set_can_confirm(false);
    stream.on_event([&](const Event& given) {
        const auto event = said(given);
        std::lock_guard lock(heard);
        if (const auto* data = std::get_if<DataEvent>(&event)) out.data.push_back(*data);
        else if (const auto* error = std::get_if<ErrorEvent>(&event)) out.error = *error;
        if (observer) observer(event);
    });

    try {
        out.exit = body(stream);
    } catch (const std::exception& e) {
        out.exit = 1;
        out.error = ErrorEvent{.code = ErrorCode::Internal, .message = e.what()};
    }

    (void)Config::set_active_subos_override(previous);
    diag::set_observer({});
    log::set_sink({});
    return out;
}
}  // namespace

Outcome run_apart(const libxlings::Call& call, const Body& body) {
    const auto& observer = call.observer;
    Outcome out;
    std::mutex heard;
    EventStream stream;
    stream.set_structured(true);
    stream.set_interactive(false);
    stream.set_can_confirm(false);
    stream.on_event([&](const Event& given) {
        const auto event = said(given);
        std::lock_guard lock(heard);
        if (const auto* data = std::get_if<DataEvent>(&event)) out.data.push_back(*data);
        else if (const auto* error = std::get_if<ErrorEvent>(&event)) out.error = *error;
        if (observer) observer(event);
    });
    try {
        out.exit = body(stream);
    } catch (const std::exception& e) {
        out.exit = 1;
        out.error = ErrorEvent{.code = ErrorCode::Internal, .message = e.what()};
    }
    return out;
}

Outcome run(const libxlings::Scope& scope, const libxlings::Call& call, const Body& body) {
    if (scope.project.empty()) return run_(scope.environment, call, body);
    return run_(std::nullopt, call, [&](EventStream& s) {
        Config::use_project(scope.project, scope.state);
        // A declaration that cannot be read is not read as an empty one (XT-24): the command line
        // acts on nothing of such a project, and so does a program that holds the library, which is
        // told by the same diagnostic.
        int rc = 0;
        if (const auto& failure = Config::project_declaration_failure(); failure.message.empty()) rc = body(s);
        else {
            // The file at fault: the declaration, or one it is built on.
            const auto file = failure.file.empty() ? Config::project_declaration() : std::filesystem::path(failure.file);
            diag::emit(view::unreadable(failure,
                                        std::format("this project's {} cannot be used: {}", file.filename().string(),
                                                    failure.text.empty() ? failure.message : failure.text),
                                        file.string()));
            rc = view::refusal_exit_code(failure);
        }
        Config::stop_project();
        return rc;
    });
}

luban::diag::Diagnostic make_problem(std::string code, std::string summary,
                                     std::vector<luban::diag::Action> actions,
                                     std::vector<luban::diag::Fact> facts) {
    luban::diag::Diagnostic d;
    d.level = luban::diag::Level::Error;
    d.code = std::move(code);
    d.summary = std::move(summary);
    d.actions = std::move(actions);
    d.facts = std::move(facts);
    return d;
}

bool holds_home(const std::filesystem::path& root) {
    const auto wanted = normal_(root);
    std::error_code ec;
    return std::filesystem::is_directory(wanted, ec)
        && (std::filesystem::exists(wanted / ".xlings.json", ec) || std::filesystem::exists(wanted / "home.json", ec)
            || std::filesystem::is_directory(luban::subos::HomeView{wanted}.subos_root(), ec) || std::filesystem::is_directory(wanted / "data", ec));
}

std::expected<std::filesystem::path, luban::diag::Diagnostic> claim_home(const std::filesystem::path& root, bool create) {
    std::lock_guard lock(gClaim_);
    const auto wanted = normal_(root);

    std::error_code ec;
    if (create && !gHome_) {
        std::filesystem::create_directories(wanted, ec);
        if (ec)
            return std::unexpected(make_problem("libxlings.permission", "the home's directory cannot be made", {},
                                                {{"path", wanted.string()}, {"why", ec.message()}}));
    }
    if (!create && !holds_home(wanted))
        return std::unexpected(make_problem(
            "libxlings.no_home", "there is no xlings home at that path",
            {{.label = "make one", .command = std::format("xlings self init --home {}", wanted.string())}},
            {{"path", wanted.string()}}));

    if (gHome_) {
        if (*gHome_ == wanted || gRaw_ == wanted) return *gHome_;
        return std::unexpected(make_problem(
            "libxlings.home_busy", "this process already works in another home", {},
            {{"open", gHome_->string()}, {"asked", wanted.string()}}));
    }

    // The core reads its home once, from the start of the process: say which, then let it resolve.
    // Said to the core and to the programs it starts, never into this program's environment
    // (design 2026-12-18 D7): from here on what the core states for itself is the children's.
    // This program's output is its own as well: a line no call hears is not on its stdout, and a phase that
    // goes on is the call's to hear.
    xlings::utils::embed_environment();
    log::reserve_stdout(true);
    luban::journal::set_announcer([](std::string_view text) { log::pulse("{}", text); });
    xlings::utils::set_env("XLINGS_HOME", wanted.string());
    const auto& paths = Config::paths();
    if (!paths.locatorError.empty())
        return std::unexpected(make_problem("libxlings.home_locator", paths.locatorError, {},
                                            {{"home", wanted.string()}}));
    if (normal_(paths.rawHomeDir) != wanted)
        return std::unexpected(make_problem(
            "libxlings.home_busy", "this process already works in another home",
            {},
            {{"open", paths.homeDir.string()}, {"asked", wanted.string()}}));
    gHome_ = normal_(paths.homeDir);
    gRaw_ = wanted;
    return *gHome_;
}

std::optional<luban::diag::Diagnostic> check_home(const std::filesystem::path& home) {
    std::lock_guard lock(gClaim_);
    if (gHome_ && (*gHome_ == normal_(home) || gRaw_ == normal_(home))) return std::nullopt;
    return make_problem("libxlings.home_not_open", "the home of this scope is not the one open in this process",
                        {}, {{"scope", normal_(home).string()}, {"open", gHome_ ? gHome_->string() : std::string("none")}});
}

std::optional<luban::diag::Diagnostic> check_environment(std::string_view environment) {
    if (environment.empty()) return std::nullopt;
    std::error_code ec;
    if (std::filesystem::is_directory(Config::subos_dir(std::string(environment)), ec)) return std::nullopt;
    return make_problem("libxlings.no_environment", std::format("the home has no environment named '{}'", environment),
                        {{.label = "see the environments", .command = "xlings subos list"}},
                        {{"environment", std::string(environment)}});
}

std::optional<luban::diag::Diagnostic> enter(const std::filesystem::path& home, std::string_view environment) {
    if (auto problem = check_home(home)) return problem;
    return check_environment(environment);
}

luban::diag::Diagnostic problem_of(const Outcome& outcome, std::string_view what) {
    if (!outcome.problems.empty()) {
        for (auto it = outcome.problems.rbegin(); it != outcome.problems.rend(); ++it)
            if (it->level == luban::diag::Level::Error) return *it;
        return outcome.problems.back();
    }
    luban::diag::Diagnostic d;
    d.level = luban::diag::Level::Error;
    if (outcome.error) {
        d.code = code_of_(outcome.error->code);
        d.summary = outcome.error->message;
        if (!outcome.error->hint.empty())
            d.actions.push_back({.label = "next", .command = outcome.error->hint});
    } else {
        d.code = "libxlings.failed";
        d.summary = std::format("{} failed (exit {}) and said nothing more", what, outcome.exit);
    }
    return d;
}

}  // namespace xlings::libapi
