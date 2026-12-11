// Unit tests for the `subos_info` manifest block (subos slice 1).
//
// Design: .agents/docs/2026-08-05-subos-minimum-design.md
// Landing plan: .agents/docs/2026-08-05-subos-slice1-landing-plan.md
//
// The module deliberately takes paths and a resolver instead of reaching for
// Config, so everything here runs without a home on disk.
import std;
import xlings.subos.manifest;
import xlings.libs.json;
import xlings.subos.userdata;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace m = xlings::subos::manifest;
namespace fs = std::filesystem;

namespace {

m::Placeholders test_placeholders() {
    return m::Placeholders{
        .subosdir    = "/x/subos/default",
        .home        = "/home/u",
        .xlings_home = "/x",
        .pkgdir_of   = [](std::string_view binding) -> fs::path {
            if (binding == "compat.mesa@25.0.0") return "/x/pkgs/compat.mesa/25.0.0";
            if (binding == "fontconfig@2.15.0")  return "/x/pkgs/fontconfig/2.15.0";
            return {};   // unknown provider → unresolvable, on purpose
        },
    };
}

nlohmann::json doc_with(const nlohmann::json& envs,
                        std::string runtime = "glibc@2.39") {
    nlohmann::json d;
    d["workspace"] = nlohmann::json::object();
    d["subos_info"] = {
        {"schema_version", m::SCHEMA_VERSION},
        {"runtime", std::move(runtime)},
        {"envs", envs},
        {"created_at", "2026-08-05T14:23:11Z"},
        {"created_by", "xlings test"},
    };
    return d;
}

bool has(const std::vector<m::Finding>& fs, m::Defect d) {
    return std::ranges::any_of(fs, [&](const auto& f) { return f.kind == d; });
}

} // namespace

// ── runtime family ───────────────────────────────────────────────────
UTest SubosManifestRuntime__DerivesFamilyFromThePackageName{"SubosManifestRuntime.DerivesFamilyFromThePackageName", [] {
    expect(eq(m::family_of("glibc@2.39"), "linux-x86_64-glibc"));
    expect(eq(m::family_of("musl@1.2.5"), "linux-x86_64-musl"));
    expect(eq(m::family_of("glibc@2.39", "aarch64"), "linux-aarch64-glibc"));
    expect(eq(m::family_of("wasi-libc@0.1"), "wasm32-wasi"));
}};

// A family that is derived cannot contradict the runtime it came from, which
// is the whole reason it is not a stored field.
UTest SubosManifestRuntime__UnknownRuntimeIsNamedRatherThanGuessed{"SubosManifestRuntime.UnknownRuntimeIsNamedRatherThanGuessed", [] {
    expect(eq(m::family_of("something-else@1.0"), "unknown"));
    expect(eq(m::family_of(""), "unknown"));
}};

UTest SubosManifestRuntime__BindingShapeRequiresBothHalves{"SubosManifestRuntime.BindingShapeRequiresBothHalves", [] {
    expect(static_cast<bool>(m::is_binding("glibc@2.39")));
    expect(!static_cast<bool>(m::is_binding("glibc")));
    expect(!static_cast<bool>(m::is_binding("glibc@")));
    expect(!static_cast<bool>(m::is_binding("@2.39")));
}};

UTest SubosRuntime__ExactActiveVersionWithPayloadPasses{"SubosRuntime.ExactActiveVersionWithPayloadPasses", [] {
    m::Info info{.runtime = "glibc@2.44"};
    expect(!static_cast<bool>(m::check_runtime_activation(info, "2.44", true).has_value()));
}};

UTest SubosRuntime__MismatchNamesDeclaredAndActiveCoordinates{"SubosRuntime.MismatchNamesDeclaredAndActiveCoordinates", [] {
    m::Info info{.runtime = "glibc@2.44"};
    const auto mismatch = m::check_runtime_activation(info, "2.39", true);
    expect(fatal(static_cast<bool>(mismatch.has_value())));
    expect(eq(mismatch->declared, "glibc@2.44"));
    expect(eq(mismatch->active, "glibc@2.39"));
    expect(!static_cast<bool>(mismatch->payloadMissing));
}};

UTest SubosRuntime__MissingActiveVersionIsAMismatch{"SubosRuntime.MissingActiveVersionIsAMismatch", [] {
    m::Info info{.runtime = "glibc@2.44"};
    const auto mismatch = m::check_runtime_activation(info, "", true);
    expect(fatal(static_cast<bool>(mismatch.has_value())));
    expect(eq(mismatch->declared, "glibc@2.44"));
    expect(static_cast<bool>(mismatch->active.empty()));
    expect(!static_cast<bool>(mismatch->payloadMissing));
}};

UTest SubosRuntime__ExactActiveVersionStillRequiresItsPayload{"SubosRuntime.ExactActiveVersionStillRequiresItsPayload", [] {
    m::Info info{.runtime = "glibc@2.44"};
    const auto mismatch = m::check_runtime_activation(info, "2.44", false);
    expect(fatal(static_cast<bool>(mismatch.has_value())));
    expect(eq(mismatch->active, "glibc@2.44"));
    expect(static_cast<bool>(mismatch->payloadMissing));
}};

UTest SubosRuntime__NamespacedActiveVersionUsesItsVersionTail{"SubosRuntime.NamespacedActiveVersionUsesItsVersionTail", [] {
    m::Info info{.runtime = "glibc@2.44"};
    expect(!static_cast<bool>(m::check_runtime_activation(
        info, "xim:2.44", true).has_value()));
}};

// ── hosted runtimes: no payload to find, nothing to activate ─────────
//
// A subos runtime is not always a package. ucrt and macos_sdk are supplied by
// the OS -- "there is no ucrt payload to bind to" -- so the two facts every
// assertion above rests on (a payload exists, a version is active) are simply
// not available, and a checker that assumes they are reports a healthy
// Windows subos as broken.
//
// These are the arguments that make EVERY vendored case above fail. Passing
// them proves the predicate branches on the runtime's kind rather than on the
// name "glibc".
UTest SubosRuntime__HostedRuntimeWithNoPayloadIsNotAMismatch{"SubosRuntime.HostedRuntimeWithNoPayloadIsNotAMismatch", [] {
    m::Info info{.runtime = "ucrt@10.0.26100.0"};
    // No payload, nothing active: fatal for a vendored runtime, correct for
    // this one.
    expect(!static_cast<bool>(m::check_runtime_activation(info, "", false).has_value()));
}};

UTest SubosRuntime__HostedMacosSdkWithNoPayloadIsNotAMismatch{"SubosRuntime.HostedMacosSdkWithNoPayloadIsNotAMismatch", [] {
    m::Info info{.runtime = "macos_sdk@15.0"};
    expect(!static_cast<bool>(m::check_runtime_activation(info, "", false).has_value()));
}};

UTest SubosRuntime__VendoredRuntimeUnderTheSameArgumentsStillFails{"SubosRuntime.VendoredRuntimeUnderTheSameArgumentsStillFails", [] {
    // The control. Without it, "hosted passes" is indistinguishable from "the
    // predicate stopped checking anything".
    m::Info info{.runtime = "glibc@2.44"};
    const auto mismatch = m::check_runtime_activation(info, "", false);
    expect(fatal(static_cast<bool>(mismatch.has_value())));
    expect(static_cast<bool>(mismatch->payloadMissing));
}};

UTest SubosRuntime__HostedIsDecidedByNameNotByVersion{"SubosRuntime.HostedIsDecidedByNameNotByVersion", [] {
    expect(static_cast<bool>(m::runtime_is_hosted("ucrt")));
    expect(static_cast<bool>(m::runtime_is_hosted("ucrt@10.0.26100.0")));
    expect(static_cast<bool>(m::runtime_is_hosted("macos_sdk@15.0")));
    expect(!static_cast<bool>(m::runtime_is_hosted("glibc@2.44")));
    expect(!static_cast<bool>(m::runtime_is_hosted("musl@1.2.5")));
    expect(!static_cast<bool>(m::runtime_is_hosted("wasi-libc@0.1")));
}};

// ── the index coordinate is namespaced, never bare ───────────────────
//
// A bare name is ambiguous once a sub-index publishes one too; resolve_target
// errors on the ambiguity, and a caller reading "cannot answer" as "no
// answer" falls back to a constant. Measured once already -- 2026.8.27.1
// shipped with the mechanism dead for exactly this reason.
UTest SubosRuntime__RuntimeQueryCarriesTheNamespace{"SubosRuntime.RuntimeQueryCarriesTheNamespace", [] {
    expect(eq(m::runtime_query_for("glibc@2.44"), "xim:glibc"));
    expect(eq(m::runtime_query_for("musl@1.2.5"), "xim:musl"));
    // Accepts a bare name too: callers hold both forms.
    expect(eq(m::runtime_query_for("glibc"), "xim:glibc"));
}};

// ── runtime_abi round-trips, and absent stays absent ─────────────────
UTest SubosRuntime__RuntimeAbiIsWrittenAndReadBack{"SubosRuntime.RuntimeAbiIsWrittenAndReadBack", [] {
    const auto block = m::make_block({
        .runtime    = "musl@1.2.5",
        .by         = "xlings test",
        .intent     = m::Intent::Create,
        .runtimeAbi = "linux-x86_64-musl",
    });
    expect(eq(block.value("runtime_abi", std::string{}), "linux-x86_64-musl"));

    nlohmann::json doc;
    doc[std::string(m::BLOCK)] = block;
    expect(eq(m::parse(doc).runtime_abi, "linux-x86_64-musl"));
}};

