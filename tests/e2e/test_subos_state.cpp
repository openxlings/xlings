import luban.testkit;
import std;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer;
import luban.subos.rootfs;
import luban.subos.home_view;
import nlohmann.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

E2E SubosStateE2E__PrivateCopyAndRemovalCheckTheProducerRoleBeforeTouchingUserData{"SubosStateE2E.PrivateCopyAndRemovalCheckTheProducerRoleBeforeTouchingUserData", tag{"area:subos"}, clause{"DOM-LAYOUTS"}, clause{"ROOT-ROLE-TABLE"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "Linux root instances").str());
    auto home = tk::Home::isolated("domain-adapter-state");
    auto domain = xlings::home::prefix_domain::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(domain))) << domain.error();
    expect(fatal(static_cast<bool>(xlings::home::prefix_domain::prepare_private(*domain))));
    const luban::subos::HomeView producer{domain->physicalHome};
    const auto instance = producer.instance("box");
    tk::write_file(instance / ".xlings.json", R"({"workspace":{}})");
    tk::write_file(producer.instance_file("box"), R"({"kind":"rootfs"})");
    fs::create_directories(instance / std::string(luban::subos::rootfs::kTree) / "tmp");
    expect(fatal(static_cast<bool>(luban::subos::rootfs::commit(instance, {}, "domain adapter fixture"))));
    expect(fatal(static_cast<bool>(xlings::home::domain_producer::publish_scope(*domain, "box"))));
    const auto source = home.root() / "source.txt";
    tk::write_file(source, "user content");
    const auto copied = home.xlings({"subos", "cp", source.string(), "box:/tmp/copied.txt"});
    expect(fatal(eq(copied.exit_code, 0))) << copied.transcript();
    const auto target = instance / std::string(luban::subos::rootfs::kTree) / "tmp/copied.txt";
    expect(eq(tk::read_file(target), "user content"));
    auto unconfirmed = home.xlings({"subos", "remove", "box"});
    expect(eq(unconfirmed.exit_code, 2)) << unconfirmed.transcript();
    expect(eq(tk::read_file(target), "user content"));
    // `luban boot` writes the owner home's record, the one a machine boots from.
    tk::write_file(home.dir() / "boot.json", R"({"default":"box"})");
    auto ownerEntry = home.xlings({"interface", "remove_subos", "--args", R"({"name":"box","yes":true})"});
    expect(ne(ownerEntry.exit_code, 0)) << ownerEntry.transcript();
    expect(ne(ownerEntry.transcript().find("boot entry"), std::string::npos)) << ownerEntry.transcript();
    expect(eq(tk::read_file(target), "user content"));
    fs::remove(home.dir() / "boot.json");
    tk::write_file(domain->physicalHome / "boot.json", R"({"default":"box"})");
    auto protectedRemoval = home.xlings({"interface", "remove_subos", "--args", R"({"name":"box","yes":true})"});
    expect(ne(protectedRemoval.exit_code, 0)) << protectedRemoval.transcript();
    expect(ne(protectedRemoval.transcript().find("boot entry"), std::string::npos)) << protectedRemoval.transcript();
    expect(eq(tk::read_file(target), "user content"));
    tk::write_file(domain->physicalHome / "boot.json", "{broken");
    const auto corruptRole = home.xlings({"subos", "cp", source.string(), "box:/tmp/blocked.txt"});
    expect(ne(corruptRole.exit_code, 0)) << corruptRole.transcript();
    expect(!static_cast<bool>(fs::exists(target.parent_path() / "blocked.txt")));
    fs::remove(domain->physicalHome / "boot.json");
    const auto foreign = home.dir() / "subos/box/user-owned";
    tk::write_file(foreign, "foreign control data");
    const auto unknownControl = home.xlings({"subos", "remove", "box", "-y"});
    expect(ne(unknownControl.exit_code, 0)) << unknownControl.transcript();
    expect(ne(unknownControl.transcript().find("unowned data"), std::string::npos)) << unknownControl.transcript();
    expect(eq(tk::read_file(foreign), "foreign control data"));
    expect(eq(tk::read_file(target), "user content"));
}};

