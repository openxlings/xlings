// Unit tests for the execution-identity layer (root / sudo awareness).
// Design: .agents/docs/2026-06-21-root-privilege-identity-design.md
//
// These run as a NON-root user in CI, which lets us pin the safety
// invariant: on the existing (non-root) path every helper returns exactly
// the historical behavior, so Linux-non-root / macOS / Windows are
// unaffected. The sudo-gated behavior is covered by the e2e test.

import std;
import xlings.platform;
import xlings.subos.door;
import luban.hostdoor.host;

import mcpplibs.os;
import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace {

void set_env_(const char* k, const char* v) { xlings::test::set_env(k, v); }
void unset_env_(const char* k) { xlings::test::unset_env(k); }

// RAII helper: set/restore a set of environment variables around a test.
struct EnvGuard {
    std::vector<std::pair<std::string, std::optional<std::string>>> saved;
    void set(const char* k, const char* v) {
        const char* cur = std::getenv(k);
        saved.emplace_back(k, cur ? std::optional<std::string>(cur) : std::nullopt);
        set_env_(k, v);
    }
    void unset(const char* k) {
        const char* cur = std::getenv(k);
        saved.emplace_back(k, cur ? std::optional<std::string>(cur) : std::nullopt);
        unset_env_(k);
    }
    ~EnvGuard() {
        for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
            if (it->second) set_env_(it->first.c_str(), it->second->c_str());
            else            unset_env_(it->first.c_str());
        }
    }
};

// ── Non-root invariants (the CI runtime) ────────────────────────────
UTest Identity__NonRootIsNotRoot{"Identity.NonRootIsNotRoot", except{mcpplibs::mtest::platform::windows}, [] {
    // CI / dev runs unprivileged. If this ever fails, the test runner is
    // root and the rest of the suite's assumptions don't hold. Windows' hosted
    // runners run elevated: there the door answers that rights are held.
    expect(!xlings::subos::door::is_admin());
}};

UTest Identity__ElevationIsRequiredExactlyWhenNotRoot{"Identity.ElevationIsRequiredExactlyWhenNotRoot", [] {
    // Privileged steps run through the host door's elevate, which runs them directly when this
    // process already has the rights (sudo is often absent in minimal root containers) and asks
    // otherwise; the door says who the program runs as.
    auto id = xlings::subos::door::identity();
    expect(fatal(id.has_value()));
    if (id->admin) expect(xlings::subos::door::rights_without_question());
}};

UTest Identity__SudoInvokerGatedOnRoot{"Identity.SudoInvokerGatedOnRoot", [] {
    // Even with SUDO_* present, a non-root process has no demotion target: the door reports an
    // invoker only for a program running as the administrator.
    EnvGuard env;
    env.set("SUDO_UID", "1000");
    env.set("SUDO_GID", "1000");
    env.set("SUDO_USER", "alice");
    auto id = xlings::subos::door::identity();
    expect(fatal(id.has_value()));
    if (!id->admin) expect(!id->invoker.has_value());
}};

UTest Identity__ChownToInvokerIsNoOpWhenNonRoot{"Identity.ChownToInvokerIsNoOpWhenNonRoot", [] {
    // Must be a harmless no-op off the sudo path (no throw, no effect).
    auto dir = std::filesystem::temp_directory_path()
             / ("xlings-id-test-" + std::to_string(
                   std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
    auto f = dir / "file.txt";
    std::ofstream(f) << "x";
    expect(nothrow([&] { xlings::subos::door::give_to_invoker(dir); }));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}};

// ── SUDO_* parsing (the host provider's, platform-independent) ─────
UTest Identity__ParseSudoEnvWellFormed{"Identity.ParseSudoEnvWellFormed", [] {
    auto inv = luban::hostdoor::host::parse_sudo("1000", "1001", "bob");
    expect(fatal(static_cast<bool>(inv.has_value())));
    expect(eq(inv->uid, 1000u));
    expect(eq(inv->gid, 1001u));
    expect(eq(inv->user, "bob"));
}};

UTest Identity__ParseSudoEnvMissingReturnsNullopt{"Identity.ParseSudoEnvMissingReturnsNullopt", [] {
    expect(!static_cast<bool>(luban::hostdoor::host::parse_sudo("", "", "").has_value()));
}};

UTest Identity__ParseSudoEnvMalformedReturnsNullopt{"Identity.ParseSudoEnvMalformedReturnsNullopt", [] {
    expect(!static_cast<bool>(luban::hostdoor::host::parse_sudo("not-a-number", "1000", "").has_value()));
}};

UTest Identity__ParseSudoEnvTrailingGarbageRejected{"Identity.ParseSudoEnvTrailingGarbageRejected", [] {
    expect(!static_cast<bool>(luban::hostdoor::host::parse_sudo("1000x", "1000", "").has_value()));
}};

UTest Identity__ParseSudoEnvUserOptional{"Identity.ParseSudoEnvUserOptional", [] {
    // Numeric ids are sufficient; SUDO_USER may legitimately be absent.
    auto inv = luban::hostdoor::host::parse_sudo("1000", "1000", "");
    expect(fatal(static_cast<bool>(inv.has_value())));
    expect(static_cast<bool>(inv->user.empty()));
}};

// ── target_home() ───────────────────────────────────────────────────
UTest Identity__TargetHomeIsHomeWhenNonSudo{"Identity.TargetHomeIsHomeWhenNonSudo", [] {
    // Off the sudo path, the target home must equal the ordinary home so rc
    // file placement is unchanged for the common case.
    const char* home = std::getenv("HOME");
    if (!home) skip((std::ostringstream{} << "HOME unset in this environment").str());
    expect(eq(xlings::subos::door::target_home(), std::filesystem::path(home)));
}};

} // namespace