UTest SubosRuntime__AbsentRuntimeAbiOmitsTheKeyRatherThanWritingEmpty{"SubosRuntime.AbsentRuntimeAbiOmitsTheKeyRatherThanWritingEmpty", [] {
    // Absent and empty are two spellings of one meaning, and having both
    // makes every reader handle it twice. It also matters for old manifests:
    // a reader must be able to tell "the package declared none" from "this
    // block predates the field", and neither is an empty string on disk.
    const auto block = m::make_block({
        .runtime = "glibc@2.44",
        .by      = "xlings test",
        .intent  = m::Intent::Create,
    });
    expect(!static_cast<bool>(block.contains("runtime_abi")));

    nlohmann::json doc;
    doc[std::string(m::BLOCK)] = block;
    expect(static_cast<bool>(m::parse(doc).runtime_abi.empty()));
}};

// ── invariants ───────────────────────────────────────────────────────
UTest SubosManifestValidate__AcceptsAWellFormedBlock{"SubosManifestValidate.AcceptsAWellFormedBlock", [] {
    expect(static_cast<bool>(m::validate_block(doc_with(nlohmann::json::object())).empty()));
}};

UTest SubosManifestValidate__ReportsAMissingBlock{"SubosManifestValidate.ReportsAMissingBlock", [] {
    nlohmann::json d;
    d["workspace"] = nlohmann::json::object();
    expect(static_cast<bool>(has(m::validate_block(d), m::Defect::BlockMissing)));
}};

// An empty envs object is the correct state for a subos with no declarations,
// and must not be confused with a missing one — the whole point of writing {}
// at creation is that no reader has to handle "absent".
UTest SubosManifestValidate__EmptyEnvsIsValidButAbsentEnvsIsNot{"SubosManifestValidate.EmptyEnvsIsValidButAbsentEnvsIsNot", [] {
    expect(static_cast<bool>(m::validate_block(doc_with(nlohmann::json::object())).empty()));

    auto d = doc_with(nlohmann::json::object());
    d["subos_info"].erase("envs");
    expect(static_cast<bool>(has(m::validate_block(d), m::Defect::EnvsMalformed)));
}};

UTest SubosManifestValidate__RejectsAMalformedRuntime{"SubosManifestValidate.RejectsAMalformedRuntime", [] {
    expect(static_cast<bool>(has(m::validate_block(doc_with(nlohmann::json::object(), "glibc")),
                    m::Defect::RuntimeMalformed)));
}};

UTest SubosManifestValidate__RejectsAProviderKeyThatIsNotABinding{"SubosManifestValidate.RejectsAProviderKeyThatIsNotABinding", [] {
    auto d = doc_with({{"compat.mesa", nlohmann::json::array()}});
    expect(static_cast<bool>(has(m::validate_block(d), m::Defect::EnvsMalformed)));
}};

UTest SubosManifestValidate__RejectsADeclarationWithAnOpThisSliceCannotApply{"SubosManifestValidate.RejectsADeclarationWithAnOpThisSliceCannotApply", [] {
    auto d = doc_with({{"compat.mesa@25.0.0", nlohmann::json::array({
        {{"var", "PATH"}, {"op", "append"}, {"value", "x"}},
    })}});
    expect(static_cast<bool>(has(m::validate_block(d), m::Defect::EnvDeclMalformed)));
}};

UTest SubosManifestValidate__RejectsAFutureSchemaVersion{"SubosManifestValidate.RejectsAFutureSchemaVersion", [] {
    auto d = doc_with(nlohmann::json::object());
    d["subos_info"]["schema_version"] = m::SCHEMA_VERSION + 1;
    expect(static_cast<bool>(has(m::validate_block(d), m::Defect::SchemaUnsupported)));
}};

UTest SubosManifestValidate__ReportsMissingProvenance{"SubosManifestValidate.ReportsMissingProvenance", [] {
    auto d = doc_with(nlohmann::json::object());
    d["subos_info"]["created_by"] = "";
    expect(static_cast<bool>(has(m::validate_block(d), m::Defect::ProvenanceMissing)));
}};

// validate() on disk, including the case that must not be treated as "absent":
// a file that exists but does not parse. Silently reading it as {} would let a
// repair rewrite a document it never managed to read.
UTest SubosManifestValidate__DistinguishesAbsentFromUnreadable{"SubosManifestValidate.DistinguishesAbsentFromUnreadable", [] {
    auto dir = fs::temp_directory_path() / "xlings_subos_manifest_validate";
    fs::remove_all(dir);
    fs::create_directories(dir);

    expect(static_cast<bool>(has(m::validate(dir), m::Defect::ConfigMissing)));

    std::ofstream(m::config_path(dir)) << "{ this is not json";
    expect(static_cast<bool>(has(m::validate(dir), m::Defect::ConfigUnreadable)));

    std::ofstream(m::config_path(dir)) << doc_with(nlohmann::json::object()).dump(2);
    expect(static_cast<bool>(m::validate(dir).empty()));

    fs::remove_all(dir);
}};

UTest SubosManifestValidate__ReportsAMissingDirectory{"SubosManifestValidate.ReportsAMissingDirectory", [] {
    expect(static_cast<bool>(has(m::validate(fs::temp_directory_path() / "xlings_no_such_subos"),
                    m::Defect::DirMissing)));
}};

// ── declarations ─────────────────────────────────────────────────────
UTest SubosManifestEnv__RecordsUnderTheProviderBinding{"SubosManifestEnv.RecordsUnderTheProviderBinding", [] {
    auto d = doc_with(nlohmann::json::object());
    expect(static_cast<bool>(m::add_env(d, "compat.mesa@25.0.0",
                           {"LIBGL_DRIVERS_PATH", "set", "${pkgdir}/lib/dri"})));
    expect(fatal(static_cast<bool>(d["subos_info"]["envs"].contains("compat.mesa@25.0.0"))));
    expect(eq(d["subos_info"]["envs"]["compat.mesa@25.0.0"].size(), 1u));
}};

// config() runs again on every dependent package's install. Without this the
// section would grow a duplicate row per rebuild.
UTest SubosManifestEnv__IsIdempotentOnTheWholeTriple{"SubosManifestEnv.IsIdempotentOnTheWholeTriple", [] {
    auto d = doc_with(nlohmann::json::object());
    const m::EnvDecl decl{"LIBGL_DRIVERS_PATH", "set", "${pkgdir}/lib/dri"};

    expect(static_cast<bool>(m::add_env(d, "compat.mesa@25.0.0", decl)));
    expect(!static_cast<bool>(m::add_env(d, "compat.mesa@25.0.0", decl)));
    expect(eq(d["subos_info"]["envs"]["compat.mesa@25.0.0"].size(), 1u));

    // A different value for the same variable is a new declaration, not a
    // duplicate — the manifest records what was asked for, and resolve()
    // decides what wins.
    expect(static_cast<bool>(m::add_env(d, "compat.mesa@25.0.0",
                           {"LIBGL_DRIVERS_PATH", "set", "${pkgdir}/lib/other"})));
    expect(eq(d["subos_info"]["envs"]["compat.mesa@25.0.0"].size(), 2u));
}};

// The gap the test above documents rather than closes: `add_env` records "a
// different value for the same variable" as a NEW declaration, so when a
// recipe's declarations change, the section holds both generations forever.
//
// Measured while moving mesa's discovery paths from `${pkgdir}` to
// `${subosdir}`: LIBGL_DRIVERS_PATH resolved to the new subos directory followed
// by a stale payload path, and __EGL_VENDOR_LIBRARY_DIRS listed one directory
// twice. Nothing reported it, and once that payload is collected the stale entry
// is a dead directory the loader walks past.
//
// A recipe owns its binding's section -- that is what lets uninstall need no
// cleanup code in the recipe -- and owning it has to include removing a
// declaration.
UTest SubosManifestEnv__SetSectionReplacesRatherThanAccumulating{"SubosManifestEnv.SetSectionReplacesRatherThanAccumulating", [] {
    auto d = doc_with(nlohmann::json::object());
    const std::string b = "mesa@25.0.7.1";

    expect(fatal(static_cast<bool>(m::set_env_section(d, b, {
        {"LIBGL_DRIVERS_PATH", "prepend", "${pkgdir}/lib/dri"},
        {"__EGL_VENDOR_LIBRARY_DIRS", "prepend", "${pkgdir}/share/glvnd/egl_vendor.d"},
    }))));
    expect(fatal(eq(d["subos_info"]["envs"][b].size(), 2u)));

    // The recipe changes where it points. The OLD rows must be gone, not joined.
    expect(fatal(static_cast<bool>(m::set_env_section(d, b, {
        {"LIBGL_DRIVERS_PATH", "prepend", "${subosdir}/usr/lib/dri"},
        {"__EGL_VENDOR_LIBRARY_DIRS", "prepend", "${subosdir}/share/glvnd/egl_vendor.d"},
    }))));
    expect(fatal(eq(d["subos_info"]["envs"][b].size(), 2u)));
    const auto dumped = d["subos_info"]["envs"][b].dump();
    expect(eq(dumped.find("${pkgdir}"), std::string::npos)) << dumped;
    expect(ne(dumped.find("${subosdir}/usr/lib/dri"), std::string::npos)) << dumped;

    // Unchanged input reports no change, so a caller can skip the write.
    expect(!static_cast<bool>(m::set_env_section(d, b, {
        {"LIBGL_DRIVERS_PATH", "prepend", "${subosdir}/usr/lib/dri"},
        {"__EGL_VENDOR_LIBRARY_DIRS", "prepend", "${subosdir}/share/glvnd/egl_vendor.d"},
    })));

    // Another package's section is untouched: ownership is by binding.
    m::add_env(d, "nvidia-gl-host-link@0.1.0",
               {"__EGL_VENDOR_LIBRARY_DIRS", "prepend", "${subosdir}/share/glvnd/egl_vendor.d"});
    expect(fatal(static_cast<bool>(m::set_env_section(d, b, {
        {"XDG_DATA_DIRS", "prepend", "${subosdir}/share"},
    }))));
    expect(eq(d["subos_info"]["envs"]["nvidia-gl-host-link@0.1.0"].size(), 1u));
}};

