import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.subos.policy;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

Suite PolicyCompatibility__NewPoliciesDeclareTheirMinimumClient{"PolicyCompatibility.NewPoliciesDeclareTheirMinimumClient", tag{"area:subos"}, clause{"POLICY-MIN-CLIENT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("policy-client-new");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto set = home.xlings({"subos", "config", "box", "--sandbox", "dev"});
    expect(fatal(eq(set.exit_code, 0))) << set.transcript();
    auto doc = nlohmann::json::parse(tk::read_file(home.dir() / "config" / "subos" / "box" / "policy.json"));
    expect(fatal(static_cast<bool>(doc["min_client"].is_string())));
    expect(eq(doc["min_client"].get<std::string>(), xlings::subos::policy::kPolicyMinClient));
    auto show = home.xlings({"subos", "config", "box", "--json"});
    expect(fatal(eq(show.exit_code, 0))) << show.transcript();
    expect(eq(nlohmann::json::parse(show.out)["min_client"], doc["min_client"]));
}};

Suite PolicyCompatibility__OldPolicyFilesRemainReadable{"PolicyCompatibility.OldPolicyFilesRemainReadable", tag{"area:subos"}, clause{"POLICY-MIN-CLIENT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("policy-client-old");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    tk::write_file(home.dir() / "config" / "subos" / "box" / "policy.json", R"({"extends":"dev"})");
    auto show = home.xlings({"subos", "config", "box", "--json"});
    expect(fatal(eq(show.exit_code, 0))) << show.transcript();
    expect(eq(nlohmann::json::parse(show.out)["source"], "file"));
}};

Suite PolicyCompatibility__ANewerPolicyRefusesEntryAndDoctorExplainsTheUpgrade{"PolicyCompatibility.ANewerPolicyRefusesEntryAndDoctorExplainsTheUpgrade", tag{"area:subos"}, clause{"POLICY-MIN-CLIENT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("policy-client-future");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto policy = home.dir() / "config" / "subos" / "box" / "policy.json";
    const std::string original = R"({"extends":"dev","min_client":"9999.1.1.1"})";
    tk::write_file(policy, original);
    auto exec = home.xlings({"subos", "exec", "box", "--", "xlings", "--version"});
    expect(eq(exec.exit_code, 125)) << exec.transcript();
    expect(ne(exec.transcript().find("E_POLICY_CLIENT"), std::string::npos));
    expect(static_cast<bool>(exec.out.empty())) << exec.transcript();
    auto status = home.xlings({"subos", "status", "box", "--json"});
    auto snapshot = nlohmann::json::parse(status.out, nullptr, false);
    expect(fatal(!static_cast<bool>(snapshot.is_discarded()))) << status.transcript();
    expect(eq(snapshot["effective"]["enters"], false));
    const auto entry = home.dir() / "bin" / (tk::is_windows ? "xlings.exe" : "xlings");
    fs::create_directories(entry.parent_path());
    std::error_code ec;
    fs::remove(entry, ec);
    ec.clear();
    fs::copy_file(tk::xlings_binary(), entry, fs::copy_options::none, ec);
    expect(fatal(!static_cast<bool>(ec))) << ec.message();
    auto doctor = home.xlings({"self", "doctor"});
    expect(ne(doctor.exit_code, 0)) << doctor.transcript();
    expect(ne(doctor.transcript().find("policy client"), std::string::npos));
    expect(ne(doctor.transcript().find("9999.1.1.1"), std::string::npos));
    expect(ne(doctor.transcript().find("self update"), std::string::npos));
    expect(eq(tk::read_file(policy), original));
}};

Suite PolicyCompatibility__DanglingPolicyDoesNotFallBackToAnUnsandboxedCommand{"PolicyCompatibility.DanglingPolicyDoesNotFallBackToAnUnsandboxedCommand", tag{"area:subos"}, clause{"POL-UNKNOWN-REFUSED"}, except{mcpplibs::mtest::platform::windows}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("policy-dangling");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto policy = home.dir() / "config" / "subos" / "box" / "policy.json";
    fs::create_directories(policy.parent_path());
    fs::create_symlink("missing-policy-target", policy);
    const auto exec = home.xlings({"subos", "exec", "box", "--", "/bin/sh", "-c", "echo POLICY_BYPASS_RAN"});
    expect(eq(exec.exit_code, 125)) << exec.transcript();
    expect(ne(exec.transcript().find("policy.json"), std::string::npos));
    expect(eq(exec.out.find("POLICY_BYPASS_RAN"), std::string::npos));
    auto edit = home.xlings({"subos", "config", "box", "--sandbox=dev"});
    expect(ne(edit.exit_code, 0)) << edit.transcript();
    expect(eq(fs::read_symlink(policy), "missing-policy-target"));
}};

Suite PolicyCompatibility__APolicyEditLeavesUnrelatedTemporaryFilesAndRejectsMalformedPolicies{"PolicyCompatibility.APolicyEditLeavesUnrelatedTemporaryFilesAndRejectsMalformedPolicies", tag{"area:subos"}, clause{"POL-UNKNOWN-REFUSED"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("policy-write-safety");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto policy = home.dir() / "config" / "subos" / "box" / "policy.json";
    const auto user_file = fs::path(policy.string() + ".tmp");
    tk::write_file(user_file, "user file; never truncate");
    auto edit = home.xlings({"subos", "config", "box", "--sandbox=dev"});
    expect(fatal(eq(edit.exit_code, 0))) << edit.transcript();
    expect(eq(tk::read_file(user_file), "user file; never truncate"));
    tk::write_file(policy, "{malformed policy");
    edit = home.xlings({"subos", "config", "box", "--sandbox=locked"});
    expect(ne(edit.exit_code, 0)) << edit.transcript();
    expect(eq(tk::read_file(policy), "{malformed policy"));
    expect(eq(tk::read_file(user_file), "user file; never truncate"));
}};
