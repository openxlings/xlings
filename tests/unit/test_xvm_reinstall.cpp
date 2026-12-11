// A reinstall of the same release registers what its config() registers now
// (#754): the members it leaves out are withdrawn before its batch, and only
// for the groups it registers again. xvm::members_left_out answers which.
import xlings.test.support;
import std;
import xlings.core.xvm.types;
import xlings.core.xvm.registration;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace xvm = xlings::xvm;

UTest XvmReinstall__AMemberTheReleaseNoLongerRegistersIsLeftOutAndNothingElse{"XvmReinstall.AMemberTheReleaseNoLongerRegistersIsLeftOutAndNothingElse", tag{"area:xvm"}, clause{"REINSTALL-WITHDRAWS-DROPPED"}, [] {
    // The VersionDB is made here, in the test's body: see the note at the top
    // of test_xvm_bindings.cpp about GCC and a first instantiation of it.
    xvm::VersionDB db;
    const xvm::BindingGroupRef mcpp{.provider = "xim:mcpp", .providerVersion = "1.0.0", .group = "mcpp",
                                    .rootTarget = "mcpp", .rootVersion = "1.0.0"};
    const xvm::BindingGroupRef other{.provider = "xim:mcpp", .providerVersion = "2.0.0", .group = "mcpp",
                                     .rootTarget = "mcpp", .rootVersion = "2.0.0"};
    for (const auto& [target, version, group] :
         std::vector<std::tuple<std::string, std::string, xvm::BindingGroupRef>>{
             {"mcpp", "1.0.0", mcpp}, {"mcpp-completion-bash", "1.0.0", mcpp},
             {"mcpp", "2.0.0", other}, {"mcpp-completion-bash", "2.0.0", other}}) {
        auto& data = db[target].versions[version];
        data.path = "/pkg/" + version;
        data.kind = target == "mcpp" ? "program" : "files";
        data.bindingGroup = group;
    }
    // A member another home lends this one (`install` from the system layer).
    auto& borrowed = db["mcpp-lent"].versions["1.0.0"];
    borrowed.kind = "program";
    borrowed.bindingGroup = mcpp;
    borrowed.sourceHome = "/xlings";

    xvm::RegistrationBatch batch{.provider = "xim:mcpp", .providerVersion = "1.0.0",
                                 .nodes = {{.target = "mcpp", .version = "1.0.0", .kind = "program"}}};
    // Revision N+1 registers mcpp alone: its completion leaves; version 2's
    // release and the lent member are not this batch's.
    const auto left = xvm::members_left_out(db, batch);
    expect(fatal(eq(left.size(), 1u)));
    expect(eq(left.front(), (std::pair<std::string, std::string>{"mcpp-completion-bash", "1.0.0"})));

    // Every member named: nothing left out.
    batch.nodes.push_back({.target = "mcpp-completion-bash", .version = "1.0.0", .kind = "files"});
    expect(static_cast<bool>(xvm::members_left_out(db, batch).empty()));

    // Another release's batch takes nothing of this one's: its guard is
    // apply_registration_batch's (OwnershipConflict, IncompleteOwnedGroup).
    batch.providerVersion = "3.0.0";
    batch.nodes = {{.target = "mcpp", .version = "1.0.0", .kind = "program"}};
    expect(static_cast<bool>(xvm::members_left_out(db, batch).empty()));
}};

UTest XvmReinstall__AGroupWhoseRootTheBatchNamesIsRegisteredAgainEvenWithoutItsRootRecord{"XvmReinstall.AGroupWhoseRootTheBatchNamesIsRegisteredAgainEvenWithoutItsRootRecord", tag{"area:xvm"}, clause{"REINSTALL-WITHDRAWS-DROPPED"}, [] {
    xvm::VersionDB db;
    const xvm::BindingGroupRef shared{.provider = "repo:provider", .providerVersion = "1.0.0", .group = "shared",
                                      .rootTarget = "root", .rootVersion = "repo:root"};
    auto& old = db["old-member"].versions["repo:old-member"];
    old.kind = "program";
    old.bindingGroup = shared;
    // A group nothing in the batch touches stays as it is.
    auto& elsewhere = db["elsewhere"].versions["repo:elsewhere"];
    elsewhere.kind = "program";
    elsewhere.bindingGroup = xvm::BindingGroupRef{.provider = "repo:provider", .providerVersion = "1.0.0",
                                                  .group = "elsewhere", .rootTarget = "elsewhere",
                                                  .rootVersion = "repo:elsewhere"};
    const xvm::RegistrationBatch batch{.provider = "repo:provider", .providerVersion = "1.0.0",
                                       .nodes = {{.target = "root", .version = "repo:root", .kind = "group"}}};
    const auto left = xvm::members_left_out(db, batch);
    expect(fatal(eq(left.size(), 1u)));
    expect(eq(left.front().first, "old-member"));
}};