// Two providers naming the SAME directory is the intended arrangement, not a
// mistake to preserve: mesa and nvidia-gl-host-link both declare the shared
// glvnd vendor directory so that either one being absent does not remove it for
// the other. Joined verbatim, that path appeared on
// __EGL_VENDOR_LIBRARY_DIRS twice.
//
// The shim side already de-duplicated (xvm/shim.cppm merge_shim_env_value, added
// when a doubled GIT_SSL_CAINFO broke every HTTPS git transport). This is the
// second answerer agreeing with the first.
UTest SubosManifestEnv__IdenticalPrependsFromTwoProvidersAppearOnce{"SubosManifestEnv.IdenticalPrependsFromTwoProvidersAppearOnce", [] {
    auto d = doc_with(nlohmann::json::object());
    const std::string shared = "${subosdir}/share/glvnd/egl_vendor.d";
    m::add_env(d, "mesa@25.0.7.1", {"__EGL_VENDOR_LIBRARY_DIRS", "prepend", shared});
    m::add_env(d, "nvidia-gl-host-link@0.1.0",
               {"__EGL_VENDOR_LIBRARY_DIRS", "prepend", shared});

    auto info = m::parse(d);
    auto resolved = m::resolve(info, m::Placeholders{
        .subosdir = "/home/u/.xlings/subos/default",
        .pkgdir_of = [](std::string_view) { return std::filesystem::path{"/payload"}; },
    });
    expect(fatal(eq(resolved.size(), 1u)));
    const auto& v = resolved.front();
    expect(eq(v.var, "__EGL_VENDOR_LIBRARY_DIRS"));
    expect(eq(v.value, "/home/u/.xlings/subos/default/share/glvnd/egl_vendor.d"))
        << "the shared directory must appear once, not once per provider";
    // Both providers are still recorded -- de-duplication is about the resolved
    // value, not about forgetting who asked.
    expect(eq(v.providers.size(), 2u));
}};

UTest SubosManifestEnv__RemovingAProviderTakesItsWholeSectionAndNothingElse{"SubosManifestEnv.RemovingAProviderTakesItsWholeSectionAndNothingElse", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0", {"LIBGL_DRIVERS_PATH", "set", "a"});
    m::add_env(d, "fontconfig@2.15.0",  {"FONTCONFIG_PATH",    "set", "b"});

    expect(static_cast<bool>(m::remove_provider(d, "compat.mesa@25.0.0")));
    expect(!static_cast<bool>(d["subos_info"]["envs"].contains("compat.mesa@25.0.0")));
    expect(static_cast<bool>(d["subos_info"]["envs"].contains("fontconfig@2.15.0")));

    // Removing what is not there is a no-op, not a failure: uninstall runs for
    // packages that never declared anything.
    expect(!static_cast<bool>(m::remove_provider(d, "compat.mesa@25.0.0")));
}};

UTest SubosManifestEnv__EnvsSurvivesAsAnEmptyObjectAfterTheLastRemoval{"SubosManifestEnv.EnvsSurvivesAsAnEmptyObjectAfterTheLastRemoval", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0", {"LIBGL_DRIVERS_PATH", "set", "a"});
    m::remove_provider(d, "compat.mesa@25.0.0");

    expect(fatal(static_cast<bool>(d["subos_info"]["envs"].is_object())));
    expect(static_cast<bool>(d["subos_info"]["envs"].empty()));
    expect(static_cast<bool>(m::validate_block(d).empty()));
}};

UTest SubosManifestEnv__FindsStaleProvidersOfTheSamePackageAcrossVersions{"SubosManifestEnv.FindsStaleProvidersOfTheSamePackageAcrossVersions", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0", {"A", "set", "1"});
    m::add_env(d, "compat.mesa@24.0.0", {"A", "set", "2"});
    m::add_env(d, "fontconfig@2.15.0",  {"B", "set", "3"});

    auto found = m::providers_named(d, "compat.mesa");
    expect(eq(found.size(), 2u));
}};

// ── placeholders ─────────────────────────────────────────────────────
UTest SubosManifestExpand__SubstitutesEveryKnownPlaceholder{"SubosManifestExpand.SubstitutesEveryKnownPlaceholder", [] {
    auto ph = test_placeholders();
    expect(eq(m::expand("${pkgdir}/lib/dri", "compat.mesa@25.0.0", ph), "/x/pkgs/compat.mesa/25.0.0/lib/dri"));
    expect(eq(m::expand("${subosdir}/usr", "any@1", ph), "/x/subos/default/usr"));
    expect(eq(m::expand("${home}/.cache", "any@1", ph), "/home/u/.cache"));
    expect(eq(m::expand("${xlings_home}/data", "any@1", ph), "/x/data"));
}};

UTest SubosManifestExpand__HandlesSeveralPlaceholdersAndPlainText{"SubosManifestExpand.HandlesSeveralPlaceholdersAndPlainText", [] {
    auto ph = test_placeholders();
    expect(eq(m::expand("a:${home}/b:${xlings_home}/c", "any@1", ph), "a:/home/u/b:/x/c"));
}};

// The reason unresolvable does not mean empty: "${pkgdir}/lib/dri" collapsing
// to "/lib/dri" is a real path on the host, outside the subos, and a driver
// search would follow it. Leaving the text intact keeps the failure visible.
UTest SubosManifestExpand__LeavesAnUnresolvableProviderVerbatim{"SubosManifestExpand.LeavesAnUnresolvableProviderVerbatim", [] {
    auto ph = test_placeholders();
    const auto out = m::expand("${pkgdir}/lib/dri", "never.installed@9.9", ph);
    expect(eq(out, "${pkgdir}/lib/dri"));
    expect(static_cast<bool>(m::has_unresolved(out)));
}};

UTest SubosManifestExpand__LeavesUnknownAndUnterminatedPlaceholdersVerbatim{"SubosManifestExpand.LeavesUnknownAndUnterminatedPlaceholdersVerbatim", [] {
    auto ph = test_placeholders();
    expect(eq(m::expand("${nope}/x", "any@1", ph), "${nope}/x"));
    expect(eq(m::expand("${unterminated", "any@1", ph), "${unterminated"));
    expect(eq(m::expand("plain", "any@1", ph), "plain"));
}};

// ── resolution ───────────────────────────────────────────────────────
UTest SubosManifestResolve__ExpandsAndSortsDeclarations{"SubosManifestResolve.ExpandsAndSortsDeclarations", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0",
               {"LIBGL_DRIVERS_PATH", "set", "${pkgdir}/lib/dri"});
    m::add_env(d, "compat.mesa@25.0.0",
               {"__EGL_VENDOR_LIBRARY_DIRS", "set", "${pkgdir}/share/glvnd"});

    auto resolved = m::resolve(m::parse(d), test_placeholders());
    expect(fatal(eq(resolved.size(), 2u)));
    expect(eq(resolved[0].var, "LIBGL_DRIVERS_PATH"));
    expect(eq(resolved[0].value, "/x/pkgs/compat.mesa/25.0.0/lib/dri"));
    expect(eq(resolved[1].var, "__EGL_VENDOR_LIBRARY_DIRS"));
    expect(!static_cast<bool>(resolved[0].conflicted));
}};

UTest SubosManifestResolve__PrependsComposeWithoutBeingAConflict{"SubosManifestResolve.PrependsComposeWithoutBeingAConflict", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0", {"XDG_DATA_DIRS", "prepend", "${pkgdir}/share"});
    m::add_env(d, "fontconfig@2.15.0",  {"XDG_DATA_DIRS", "prepend", "${pkgdir}/share"});

    auto resolved = m::resolve(m::parse(d), test_placeholders());
    expect(fatal(eq(resolved.size(), 1u)));
    expect(eq(resolved[0].op, "prepend"));
    expect(!static_cast<bool>(resolved[0].conflicted));
    // Later provider nearer the front: "the newest thing installed is found
    // first". Ordering is by binding, so it does not depend on install history.
    expect(eq(resolved[0].value, "/x/pkgs/fontconfig/2.15.0/share:/x/pkgs/compat.mesa/25.0.0/share"));
    expect(eq(resolved[0].providers.size(), 2u));
}};