E2E SubosStateE2E__InvalidInstanceMetadataBlocksStatusCopyConfigAndPackWithoutMutation{"SubosStateE2E.InvalidInstanceMetadataBlocksStatusCopyConfigAndPackWithoutMutation", tag{"area:subos"}, clause{"STATE-STRICT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("instance-state");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto file = home.dir() / "config/subos/box/instance.json";
    const auto source = home.root() / "source.txt";
    tk::write_file(source, "copy content");
    for (auto bad : {"{broken", R"({"kind":"unknown"})", R"({"kind":false})"}) {
        tk::write_file(file, bad);
        for (const auto& args : std::vector<std::vector<std::string>>{
                 {"subos", "status", "box", "--json"},
                 {"subos", "cp", source.string(), "box:/tmp/copied.txt"},
                 {"subos", "config", "box", "--sandbox=dev"},
                 {"subos", "pack", "box", "--as", "demo:bundle@1", "--out", (home.root() / "out").string()}}) {
            const auto result = home.xlings(args);
            expect(ne(result.exit_code, 0)) << result.transcript();
            expect(ne(result.transcript().find("instance.json"), std::string::npos)) << result.transcript();
            expect(eq(tk::read_file(file), bad));
        }
        expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box/tmp/copied.txt")));
        expect(!static_cast<bool>(fs::exists(home.dir() / "config/subos/box/policy.json")));
    }
}};

E2E SubosStateE2E__CorruptBootStateBlocksWhatItProtects{"SubosStateE2E.CorruptBootStateBlocksWhatItProtects", tag{"area:subos"}, clause{"STATE-STRICT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("boot-state");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    const auto boot = home.dir() / "boot.json";
    tk::write_file(boot, "{broken");
    const auto source = home.root() / "source.txt";
    tk::write_file(source, "copy content");
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"subos", "status", "box", "--json"},
             {"subos", "cp", source.string(), "box:/tmp/copied.txt"},
             {"subos", "config", "box", "--sandbox=dev"},
             {"subos", "remove", "box", "-y"},
             {"interface", "remove_subos", "--args", R"({"name":"box","yes":true})"}}) {
        const auto result = home.xlings(args);
        expect(ne(result.exit_code, 0)) << result.transcript();
        expect(ne(result.transcript().find("boot.json"), std::string::npos)) << result.transcript();
        expect(eq(tk::read_file(boot), "{broken"));
    }
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/box/tmp/copied.txt")));
    expect(!static_cast<bool>(fs::exists(home.dir() / "config/subos/box/policy.json")));
    expect(static_cast<bool>(fs::is_directory(home.dir() / "subos/box")));
}};

E2E SubosStateE2E__LegacyInstancesRemainViewsAndDanglingMetadataIsAnError{"SubosStateE2E.LegacyInstancesRemainViewsAndDanglingMetadataIsAnError", tag{"area:subos"}, clause{"STATE-STRICT"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("legacy-state");
    expect(fatal(eq(home.xlings({"subos", "new", "box"}).exit_code, 0)));
    auto status = home.xlings({"subos", "status", "box", "--json"});
    expect(fatal(eq(status.exit_code, 0))) << status.transcript();
    expect(ne(status.out.find("view"), std::string::npos)) << status.out;
    if constexpr (tk::is_posix) {
        const auto file = home.dir() / "config/subos/box/instance.json";
        fs::create_directories(file.parent_path());
        fs::create_symlink("missing-instance", file);
        status = home.xlings({"subos", "status", "box", "--json"});
        expect(ne(status.exit_code, 0)) << status.transcript();
        expect(ne(status.transcript().find("instance.json"), std::string::npos));
        expect(eq(fs::read_symlink(file), fs::path("missing-instance")));
    }
}};
