module xlings.core.xself.update;

import std;
import xlings.core.utils;
import xlings.core.config;
import xlings.core.home;
import xlings.core.entry_binary;
import xlings.core.xself.init;
import xlings.core.xvm.db;
import xlings.core.log;
import xlings.terminal.glyph;
import luban.platform;

namespace xlings::xself {

namespace {
// The way back when updating in place cannot work: the install script
// installs over the home and keeps what is in it (`self install`'s normal
// path), on every platform.
std::string reinstall_command_() { return entry_reinstall_command(); }

// A step run as a child process: its own output is kept for a failure and shown live under -v, and
// what the step shows by default is the one line that says what it did (design 2026-12-14 D101).
struct Step {
    int rc{0};
    std::string out;
};

Step run_step_(const std::string& command) {
    if (log::get_level() == log::Level::Debug) return {luban::platform::exec(command), {}};
    auto [rc, out] = luban::platform::run_command_capture(command + " 2>&1");
    return {rc, std::move(out)};
}

// The last line of `out` that begins with a done or warning mark: what the child concluded, in the
// plain text a captured child writes. Said again as this program says it.
std::string conclusion_(const std::string& out) {
    std::string last;
    std::istringstream in(out);
    for (std::string line; std::getline(in, line);)
        if (line.starts_with(glyph::done) || line.starts_with(glyph::warn)) last = line;
    return last;
}

void say_conclusion_(const std::string& out) {
    const auto line = conclusion_(out);
    const auto space = line.find(' ');
    if (space != std::string::npos) log::status(line.starts_with(glyph::warn) ? log::Form::Caution : log::Form::Done, line.substr(space + 1));
}

void show_failure_(const Step& step) {
    if (!step.out.empty()) std::println(std::cerr, "{}", step.out);
}

}  // namespace

namespace fs = std::filesystem;

bool update_landed_on_index_build(std::string_view activeVersion) {
    // Empty is NOT a failure: it means nothing recorded an active version,
    // which is a different defect and one this command must not claim to have
    // diagnosed. Same rule `version_of` follows -- no observation is not a
    // verdict.
    if (activeVersion.empty()) return true;
    // The question is the PROVIDER: did `latest` land on a build an index
    // handed us, or stay on a `local:` one? Until 2026.9.2.1 an index install
    // always recorded a bare key, so "has a namespace" and "is not an index
    // build" were the same test. They are not any more: version keys are now
    // spelled by identity, and `xim:2026.9.2.1` is exactly what a default-index
    // install may write. Asking "has a colon" of that key reported a
    // successful upgrade as "nothing was upgraded" (#579). The only provider
    // that is not an index is `local`.
    const auto colon = activeVersion.find(':');
    if (colon == std::string_view::npos) return true;
    return activeVersion.substr(0, colon) != "local";
}

int cmd_update(bool user) {
    // Deployment S (design §4): this binary is a system package's. Replacing
    // it is the package manager's job, and installing a second xlings into
    // the home behind the user's back would leave two clients answering to
    // `xlings` depending on PATH order. Say so; `--user` is the explicit ask.
    if (!user) {
        const auto entry = home::describe_entry(luban::platform::get_executable_path(),
                                                Config::paths().homeDir);
        if (entry.system) {
            // The command for the package manager this host has.
            std::string how = "the system's package manager";
            std::error_code ec;
            for (auto [bin, cmd] : {std::pair{"/usr/bin/pacman", "sudo pacman -Syu xlings"},
                                    std::pair{"/usr/bin/apt-get", "sudo apt-get install --only-upgrade xlings"},
                                    std::pair{"/usr/bin/dnf", "sudo dnf upgrade xlings"},
                                    std::pair{"/usr/bin/zypper", "sudo zypper update xlings"},
                                    std::pair{"/sbin/apk", "sudo apk upgrade xlings"}}) {
                if (fs::exists(bin, ec)) { how = std::format("`{}`", cmd); break; }
            }
            log::error("{} belongs to a system package; update it with {}", entry.path.string(), how);
            log::error("  or install a user-level xlings into {} that updates itself: "
                       "`xlings self update --user`", Config::paths().homeDir.string());
            return 1;
        }
    }
    // Inside a SubOS session the home is the owner's, mounted read-only: the update is the owner's,
    // from outside (design 2026-12-17 §5.7).
    if (const char* mode = xlings::utils::env_cstr("XLINGS_SUBOS_MODE"); (mode && *mode) || !Config::home_context().writable()) {
        log::error("self update changes the home, which this session sees read-only; run it outside the session");
        return 1;
    }
    // The xlings selection belongs to the home (design 2026-12-17 D143): this command and the
    // commands it runs act on the default SubOS, whichever SubOS or project is active.
    Config::set_force_global_scope(true);
    // The steps before the last leave the home's upgrade to the version the update switches to,
    // which runs it once in `__upgrade-finish` (D149).
    xlings::utils::set_env("XLINGS_UPGRADE_DEFERRED", "1");
    xlings::utils::set_env("XLINGS_ACTIVE_SUBOS", "default");
    (void)Config::set_active_subos_override("default");
    // Both children run with `--ui-mode cli`: no progress bars. This command's
    // output is a short narrative of steps; a bar redrawn inside it, followed
    // by the next step's log, left the two glued together, and the downloads
    // here (index artifacts, the xlings payload) each still say when they
    // start and finish.
    xlings::utils::set_env("XLINGS_INDEX_PIN", "newest");
    const auto indexStep = run_step_("xlings --ui-mode cli update");
    int rc = indexStep.rc;
    xlings::utils::set_env("XLINGS_INDEX_PIN", "");
    if (rc == 0) {
        say_conclusion_(indexStep.out);
    }
    if (rc != 0) {
        show_failure_(indexStep);
        log::error("failed to update package index -- nothing was changed, you are still on {}",
                   Info::VERSION);
        log::error("  the other mirror:  xlings config --mirror {} && xlings self update",
                   Config::mirror() == "CN" ? "GLOBAL" : "CN");
        log::error("  or reinstall over this home (keeps everything in it): {}", reinstall_command_());
        return rc;
    }

    // Reach the newest index snapshot for THIS step only.
    //
    // Routing (#476) can put an older client on an older index snapshot -- and
    // that snapshot's own `pkgs/x/xlings.lua` names the `latest` of its era. A
    // client routed back would therefore be told it is already current and
    // could never upgrade, so it could never return to the newer index: a
    // deadlock guaranteed by construction, not a rare race.
    //
    // The upgrade path is exempt from routing. Only one recipe has to be
    // readable from the newer snapshot, and that recipe's shape (XLINGS_RES
    // plus per-arch sha256) has been stable across every release so far. If
    // the install fails partway the tree is newer than the client, and the
    // next `xlings update` routes it back -- the state self-heals.
    // What was active before, so a no-op update can say so (below).
    const auto activeBefore =
        xvm::get_active_version(Config::effective_workspace(), "xlings");
    xlings::utils::set_env("XLINGS_INDEX_PIN", "newest");
    // `--use`, because this command is not DECLINING to switch -- it is the
    // switch. Without it the install subprocess printed "xlings@<new>
    // installed, but 'xlings' still resolves to <old> -- `xlings use ...` to
    // switch", which was true when it was printed and false two lines later,
    // and sent the reader to run a no-op (#602).
    //
    // A "we did not switch" notice is a statement about the FINAL state of the
    // operation, so only the process that owns that state may make it. Telling
    // the child it owns the activation is what makes its statement true --
    // suppressing the message instead would leave two processes both deciding
    // whether to activate, which is the shape this whole change removes.
    if (luban::platform::stdout_is_terminal()) log::pulse("xlings  the latest version: downloading, verifying, switching");
    std::fflush(nullptr);
    const auto installStep = run_step_("xlings --ui-mode cli install xlings@latest -y --use");
    rc = installStep.rc;
    xlings::utils::set_env("XLINGS_INDEX_PIN", "");
    if (rc != 0) {
        show_failure_(installStep);
        // This used to warn and return 0. A failed upgrade then looked
        // exactly like a successful one: the install error scrolled past
        // under the progress bar, `self update` exited 0, and the user went
        // on running the old binary believing they were current. Observed
        // for real -- 0.4.69 against a CN mirror that had not been topped up
        // yet answered 404, and the command still reported success.
        //
        // Whichever way it failed -- absent from the index, download error,
        // hook failure -- the user asked to be upgraded and was not, so say
        // so and exit non-zero.
        log::error("could not install xlings@latest — you are still on the "
                   "current version");
        log::error("  hint: run `xlings install xlings@latest -y` to see why");
        log::error("  or reinstall over this home (keeps everything in it): {}", reinstall_command_());
        return rc;
    }

    // Kept, and now the only thing it can still change is the `latest` REF.
    //
    // The install above already activated the concrete version it resolved, so
    // this is normally a no-op. It stays because `latest` is a ref the home
    // records separately, and because `update_landed_on_index_build` below
    // judges the provider of whatever ended up active -- a check worth making
    // against the same spelling a user would get from `xlings use ... latest`.
    //
    // Deliberately NOT deleted as "a second actor": both calls go through the
    // same `xvm::cmd_use`, and the second one resolving to what the first one
    // already activated is idempotent, not a race. What was removed is the
    // second DECISION about whether to switch, not the second call.
    rc = luban::platform::exec("xlings use xlings latest");
    if (rc != 0) {
        log::error("installed xlings@latest but could not activate it");
        log::error("  hint: run `xlings use xlings latest` to see why");
        return rc;
    }

    // Did the update actually land on the index build? (#554)
    //
    // `use ... latest` resolves WITHIN the currently active provider, which is
    // defensible on its own -- switching provider for an ambiguous name behind
    // someone's back is worse. But it means that on a home which has ever
    // carried a `local:` build, `latest` keeps resolving to that build:
    //
    //     from 2026.8.17.1 active   ->  xlings -> 2026.8.17.1
    //     from local:0.4.51 active  ->  xlings -> local:0.4.51
    //
    // `use` returns 0 either way, because it did activate something. So this
    // command reported success and left the user on 0.4.51, silently and
    // forever -- measured on a real home the day 2026.8.17.1 shipped.
    //
    // The test is the PROVIDER, not the version. "Did the version change" is
    // the obvious check and it is wrong: on an already-current home nothing
    // changes and that is success, so it would fail every no-op update. What
    // this command means by "updated" is "running the build the index just
    // handed us", and a namespaced active version (`local:0.4.51`) is exactly
    // the statement that it is not -- an index install records a bare version.
    // Re-read the state the `use` above just wrote. Config loaded the
    // workspace at process start; judging the switch against that snapshot
    // reported "still active at <the old version>" one line after printing
    // the switch to the new one (#579).
    Config::reload_state();
    if (const auto active =
            xvm::get_active_version(Config::effective_workspace(), "xlings");
        !update_landed_on_index_build(active)) {
        const auto entry =
            entry_binary::version_of(entry_binary::path_of(Config::paths().homeDir));
        log::error("nothing was upgraded: xlings is still active at '{}'{}",
                   active,
                   entry.empty() ? std::string{}
                                 : std::format(" (the entry binary reports {})",
                                               entry));
        log::error("  `latest` resolves within the provider that is already "
                   "active, so a `{}` build keeps winning it",
                   active.substr(0, active.find(':')));
        log::error("  run:  xlings list xlings          (see what is installed)");
        log::error("  then: xlings use xlings <version> (a version with no "
                   "`<provider>:` prefix)");
        return 1;
    }

    // THE ENTRY STARTS THE VERSION SWITCHED TO (xlings#780). Every check above reads the
    // records, and the records were right when 2026.12.17.1 exited 0 here with its entry still
    // starting itself: the payload held only an image, and that client placed no door from it.
    // What a user runs is the entry, so the entry is asked; one that does not answer, or answers
    // another version, fails the update with the way that measurably recovers the home.
    if (const auto active = xvm::get_active_version(Config::effective_workspace(), "xlings"); !active.empty()) {
        const auto want = active.substr(active.find(':') == std::string::npos ? 0 : active.find(':') + 1);
        const auto entry = entry_binary::path_of(Config::paths().homeDir);
        std::error_code ec;
        // A home made to be run elsewhere has no entry that answers here.
        if (!Config::made_for_elsewhere() && fs::exists(entry, ec)) {
            if (const auto reported = entry_binary::version_of(entry); reported != want) {
                log::error("{} is selected, but the entry {} {}", want, Config::display_path(entry),
                           reported.empty() ? std::string("does not answer `--version`")
                                            : std::format("still starts xlings {}", reported));
                log::error("  reinstall over this home (keeps everything in it): {}", reinstall_command_());
                return 1;
            }
        }
    }

    // Nothing moved. `use` no longer announces a switch that did not happen,
    // so without this line an already-current home would end its update on
    // "is in the store" and leave the reader to infer the rest.
    if (const auto active =
            xvm::get_active_version(Config::effective_workspace(), "xlings");
        !active.empty()) {
        if (active == activeBefore)
            log::done("xlings  {} is the latest", active);
        else
            log::done("xlings  {} -> {}", activeBefore.empty() ? "none" : activeBefore, active);
    }

    // Did the SHIMS land on it too? (#615)
    //
    // The entry binary is not what a user runs: every name on PATH is a shim,
    // and on Windows a shim is a hard link to the entry's previous file object
    // until something relinks it. The install above re-pointed them; this is
    // the check that it happened, because "the entry is new" was exactly the
    // observation that let the old outcome report success -- `xlings
    // --version` kept printing the previous release with this command at 0.
    //
    // Only LEGACY stale shims fail the update: they run the previous client's
    // own dispatcher. A newer build that merely missed the relink hands off to
    // the entry at startup and is already correct.
    {
        const auto home = Config::paths().homeDir;
        std::size_t legacy = 0;
        for (const auto& group : find_stale_shims(home)) {
            legacy += group.legacy.size();
            if (!group.legacy.empty()) {
                log::error("{} shim(s) in {} still run the previous xlings: {}",
                           group.legacy.size(),
                           Config::display_path(group.binDir),
                           [&] {
                               std::string names;
                               for (std::size_t i = 0;
                                    i < group.legacy.size() && i < 6; ++i) {
                                   if (!names.empty()) names += ", ";
                                   names += group.legacy[i];
                               }
                               if (group.legacy.size() > 6) names += ", ...";
                               return names;
                           }());
            }
        }
        if (legacy != 0) {
            log::error("  run:  {}", entry_command(home, "self doctor --fix"));
            return 1;
        }
    }

    // The home's upgrade, by the version just switched to (design 2026-12-17 D149): this process is
    // the previous version and does not know the new format; the new one runs its steps and says
    // the result as this command's last line. One that cannot run leaves it to the next command.
    xlings::utils::set_env("XLINGS_UPGRADE_DEFERRED", "");
    const auto entry = xlings_binary_in_home(Config::paths().homeDir);
    if (!entry.empty() && luban::platform::run_argv({entry.string(), "__upgrade-finish"}) != 0)
        log::warn("the home's upgrade runs with the next xlings command");
    return 0;
}

}