UTest SubosManifestResolve__TwoSetsOnOneVariableAreReportedAsAConflict{"SubosManifestResolve.TwoSetsOnOneVariableAreReportedAsAConflict", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0", {"MESA_LOADER_DRIVER_OVERRIDE", "set", "a"});
    m::add_env(d, "fontconfig@2.15.0",  {"MESA_LOADER_DRIVER_OVERRIDE", "set", "b"});

    auto resolved = m::resolve(m::parse(d), test_placeholders());
    expect(fatal(eq(resolved.size(), 1u)));
    expect(static_cast<bool>(resolved[0].conflicted));
    // Last in binding order wins. The value matters less than the fact that it
    // is the same on every machine holding this manifest.
    expect(eq(resolved[0].value, "b"));
}};

UTest SubosManifestResolve__SetBeatsPrependAndSaysSo{"SubosManifestResolve.SetBeatsPrependAndSaysSo", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "compat.mesa@25.0.0", {"XDG_DATA_DIRS", "prepend", "p"});
    m::add_env(d, "fontconfig@2.15.0",  {"XDG_DATA_DIRS", "set",     "s"});

    auto resolved = m::resolve(m::parse(d), test_placeholders());
    expect(fatal(eq(resolved.size(), 1u)));
    expect(eq(resolved[0].op, "set"));
    expect(eq(resolved[0].value, "s"));
    expect(static_cast<bool>(resolved[0].conflicted));
}};

// Resolution must be a function of the manifest alone. Two homes holding the
// same bytes have to export the same values, or a shared subos description
// describes nothing.
UTest SubosManifestResolve__DoesNotDependOnDeclarationOrder{"SubosManifestResolve.DoesNotDependOnDeclarationOrder", [] {
    auto forwards = doc_with(nlohmann::json::object());
    m::add_env(forwards, "a.pkg@1.0", {"V", "prepend", "one"});
    m::add_env(forwards, "b.pkg@1.0", {"V", "prepend", "two"});

    auto backwards = doc_with(nlohmann::json::object());
    m::add_env(backwards, "b.pkg@1.0", {"V", "prepend", "two"});
    m::add_env(backwards, "a.pkg@1.0", {"V", "prepend", "one"});

    auto ph = test_placeholders();
    expect(eq(m::resolve(m::parse(forwards), ph)[0].value, m::resolve(m::parse(backwards), ph)[0].value));
}};

UTest SubosManifestResolve__FlagsAValueItCouldNotExpand{"SubosManifestResolve.FlagsAValueItCouldNotExpand", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "never.installed@9.9", {"V", "set", "${pkgdir}/lib"});

    auto resolved = m::resolve(m::parse(d), test_placeholders());
    expect(fatal(eq(resolved.size(), 1u)));
    expect(static_cast<bool>(resolved[0].unresolved));
}};

// ── creation ─────────────────────────────────────────────────────────
UTest SubosManifestBlock__NewBlockSatisfiesItsOwnInvariants{"SubosManifestBlock.NewBlockSatisfiesItsOwnInvariants", [] {
    nlohmann::json d;
    d["workspace"]  = nlohmann::json::object();
    d["subos_info"] = m::make_block({
        .runtime = std::string(m::DEFAULT_RUNTIME_FALLBACK),
        .by      = "xlings test",
        .intent  = m::Intent::Create,
    });

    expect(static_cast<bool>(m::validate_block(d).empty()));

    auto info = m::parse(d);
    expect(eq(info.schema_version, m::SCHEMA_VERSION));
    expect(eq(info.runtime, m::DEFAULT_RUNTIME_FALLBACK));
    expect(static_cast<bool>(info.envs.empty()));
    expect(!static_cast<bool>(info.created_at.empty()));
}};

// The default is a value the tests must not pin (it moves with the packaged
// glibc), but it must always be a well-formed binding — a malformed default
// would make every fresh subos fail its own validation.
UTest SubosManifestBlock__DefaultRuntimeIsAWellFormedBinding{"SubosManifestBlock.DefaultRuntimeIsAWellFormedBinding", [] {
    expect(static_cast<bool>(m::is_binding(m::DEFAULT_RUNTIME_FALLBACK)));
}};

// host_glibc: written when known, absent when not. Absent and unknown must
// read identically, so a pre-C1 manifest needs no migration.
UTest SubosManifestBlock__HostGlibcIsRecordedWhenKnown{"SubosManifestBlock.HostGlibcIsRecordedWhenKnown", [] {
    nlohmann::json d;
    d["workspace"]  = nlohmann::json::object();
    d["subos_info"] = m::make_block({
        .runtime   = std::string(m::DEFAULT_RUNTIME_FALLBACK),
        .by        = "xlings test",
        .hostGlibc = "2.39",
        .intent    = m::Intent::Create,
    });

    expect(static_cast<bool>(m::validate_block(d).empty()));
    expect(eq(m::parse(d).host_glibc, "2.39"));
}};

UTest SubosManifestBlock__HostGlibcIsOmittedWhenUnknown{"SubosManifestBlock.HostGlibcIsOmittedWhenUnknown", [] {
    nlohmann::json d;
    d["workspace"]  = nlohmann::json::object();
    d["subos_info"] = m::make_block({
        .runtime = std::string(m::DEFAULT_RUNTIME_FALLBACK),
        .by      = "xlings test",
        .intent  = m::Intent::Create,
    });

    expect(!static_cast<bool>(d["subos_info"].contains("host_glibc")));
    expect(static_cast<bool>(m::parse(d).host_glibc.empty()));
    expect(static_cast<bool>(m::validate_block(d).empty()));
}};

// ── rebuild keeps the declared runtime ───────────────────────────────
//
// A block can be invalid for reasons that have nothing to do with its
// runtime. Rebuilding used to reset the runtime to the caller's fallback,
// which after a default bump silently re-declares an existing subos against
// a libc its payloads were never built for.
UTest SubosManifestPreserve__KeepsAValidRuntimeThroughARebuild{"SubosManifestPreserve.KeepsAValidRuntimeThroughARebuild", [] {
    nlohmann::json d;
    d["subos_info"] = {
        {"schema_version", 99},          // invalid on purpose
        {"runtime", "glibc@2.39"},       // valid, and not the default
        {"envs", 42},                    // invalid on purpose
    };
    expect(!static_cast<bool>(m::validate_block(d).empty()));
    expect(eq(m::runtime_for({}, d, m::Intent::Create, m::DEFAULT_RUNTIME_FALLBACK), "glibc@2.39"));
    expect(eq(m::runtime_for({}, d, m::Intent::Describe), "glibc@2.39"));
}};

UTest SubosManifestPreserve__CreateFallsBackWhenTheRuntimeItselfIsMalformed{"SubosManifestPreserve.CreateFallsBackWhenTheRuntimeItselfIsMalformed", [] {
    nlohmann::json d;
    d["subos_info"] = { {"runtime", "glibc"} };   // no version half
    expect(eq(m::runtime_for({}, d, m::Intent::Create, "glibc@2.44"), "glibc@2.44"));

    nlohmann::json absent;
    absent["subos_info"] = nlohmann::json::object();
    expect(eq(m::runtime_for({}, absent, m::Intent::Create, "glibc@2.44"), "glibc@2.44"));

    nlohmann::json noBlock = nlohmann::json::object();
    expect(eq(m::runtime_for({}, noBlock, m::Intent::Create, "glibc@2.44"), "glibc@2.44"));
}};

// ── the default is a PARAMETER, not a constant read inside ───────────
//
// The version a fresh subos gets now comes from the index, resolved by the
// caller (subos::resolve_default_runtime) and handed in here. These pin the
// half that lives in this module: that step 5 uses what it was given, that it
// only exists under Create, and that every earlier step still outranks it.
//
// Written with a version no constant in the tree contains, so none of them can
// pass by coincidence.
UTest SubosManifestDefault__Step5UsesTheCallersDefaultNotAConstant{"SubosManifestDefault.Step5UsesTheCallersDefaultNotAConstant", [] {
    nlohmann::json empty = nlohmann::json::object();
    expect(eq(m::runtime_for({}, empty, m::Intent::Create, {}, "glibc@9.9.9"), "glibc@9.9.9"));
    // And the fallback is what an omitted argument means -- the signature has
    // to stay usable from a caller with no home and no index on disk.
    expect(eq(m::runtime_for({}, empty, m::Intent::Create), std::string(m::DEFAULT_RUNTIME_FALLBACK)));
}};

UTest SubosManifestDefault__DescribeNeverReachesStep5{"SubosManifestDefault.DescribeNeverReachesStep5", [] {
    nlohmann::json empty = nlohmann::json::object();
    // Not "returns the fallback": returns NOTHING. A constant here would be a
    // guess recorded as a fact, which is the defect this file already fixed.
    expect(eq(m::runtime_for({}, empty, m::Intent::Describe, {}, "glibc@9.9.9"), ""));
}};

UTest SubosManifestDefault__ARecordedBindingStillOutranksTheResolvedDefault{"SubosManifestDefault.ARecordedBindingStillOutranksTheResolvedDefault", [] {
    nlohmann::json d;
    d["subos_info"] = { {"runtime", "glibc@2.39"} };
    expect(eq(m::runtime_for({}, d, m::Intent::Create, {}, "glibc@9.9.9"), "glibc@2.39"));
}};

UTest SubosManifestDefault__ExplicitRequestStillOutranksTheResolvedDefault{"SubosManifestDefault.ExplicitRequestStillOutranksTheResolvedDefault", [] {
    nlohmann::json empty = nlohmann::json::object();
    expect(eq(m::runtime_for({}, empty, m::Intent::Create, "glibc@2.39",
                             "glibc@9.9.9"), "glibc@2.39"));
}};

UTest SubosManifestDefault__RuntimeSourceRoundTripsAndIsOmittedWhenEmpty{"SubosManifestDefault.RuntimeSourceRoundTripsAndIsOmittedWhenEmpty", [] {
    auto withSource = m::make_block({
        .runtime = "glibc@9.9.9",
        .by = "xlings test",
        .runtimeSource = std::string(m::RUNTIME_SOURCE_INDEX),
    });
    expect(eq(withSource.value("runtime_source", std::string{}), "index"));

    // Absent, not empty-string: the same spelling of "nothing to say" the
    // rest of this block uses, and what every manifest written before the
    // key existed already looks like.
    auto without = m::make_block({.runtime = "glibc@9.9.9", .by = "xlings test"});
    expect(!static_cast<bool>(without.contains("runtime_source")));

    nlohmann::json doc;
    doc[std::string(m::BLOCK)] = withSource;
    expect(eq(m::parse(doc).runtime_source, "index"));
    nlohmann::json bare;
    bare[std::string(m::BLOCK)] = without;
    expect(eq(m::parse(bare).runtime_source, ""));
}};

// ── the subos layer's one live version ───────────────────────────────
//
// The store holds many versions by design, each consumer freezes one into its
// own RPATH, and the subos in between is live at exactly one. Nothing enforced
// that middle line: installing a second version appended a second provider
// section and BOTH contributed. Measured on a real home as mesa@25.0.7 and
// mesa@25.0.7.1 both on __EGL_VENDOR_LIBRARY_DIRS, EGL enumerating the device
// twice, and doctor silent -- two records agreeing on an answer the model
// forbids.
//
// The fix is not that a second install unbinds the first. `install` adds to
// the store and `use` selects; making install a second selector would be one
// more answerer to a question that already has one. It is that activation
// reads xvm's answer, which is recorded in the same file as the declarations.
UTest SubosActiveVersions__ReadsTheWorkspaceFromTheSameDocument{"SubosActiveVersions.ReadsTheWorkspaceFromTheSameDocument", [] {
    auto d = doc_with(nlohmann::json::object());
    d["workspace"]["mesa"] = {{"active", "25.0.7.1"},
                              {"installed", {"25.0.7", "25.0.7.1"}}};
    d["workspace"]["nothing"] = {{"installed", {"1.0"}}};   // no active key

    auto active = m::active_versions(d);
    expect(eq(active.size(), 1u));
    expect(eq(active.at("mesa"), "25.0.7.1"));
    expect(!static_cast<bool>(active.contains("nothing")));
}};

UTest SubosSelectEffective__OnlyTheActiveVersionContributes{"SubosSelectEffective.OnlyTheActiveVersionContributes", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "old"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "new"});
    d["workspace"]["mesa"] = {{"active", "25.0.7.1"}};

    auto eff = m::select_effective(m::parse(d), m::active_versions(d));
    expect(fatal(eq(eff.envs.size(), 1u)));
    expect(eq(eff.envs[0].binding, "mesa@25.0.7.1"));
}};

// The dormant section is the feature, not the defect: it is what lets
// `xlings use pkg@<older>` restore an environment without a reinstall.
UTest SubosSelectEffective__TheDormantSectionSurvivesInTheRecord{"SubosSelectEffective.TheDormantSectionSurvivesInTheRecord", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "old"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "new"});
    d["workspace"]["mesa"] = {{"active", "25.0.7.1"}};

    expect(eq(m::parse(d).envs.size(), 2u));   // the record keeps both

    d["workspace"]["mesa"] = {{"active", "25.0.7"}};
    auto eff = m::select_effective(m::parse(d), m::active_versions(d));
    expect(fatal(eq(eff.envs.size(), 1u)));
    expect(eq(eff.envs[0].binding, "mesa@25.0.7"));
}};

// A namespaced install records `<ns>:<version>` as the active key.
UTest SubosSelectEffective__MatchesTheVersionTailOfANamespacedActiveKey{"SubosSelectEffective.MatchesTheVersionTailOfANamespacedActiveKey", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "old"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "new"});
    d["workspace"]["mesa"] = {{"active", "local:25.0.7"}};

    auto eff = m::select_effective(m::parse(d), m::active_versions(d));
    expect(fatal(eq(eff.envs.size(), 1u)));
    expect(eq(eff.envs[0].binding, "mesa@25.0.7"));
}};

// The direction this must fail in. Filtering on a record that turns out to be
// absent would silently delete a package's whole environment -- the same
// failure this file exists to prevent, arrived at from the other side.
UTest SubosSelectEffective__NoActiveRecordKeepsEverything{"SubosSelectEffective.NoActiveRecordKeepsEverything", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "old"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "new"});
    // no workspace entry for mesa at all

    auto eff = m::select_effective(m::parse(d), m::active_versions(d));
    expect(eq(eff.envs.size(), 2u));
}};

UTest SubosDuplicateBindings__OneVersionPerPackageIsNotADuplicate{"SubosDuplicateBindings.OneVersionPerPackageIsNotADuplicate", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7", {"V", "prepend", "a"});
    m::add_env(d, "fontconfig@2.15.0", {"W", "prepend", "b"});

    expect(static_cast<bool>(m::duplicate_bindings(m::parse(d)).empty()));
}};

UTest SubosDuplicateBindings__TwoVersionsOfOnePackageAreFound{"SubosDuplicateBindings.TwoVersionsOfOnePackageAreFound", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "a"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "b"});
    m::add_env(d, "fontconfig@2.15.0", {"W", "prepend", "c"});

    auto dups = m::duplicate_bindings(m::parse(d));
    expect(fatal(eq(dups.size(), 1u)));
    expect(eq(dups[0].name, "mesa"));
    expect(fatal(eq(dups[0].bindings.size(), 2u)));
    expect(eq(dups[0].bindings[0], "mesa@25.0.7"));
    expect(eq(dups[0].bindings[1], "mesa@25.0.7.1"));
}};

// A package whose name is a prefix of another's must not merge with it.
// "mesa" and "mesa-utils" are two packages; a substring match would report a
// duplicate that does not exist, and a repair would unbind a live package.
UTest SubosDuplicateBindings__NamesAreComparedWhole{"SubosDuplicateBindings.NamesAreComparedWhole", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",       {"V", "prepend", "a"});
    m::add_env(d, "mesa-utils@9.0.0",  {"W", "prepend", "b"});

    expect(static_cast<bool>(m::duplicate_bindings(m::parse(d)).empty()));
}};

// What doctor reports is the SUBSET with no active version -- the state where
// every provider contributes and nothing in the home can say which was meant.
// Reporting every duplicate would train users to delete the dormant sections
// that make `xlings use` work.
UTest SubosContestedBindings__ADuplicateWithAnActiveVersionIsNotContested{"SubosContestedBindings.ADuplicateWithAnActiveVersionIsNotContested", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "a"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "b"});
    d["workspace"]["mesa"] = {{"active", "25.0.7.1"}};

    expect(static_cast<bool>(m::contested_bindings(m::parse(d), m::active_versions(d)).empty()));
}};

UTest SubosContestedBindings__ADuplicateWithNoActiveVersionIsContested{"SubosContestedBindings.ADuplicateWithNoActiveVersionIsContested", [] {
    auto d = doc_with(nlohmann::json::object());
    m::add_env(d, "mesa@25.0.7",   {"V", "prepend", "a"});
    m::add_env(d, "mesa@25.0.7.1", {"V", "prepend", "b"});

    auto contested = m::contested_bindings(m::parse(d), m::active_versions(d));
    expect(fatal(eq(contested.size(), 1u)));
    expect(eq(contested[0].name, "mesa"));
}};

// ── privileged declarations (B5) ─────────────────────────────────────
//
// Default-deny by variable NAME. Listing the dangerous variables instead would
// be a hand-written list of what we happened to think of -- the anti-pattern
// R7 names, and the one that already cost five missing entries in
// nvidia-gl-host-link's dependency table.
UTest SubosPrivilegedEnv__TheLoaderVariablesArePrivileged{"SubosPrivilegedEnv.TheLoaderVariablesArePrivileged", [] {
    expect(static_cast<bool>(m::is_privileged_env("LD_LIBRARY_PATH", "${pkgdir}/lib")));
    expect(static_cast<bool>(m::is_privileged_env("LD_PRELOAD", "${pkgdir}/lib/libx.so")));
}};

// These bypass the dynamic loader entirely -- libglvnd and mesa read them
// themselves -- so no RPATH mechanism can reach them and the loader-only guard
// never saw them. Measured: a HOST binary linked against the host's libEGL
// drops from the NVIDIA GPU to llvmpipe under these declarations, loading our
// libm and libstdc++ into a process running on the host's libc.
UTest SubosPrivilegedEnv__VariablesLibrariesReadThemselvesAreAlsoPrivileged{"SubosPrivilegedEnv.VariablesLibrariesReadThemselvesAreAlsoPrivileged", [] {
    expect(static_cast<bool>(m::is_privileged_env("__EGL_VENDOR_LIBRARY_DIRS",
                                     "${pkgdir}/share/glvnd/egl_vendor.d")));
    expect(static_cast<bool>(m::is_privileged_env("LIBGL_DRIVERS_PATH", "${pkgdir}/lib/dri")));
}};

// The point of default-deny: a variable nobody has classified reads as
// privileged. If this test ever needs changing, someone has decided a new
// variable is safe -- which is a decision, and belongs in names_only_data.
UTest SubosPrivilegedEnv__AnUnclassifiedVariableReadsAsPrivileged{"SubosPrivilegedEnv.AnUnclassifiedVariableReadsAsPrivileged", [] {
    expect(static_cast<bool>(m::is_privileged_env("SOME_FUTURE_PLUGIN_PATH",
                                     "${pkgdir}/lib/plugins")));
}};

// AD-3: the line is "causes code to be loaded" vs "causes data to be found",
// not "is it process-global". subos supplying a default that the user can
// override is how Linux works.
UTest SubosPrivilegedEnv__DataVariablesAreNotPrivileged{"SubosPrivilegedEnv.DataVariablesAreNotPrivileged", [] {
    expect(!static_cast<bool>(m::is_privileged_env("XDG_DATA_DIRS", "${pkgdir}/share")));
    expect(!static_cast<bool>(m::is_privileged_env("MANPATH", "${pkgdir}/share/man")));
    expect(!static_cast<bool>(m::is_privileged_env("PKG_CONFIG_PATH", "${pkgdir}/lib/pkgconfig")));
    expect(!static_cast<bool>(m::is_privileged_env("XKB_CONFIG_ROOT", "${subosdir}/share/X11/xkb")));
}};

// The same hazard in its other spelling. The subos sysroot is a VIEW onto our
// payloads, made of symlinks into them, so a directory under it on a loader
// search path delivers our libraries just as surely as the store path does.
// Checking only ${pkgdir} would let one hazard through under two names -- the
// shape this whole review is about.
UTest SubosPrivilegedEnv__TheSubosViewCountsAsOurPayload{"SubosPrivilegedEnv.TheSubosViewCountsAsOurPayload", [] {
    expect(static_cast<bool>(m::is_privileged_env("LD_LIBRARY_PATH", "${subosdir}/lib")));
    expect(static_cast<bool>(m::is_privileged_env("LD_LIBRARY_PATH", "${xlings_home}/lib")));
    expect(static_cast<bool>(m::is_privileged_env("LD_LIBRARY_PATH",
                                     "/home/u/.xlings/data/xpkgs/xim-x-a/1/lib")));
}};

// PATH is a third category: it does not inject code into a running process, it
// decides which executable runs. That is R6/AD-1's business, not this guard's.
UTest SubosPrivilegedEnv__PathIsGovernedElsewhere{"SubosPrivilegedEnv.PathIsGovernedElsewhere", [] {
    expect(!static_cast<bool>(m::is_privileged_env("PATH", "${pkgdir}/bin")));
}};

// A value pointing outside our store cannot put OUR code anywhere. The host's
// own driver directory on LD_LIBRARY_PATH is the case that has to stay
// available: it is the one thing an interposer cannot cover, because the
// driver dlopen's its siblings by bare SONAME at runtime.
UTest SubosPrivilegedEnv__AValueOutsideOurStoreIsNotPrivileged{"SubosPrivilegedEnv.AValueOutsideOurStoreIsNotPrivileged", [] {
    expect(!static_cast<bool>(m::is_privileged_env("LD_LIBRARY_PATH",
                                      "/usr/lib/x86_64-linux-gnu")));
}};

// ── runtime_for: the ONE answer to "what runtime is this subos" ─────────
//
// Six places used to write the `subos_info` block and each decided this for
// itself. Five routed through one helper and the sixth wrote the constant
// directly, which is how a subos whose workspace plainly recorded glibc@2.39
// came to declare glibc@2.44 -- measured on a real home, on the very subos
// that then failed to build anything (openxlings/xlings#547).
//
// The precedence table below IS the contract. Everything that writes the
// block calls this, and the only thing callers may disagree about is whether
// a constant may stand in for an answer: `Intent`.
UTest SubosRuntimeFor__ARecordedBindingWins{"SubosRuntimeFor.ARecordedBindingWins", [] {
    auto doc = nlohmann::json::parse(R"({
        "subos_info": {"runtime": "glibc@2.39"},
        "workspace": {"glibc": {"active": "2.44"}}
    })");
    expect(eq(m::runtime_for({}, doc, m::Intent::Create, "glibc@2.44"), "glibc@2.39"));
}};

UTest SubosRuntimeFor__NoRecordedBindingTakesTheObservedActiveRuntime{"SubosRuntimeFor.NoRecordedBindingTakesTheObservedActiveRuntime", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"glibc": {"active": "2.39", "installed": ["2.39"]}}
    })");
    expect(eq(m::runtime_for({}, doc, m::Intent::Describe), "glibc@2.39"))
        << "a legacy subos running 2.39 must not be re-declared against 2.44";
}};

UTest SubosRuntimeFor__AnInvalidRecordedBindingStillPrefersTheObserved{"SubosRuntimeFor.AnInvalidRecordedBindingStillPrefersTheObserved", [] {
    auto doc = nlohmann::json::parse(R"({
        "subos_info": {"runtime": "glibc"},
        "workspace": {"glibc": {"active": "2.39"}}
    })");
    expect(eq(m::runtime_for({}, doc, m::Intent::Describe), "glibc@2.39"));
}};

UTest SubosRuntimeFor__TheWorkspaceVersionMayCarryItsNamespace{"SubosRuntimeFor.TheWorkspaceVersionMayCarryItsNamespace", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"glibc": {"active": "xim:2.39"}}
    })");
    expect(eq(m::runtime_for({}, doc, m::Intent::Describe), "glibc@2.39"));
}};

UTest SubosRuntimeFor__AnotherPackagesVersionIsNotARuntime{"SubosRuntimeFor.AnotherPackagesVersionIsNotARuntime", [] {
    auto doc = nlohmann::json::parse(R"({"workspace": {"gcc": {"active": "16"}}})");
    expect(eq(m::runtime_for({}, doc, m::Intent::Create, "glibc@2.44"), "glibc@2.44"));
    expect(static_cast<bool>(m::runtime_for({}, doc, m::Intent::Describe).empty()));
}};

UTest SubosRuntimeFor__AnEmptyActiveIsNotAnObservation{"SubosRuntimeFor.AnEmptyActiveIsNotAnObservation", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"glibc": {"active": "", "installed": []}}
    })");
    expect(eq(m::runtime_for({}, doc, m::Intent::Create, "glibc@2.44"), "glibc@2.44"));
    expect(static_cast<bool>(m::runtime_for({}, doc, m::Intent::Describe).empty()));
}};

// A workspace that names a NON-glibc runtime is read too. The old helper
// asked only about the family its fallback happened to name, so this function
// states no opinion about which libc a platform has.
UTest SubosRuntimeFor__ReadsAnyKnownRuntimeFamily{"SubosRuntimeFor.ReadsAnyKnownRuntimeFamily", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"musl": {"active": "1.2.5"}}
    })");
    expect(eq(m::runtime_for({}, doc, m::Intent::Describe), "musl@1.2.5"));
}};

// ── the difference between Create and Describe ──────────────────────────
//
// This is the whole of #547 in two assertions. `xlings install` has no
// `--runtime` flag anywhere in the tree, so a constant written on its behalf
// records "the user took the default" about a question nobody was asked.
UTest SubosRuntimeFor__DescribeNeverInventsARuntime{"SubosRuntimeFor.DescribeNeverInventsARuntime", [] {
    nlohmann::json empty = nlohmann::json::parse(R"({"workspace": {}})");
    expect(static_cast<bool>(m::runtime_for({}, empty, m::Intent::Describe).empty()))
        << "Describe must produce EMPTY, not the current default -- a "
           "constant here is indistinguishable from a real declaration";
}};

UTest SubosRuntimeFor__CreateStillTakesTheDefault{"SubosRuntimeFor.CreateStillTakesTheDefault", [] {
    nlohmann::json empty = nlohmann::json::parse(R"({"workspace": {}})");
    expect(eq(m::runtime_for({}, empty, m::Intent::Create), m::DEFAULT_RUNTIME_FALLBACK));
}};

UTest SubosRuntimeFor__DescribeIgnoresARequestedRuntime{"SubosRuntimeFor.DescribeIgnoresARequestedRuntime", [] {
    nlohmann::json empty = nlohmann::json::parse(R"({"workspace": {}})");
    expect(static_cast<bool>(m::runtime_for({}, empty, m::Intent::Describe, "glibc@9.9")
                    .empty()))
        << "there is no way to request a runtime on a Describe path, so "
           "honouring one would be honouring something nobody typed";
}};

// The family is read out of the fallback, so this function states nothing
// about which runtime family a platform uses.
UTest SubosObservedRuntime__TheFamilyComesFromTheCaller{"SubosObservedRuntime.TheFamilyComesFromTheCaller", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"glibc": {"active": "2.39"}, "msvcrt": {"active": "14"}}
    })");
    expect(eq(m::observed_runtime(doc, "msvcrt"), "msvcrt@14"));
    expect(eq(m::observed_runtime(doc, "glibc"), "glibc@2.39"));
    expect(eq(m::observed_runtime(doc, ""), ""));
}};

// A rebuilt block must still validate, or doctor reports the manifest as
// broken forever -- and then `--fix` rewrites it, forever, never converging.
UTest SubosRuntimeFor__TheRebuiltBlockValidates{"SubosRuntimeFor.TheRebuiltBlockValidates", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"glibc": {"active": "2.39"}}
    })");
    doc["subos_info"] = m::make_block({
        .runtime   = m::runtime_for({}, doc, m::Intent::Describe),
        .by        = "xlings test",
        .hostGlibc = "2.39",
        .intent    = m::Intent::Describe,
    });
    expect(static_cast<bool>(m::validate_block(doc).empty()));
    expect(eq(m::parse(doc).runtime, "glibc@2.39"));
}};

// ── "unknown" has to be expressible, or a guess gets written instead ────
//
// This is the invariant that CAUSED #547. I6 used to require a well-formed
// binding, so a describe with no evidence had two options: invent one, or
// emit a block `--fix` would rewrite on every future run. It invented one.
UTest SubosManifestBlock__AnUnknownRuntimeIsOmittedAndStillValidates{"SubosManifestBlock.AnUnknownRuntimeIsOmittedAndStillValidates", [] {
    nlohmann::json doc = nlohmann::json::parse(R"({"workspace": {}})");
    doc["subos_info"] = m::make_block({
        .runtime = m::runtime_for({}, doc, m::Intent::Describe),   // empty
        .by      = "xlings test",
        .intent  = m::Intent::Describe,
    });

    expect(!static_cast<bool>(doc["subos_info"].contains("runtime")))
        << "empty must be an ABSENT key, not an empty string -- every reader "
           "already treats absent as unknown and would need a second spelling";
    expect(static_cast<bool>(m::validate_block(doc).empty()))
        << "an honest unknown is not a malformed manifest";
    expect(static_cast<bool>(m::parse(doc).runtime.empty()));
}};

// The two states a reader must be able to tell apart, which is the whole
// point of writing a block at all when we cannot name the runtime.
UTest SubosManifestBlock__OldFormatAndKnownUnknownAreDistinguishable{"SubosManifestBlock.OldFormatAndKnownUnknownAreDistinguishable", [] {
    nlohmann::json legacy = nlohmann::json::parse(R"({"workspace": {}})");
    nlohmann::json known  = nlohmann::json::parse(R"({"workspace": {}})");
    known["subos_info"] = m::make_block({
        .by = "xlings test", .intent = m::Intent::Describe,
    });

    // legacy: no block at all -> written before subos_info existed
    expect(eq(m::parse(legacy).schema_version, 0));
    // known-unknown: block present, schema set, runtime absent
    expect(eq(m::parse(known).schema_version, m::SCHEMA_VERSION));
    expect(static_cast<bool>(m::parse(known).runtime.empty()));
}};

// A malformed runtime is still a defect. Relaxing "absent is legal" must not
// relax "present means well formed".
UTest SubosManifestBlock__APresentButMalformedRuntimeIsStillReported{"SubosManifestBlock.APresentButMalformedRuntimeIsStillReported", [] {
    nlohmann::json doc = nlohmann::json::parse(R"({
        "workspace": {},
        "subos_info": {
            "schema_version": 1, "runtime": "glibc", "envs": {},
            "created_at": "t", "created_by": "x"
        }
    })");
    const auto findings = m::validate_block(doc);
    expect(fatal(!static_cast<bool>(findings.empty())));
    expect(eq(findings.front().kind, m::Defect::RuntimeMalformed));
}};

// ── provenance: created, or merely described ────────────────────────────
//
// Measured on a real home: `default` and `gfxbuild` carried a byte-identical
// `created_at`, because both were DESCRIBED in the same run by the release
// that introduced the block -- not created in the same second. `default` is
// that home's original subos and predates the timestamp by months.
UTest SubosManifestBlock__DescribeDoesNotClaimACreationDate{"SubosManifestBlock.DescribeDoesNotClaimACreationDate", [] {
    nlohmann::json doc = nlohmann::json::parse(R"({"workspace": {}})");
    doc["subos_info"] = m::make_block({
        .runtime = "glibc@2.39", .by = "xlings test",
        .intent  = m::Intent::Describe,
    });

    expect(!static_cast<bool>(doc["subos_info"].contains("created_at")));
    expect(!static_cast<bool>(doc["subos_info"].contains("created_by")));
    expect(!static_cast<bool>(m::parse(doc).described_at.empty()));
    expect(eq(m::parse(doc).described_by, "xlings test"));
    expect(static_cast<bool>(m::validate_block(doc).empty()))
        << "described_* must satisfy I8 -- requiring created_* is what forced "
           "every backfill to fabricate one";
}};

UTest SubosManifestBlock__CreateStillRecordsCreation{"SubosManifestBlock.CreateStillRecordsCreation", [] {
    nlohmann::json doc = nlohmann::json::parse(R"({"workspace": {}})");
    doc["subos_info"] = m::make_block({
        .runtime = "glibc@2.39", .by = "xlings test",
        .intent  = m::Intent::Create,
    });
    expect(!static_cast<bool>(doc["subos_info"].contains("described_at")));
    expect(!static_cast<bool>(m::parse(doc).created_at.empty()));
}};

UTest SubosManifestBlock__NoProvenanceAtAllIsStillADefect{"SubosManifestBlock.NoProvenanceAtAllIsStillADefect", [] {
    nlohmann::json doc = nlohmann::json::parse(R"({
        "workspace": {},
        "subos_info": {"schema_version": 1, "runtime": "glibc@2.39", "envs": {}}
    })");
    const auto findings = m::validate_block(doc);
    expect(fatal(eq(findings.size(), 1u)));
    expect(eq(findings.front().kind, m::Defect::ProvenanceMissing));
}};

// ── sysroot_runtime: the one source that is an OBSERVATION ──────────────
//
// Every other answer to "which libc is this" is something a previous run
// wrote down, so two records can be wrong in the same direction and agree --
// which is exactly what happened. Measured on a real home: two subos declared
// glibc@2.44 while `lib/libc.so.6` pointed into the 2.39 payload, their
// workspace named no runtime at all, and every check passed.
//
// These build a real tree, because the thing under test is a symlink.

namespace {

struct SysrootFixture {
    fs::path root;

    explicit SysrootFixture(std::string_view tag) {
        root = fs::temp_directory_path() /
               ("xlings-sysroot-" + std::string(tag));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "home" / "data" / "xpkgs", ec);
        fs::create_directories(subos() / "lib", ec);
    }
    ~SysrootFixture() { std::error_code ec; fs::remove_all(root, ec); }

    SysrootFixture(const SysrootFixture&) = delete;
    SysrootFixture& operator=(const SysrootFixture&) = delete;

    fs::path subos() const { return root / "home" / "subos" / "default"; }
    fs::path store() const { return root / "home" / "data" / "xpkgs"; }

    // Link <subos>/lib/<name> at <store>/<pkg>/<version>/lib64/<name>.
    // `materialize=false` leaves the link DANGLING on purpose: a payload that
    // has since been collected still tells us what this subos was wired to.
    void link(std::string_view name, std::string_view pkg,
              std::string_view version, bool materialize = true) {
        std::error_code ec;
        auto target = store() / std::string(pkg) / std::string(version) / "lib64"
                    / std::string(name);
        if (materialize) {
            fs::create_directories(target.parent_path(), ec);
            std::ofstream(target) << "x";
        }
        fs::create_symlink(target, subos() / "lib" / std::string(name), ec);
    }
};

}  // namespace

UTest SubosSysrootRuntime__ReadsTheFamilyFromTheStorePathNotTheFileName{"SubosSysrootRuntime.ReadsTheFamilyFromTheStorePathNotTheFileName", [] {
    SysrootFixture fx{"basic"};
    fx.link("libc.so.6", "xim-x-glibc", "2.39");
    expect(eq(m::sysroot_runtime(fx.subos()), "glibc@2.39"));
}};

// A collected payload leaves a dangling link, and a dangling link is still
// evidence. Asking "does it exist" would read it as no evidence at all --
// the same mistake the SysrootDangling finding exists to name.
UTest SubosSysrootRuntime__ADanglingLinkIsStillAnObservation{"SubosSysrootRuntime.ADanglingLinkIsStillAnObservation", [] {
    SysrootFixture fx{"dangling"};
    fx.link("libc.so.6", "xim-x-glibc", "2.39", /*materialize=*/false);
    expect(eq(m::sysroot_runtime(fx.subos()), "glibc@2.39"));
}};

UTest SubosSysrootRuntime__MuslIsReadTheSameWay{"SubosSysrootRuntime.MuslIsReadTheSameWay", [] {
    SysrootFixture fx{"musl"};
    fx.link("ld-musl-x86_64.so.1", "xim-x-musl", "1.2.5");
    expect(eq(m::sysroot_runtime(fx.subos()), "musl@1.2.5"));
}};

UTest SubosSysrootRuntime__NoLinkIsNoAnswer{"SubosSysrootRuntime.NoLinkIsNoAnswer", [] {
    SysrootFixture fx{"none"};
    expect(static_cast<bool>(m::sysroot_runtime(fx.subos()).empty()));
}};

// A link that leaves the store answers nothing. Reporting the last two path
// components regardless would manufacture a binding out of any symlink.
UTest SubosSysrootRuntime__ALinkOutsideAnyStoreIsNotAnObservation{"SubosSysrootRuntime.ALinkOutsideAnyStoreIsNotAnObservation", [] {
    SysrootFixture fx{"host"};
    std::error_code ec;
    fs::create_symlink("/usr/lib/x86_64-linux-gnu/libc.so.6",
                       fx.subos() / "lib" / "libc.so.6", ec);
    expect(static_cast<bool>(m::sysroot_runtime(fx.subos()).empty()));
}};

// The whole point of the source: no record anywhere, and still a true answer.
UTest SubosRuntimeFor__FallsBackToTheSysrootWhenNothingRecordsARuntime{"SubosRuntimeFor.FallsBackToTheSysrootWhenNothingRecordsARuntime", [] {
    SysrootFixture fx{"describe"};
    fx.link("libc.so.6", "xim-x-glibc", "2.39");
    auto doc = nlohmann::json::parse(R"({"workspace": {}})");
    expect(eq(m::runtime_for(fx.subos(), doc, m::Intent::Describe), "glibc@2.39"))
        << "the workspace records nothing, but the loader will open 2.39";
}};

// Precedence: the record still wins. Disagreement is a DOCTOR finding, not a
// silent choice made here -- which of the two is the accident is not
// decidable from inside this function.
UTest SubosRuntimeFor__TheWorkspaceRecordOutranksTheSysroot{"SubosRuntimeFor.TheWorkspaceRecordOutranksTheSysroot", [] {
    SysrootFixture fx{"precedence"};
    fx.link("libc.so.6", "xim-x-glibc", "2.39");
    auto doc = nlohmann::json::parse(R"({
        "workspace": {"glibc": {"active": "2.44"}}
    })");
    expect(eq(m::runtime_for(fx.subos(), doc, m::Intent::Describe), "glibc@2.44"));
}};

// ── describe_block: a rebuild must not delete a fact either ─────────────
//
// Deleting a real record and inventing a fake one are the same error seen
// from two sides. A rebuild is triggered by the block being INVALID, which
// can be true for reasons that have nothing to do with provenance -- a
// corrupted `envs` -- and a subos that really was created by `subos new` has
// a real creation date sitting in the block being replaced.
UTest SubosDescribeBlock__CarriesAGenuineCreationRecordAcross{"SubosDescribeBlock.CarriesAGenuineCreationRecordAcross", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {},
        "subos_info": {
            "schema_version": 1, "runtime": "glibc@2.39", "envs": 42,
            "created_at": "2026-01-02T03:04:05Z", "created_by": "xlings 1.0"
        }
    })");
    expect(fatal(!static_cast<bool>(m::validate_block(doc).empty()))) << "envs is invalid on purpose";

    auto block = m::describe_block({}, doc, "xlings test");
    expect(eq(block.value("created_at", ""), "2026-01-02T03:04:05Z"));
    expect(eq(block.value("created_by", ""), "xlings 1.0"));
    expect(!static_cast<bool>(block.value("described_at", "").empty()))
        << "and it still records that THIS run described it";
    expect(eq(block.value("runtime", ""), "glibc@2.39"))
        << "the declaration survives the rebuild too";
}};

// Half a pair is not a record. Carrying a `created_by` with no date would say
// less than nothing, and it would satisfy neither I8 nor a reader.
UTest SubosDescribeBlock__DoesNotCarryHalfACreationRecord{"SubosDescribeBlock.DoesNotCarryHalfACreationRecord", [] {
    auto doc = nlohmann::json::parse(R"({
        "workspace": {},
        "subos_info": {"schema_version": 1, "created_by": "xlings 1.0"}
    })");
    auto block = m::describe_block({}, doc, "xlings test");
    expect(!static_cast<bool>(block.contains("created_at")));
    expect(!static_cast<bool>(block.contains("created_by")));
    expect(!static_cast<bool>(block.value("described_at", "").empty()));
}};

// Nothing to carry: the ordinary backfill of a subos that predates the block.
UTest SubosDescribeBlock__ABlocklessSubosGetsDescribedProvenanceOnly{"SubosDescribeBlock.ABlocklessSubosGetsDescribedProvenanceOnly", [] {
    auto doc = nlohmann::json::parse(R"({"workspace": {}})");
    auto block = m::describe_block({}, doc, "xlings test");
    expect(!static_cast<bool>(block.contains("created_at")));
    expect(!static_cast<bool>(block.contains("runtime"))) << "no evidence -> no claim";
    expect(eq(block.value("described_by", ""), "xlings test"));

    nlohmann::json out = doc;
    out["subos_info"] = block;
    expect(static_cast<bool>(m::validate_block(out).empty()));
}};

// Which link answered. A finding that says "lib/libc.so.6 points into X"
// while it actually read `lib64/ld-musl-x86_64.so.1` names a file it never
// opened -- and the probe list spans four directories and seven names, so the
// caller cannot infer it.
UTest SubosSysrootRuntime__ReportsWhichLinkAnsweredWhenAsked{"SubosSysrootRuntime.ReportsWhichLinkAnsweredWhenAsked", [] {
    SysrootFixture fx{"fromlink"};
    fx.link("libc.so.6", "xim-x-glibc", "2.39");

    fs::path via;
    expect(eq(m::sysroot_runtime(fx.subos(), &via), "glibc@2.39"));
    expect(eq(via, fx.subos() / "lib" / "libc.so.6"));
}};

UTest SubosSysrootRuntime__TheReportedLinkIsTheMuslOneForAMuslSubos{"SubosSysrootRuntime.TheReportedLinkIsTheMuslOneForAMuslSubos", [] {
    SysrootFixture fx{"fromlink-musl"};
    fx.link("ld-musl-x86_64.so.1", "xim-x-musl", "1.2.5");

    fs::path via;
    expect(eq(m::sysroot_runtime(fx.subos(), &via), "musl@1.2.5"));
    expect(eq(via.filename(), "ld-musl-x86_64.so.1"))
        << "reported '" << via.filename().string()
        << "' -- naming libc.so.6 here would be a file that does not exist";
}};

UTest SubosSysrootRuntime__NoAnswerLeavesTheLinkUntouched{"SubosSysrootRuntime.NoAnswerLeavesTheLinkUntouched", [] {
    SysrootFixture fx{"fromlink-none"};
    fs::path via = "sentinel";
    expect(static_cast<bool>(m::sysroot_runtime(fx.subos(), &via).empty()));
    expect(eq(via, "sentinel")) << "no observation must not overwrite the out-param";
}};

// ── a live mount under a subos stops its deletion ──────────────────────
// Deleting through a bind mount erases the MOUNTED filesystem. The parser is
// tested here because CI runners rarely allow an unprivileged mount namespace
// (the e2e case is reported as SKIP there, not as a pass).
UTest SubosUserData__MountUnderFindsMountsAtAndBelowTheDirectory{"SubosUserData.MountUnderFindsMountsAtAndBelowTheDirectory", [] {
    namespace ud = xlings::subos::userdata;
    const std::string info =
        "22 1 8:1 / / rw - ext4 /dev/sda1 rw\n"
        "30 22 0:5 /x /home/h/.xlings/subos/s1/home/mnt rw - none none rw\n"
        "31 22 0:6 / /home/h/.xlings/subos/s1\\040b rw - tmpfs tmpfs rw\n";
    auto hit = ud::mount_under_in(info, "/home/h/.xlings/subos/s1");
    expect(fatal(static_cast<bool>(hit.has_value())));
    expect(eq(*hit, std::filesystem::path("/home/h/.xlings/subos/s1/home/mnt")));

    // `s1 b` (escaped space) is a sibling, not something under `s1`.
    expect(!static_cast<bool>(ud::mount_under_in(
        "31 22 0:6 / /home/h/.xlings/subos/s1\\040b rw - tmpfs tmpfs rw\n",
        "/home/h/.xlings/subos/s1").has_value()));
    // ...and it decodes to the directory it names.
    expect(static_cast<bool>(ud::mount_under_in(
        "31 22 0:6 / /home/h/.xlings/subos/s1\\040b rw - tmpfs tmpfs rw\n",
        "/home/h/.xlings/subos/s1 b").has_value()));
    // A prefix that is not a path component boundary is not "under".
    expect(!static_cast<bool>(ud::mount_under_in(
        "30 22 0:5 / /home/h/.xlings/subos/s10 rw - none none rw\n",
        "/home/h/.xlings/subos/s1").has_value()));
}};

