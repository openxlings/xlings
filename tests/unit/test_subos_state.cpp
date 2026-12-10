import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.core.subos.root;
import xlings.subos.boot;
import luban.stage0;
import xlings.subos.home_view;
import xlings.subos.rootfs;
import xlings.subos.roles;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace sr = xlings::subos_root;
namespace bt = xlings::subos::boot;
namespace st = luban::stage0;
namespace rf = xlings::subos::rootfs;
namespace rl = xlings::subos::roles;
using xlings::subos::HomeView;

Suite SubosState__OnlyMissingLegacyKindDefaultsToViewAndUpdatesKeepUnknownKeys{"SubosState.OnlyMissingLegacyKindDefaultsToViewAndUpdatesKeepUnknownKeys", tag{"area:subos"}, clause{"STATE-STRICT"}, clause{"STATE-KEEP-UNKNOWN"}, [] {
    auto home = tk::Home::isolated("kind-state");
    const auto file = HomeView{home.dir()}.instance_file("box");
    expect(eq(sr::read_kind(home.dir(), "box").value(), rl::Kind::View));
    tk::write_file(file, R"({"future":{"feature":true}})");
    expect(eq(sr::read_kind(home.dir(), "box").value(), rl::Kind::View));
    expect(fatal(static_cast<bool>(sr::declare_kind(home.dir(), "box", rl::Kind::Rootfs).has_value())));
    const auto document = nlohmann::json::parse(tk::read_file(file));
    expect(eq(document["future"]["feature"], true));
    expect(eq(sr::read_kind(home.dir(), "box").value(), rl::Kind::Rootfs));
    for (auto bad : {"{broken", "[]", R"({"kind":7})", R"({"kind":null})", R"({"kind":"future-root"})"}) {
        tk::write_file(file, bad);
        const auto read = sr::read_kind(home.dir(), "box");
        expect(!static_cast<bool>(read.has_value())) << bad;
        expect(!static_cast<bool>(sr::declare_kind(home.dir(), "box", rl::Kind::View).has_value())) << bad;
        expect(eq(tk::read_file(file), bad));
    }
}};

Suite SubosState__PresentUnreadableAndDanglingMetadataCannotBecomeMissingDefaults{"SubosState.PresentUnreadableAndDanglingMetadataCannotBecomeMissingDefaults", tag{"area:subos"}, clause{"STATE-STRICT"}, [] {
    auto home = tk::Home::isolated("unreadable-state");
    const auto file = HomeView{home.dir()}.instance_file("box");
    fs::create_directories(file);
    expect(!static_cast<bool>(sr::read_kind(home.dir(), "box").has_value()));
    expect(!static_cast<bool>(sr::declare_kind(home.dir(), "box", rl::Kind::View).has_value()));
    expect(static_cast<bool>(fs::is_directory(file)));
    fs::remove(file);
    if constexpr (tk::is_posix) {
        fs::create_symlink("missing-instance", file);
        expect(!static_cast<bool>(sr::read_kind(home.dir(), "box").has_value()));
        expect(!static_cast<bool>(sr::declare_kind(home.dir(), "box", rl::Kind::View).has_value()));
        expect(eq(fs::read_symlink(file), fs::path("missing-instance")));
    }
    const auto boot = home.dir() / "boot.json";
    fs::create_directory(boot);
    expect(!static_cast<bool>(bt::load(boot).has_value()));
    expect(!static_cast<bool>(bt::save(boot, bt::Config{}).has_value()));
    expect(static_cast<bool>(fs::is_directory(boot)));
    fs::remove(boot);
    if constexpr (tk::is_posix) {
        fs::create_symlink("missing-boot", boot);
        expect(!static_cast<bool>(bt::load(boot).has_value()));
        expect(!static_cast<bool>(bt::save(boot, bt::Config{}).has_value()));
        expect(eq(fs::read_symlink(boot), fs::path("missing-boot")));
    }
}};

Suite SubosState__BootUpdatesPreserveUnknownTopLevelAndLastFieldsFromTheCurrentFile{"SubosState.BootUpdatesPreserveUnknownTopLevelAndLastFieldsFromTheCurrentFile", tag{"area:subos"}, clause{"STATE-KEEP-UNKNOWN"}, clause{"BOOT-ONCE-FALLBACK"}, [] {
    auto home = tk::Home::isolated("boot-unknown");
    const auto file = home.dir() / "boot.json";
    tk::write_file(file, R"({"default":"core","fallback":"tiny","once":"trial", "future":{"v":2},"last":{"subos":"core","via":"default","good":true,"future-last":17}})");
    const auto loaded = bt::load(file);
    expect(fatal(static_cast<bool>(loaded.has_value())));
    auto document = nlohmann::json::parse(tk::read_file(file));
    document["added-after-load"] = "keep";
    tk::write_file(file, document.dump());
    auto consumed = bt::record_boot(*loaded, {"trial", "once"});
    expect(fatal(static_cast<bool>(bt::save(file, consumed).has_value())));
    document = nlohmann::json::parse(tk::read_file(file));
    expect(eq(document["future"]["v"], 2));
    expect(eq(document["added-after-load"], "keep"));
    expect(eq(document["last"]["future-last"], 17));
    expect(eq(document["last"]["subos"], "trial"));
    expect(static_cast<bool>(document["once"].is_null()));
    expect(fatal(static_cast<bool>(bt::save(file, bt::mark_good(consumed)).has_value())));
    document = nlohmann::json::parse(tk::read_file(file));
    expect(eq(document["last"]["future-last"], 17));
    expect(eq(document["last"]["good"], true));
}};

Suite SubosState__InvalidBootTypesAreRejectedAndSaveLeavesTheDocumentUntouched{"SubosState.InvalidBootTypesAreRejectedAndSaveLeavesTheDocumentUntouched", tag{"area:subos"}, clause{"STATE-STRICT"}, [] {
    auto home = tk::Home::isolated("boot-invalid");
    const auto file = home.dir() / "boot.json";
    expect(eq(bt::load(file)->default_entry, "default"));
    for (auto bad : {"{broken", "[]", R"({"default":7})", R"({"fallback":null})",
                    R"({"once":false})", R"({"default":"../outside"})", R"({"tries":[]})",
                    R"({"tries":{"box":-1}})", R"({"tries":{"box":1.5}})",
                    R"({"tries":{"box":2147483648}})", R"({"last":null})",
                    R"({"last":{"subos":7}})", R"({"last":{"good":"true"}})",
                    R"({"last":{"via":"unknown"}})"}) {
        tk::write_file(file, bad);
        expect(!static_cast<bool>(bt::load(file).has_value())) << bad;
        expect(!static_cast<bool>(bt::save(file, bt::Config{}).has_value())) << bad;
        expect(eq(tk::read_file(file), bad));
    }
}};

Suite SubosState__StageZeroRefusesInvalidAnchorsAndDeclaredInitInsteadOfGuessing{"SubosState.StageZeroRefusesInvalidAnchorsAndDeclaredInitInsteadOfGuessing", tag{"area:subos"}, clause{"STATE-STRICT"}, clause{"BOOT-STAGE0"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "stage-0 is a Linux boot boundary").str());
    auto home = tk::Home::isolated("stage0-state");
    const auto anchor = home.root() / "anchor.json";
    expect(eq(st::read_home_anchor(anchor).value(), fs::path("/xlings")));
    for (auto bad : {"{broken", "[]", "{}", R"({"home":7})", R"({"home":""})",
                    R"({"home":"relative"})", R"({"home":"/xlings/../other"})"}) {
        tk::write_file(anchor, bad);
        expect(!static_cast<bool>(st::read_home_anchor(anchor).has_value())) << bad;
    }
    tk::write_file(anchor, R"({"home":"/xlings","future":true})");
    expect(eq(st::read_home_anchor(anchor).value(), fs::path("/xlings")));
    fs::remove(anchor);
    fs::create_symlink("missing-anchor", anchor);
    expect(!static_cast<bool>(st::read_home_anchor(anchor).has_value()));

    const HomeView view{home.dir()};
    const auto init = home.root() / "init";
    tk::write_file(init, "#!/bin/sh\n");
    fs::permissions(init, fs::perms::owner_all);
    const rf::Plan plan{{{"usr/bin/init", init, "test"}}, {}};
    expect(fatal(static_cast<bool>(rf::commit(view.instance("box"), plan, "test init").has_value())));
    expect(eq(st::init_of(view, "box").value(), std::optional<fs::path>{"/sbin/init"}));
    for (auto bad : {"{broken", "[]", R"({"init":7})", R"({"init":""})",
                    R"({"init":"relative"})", R"({"init":"/usr/../bin/init"})"}) {
        tk::write_file(view.instance_file("box"), bad);
        expect(!static_cast<bool>(st::init_of(view, "box").has_value())) << bad;
    }
    tk::write_file(view.instance_file("box"), R"({"init":"/usr/bin/init"})");
    expect(eq(st::init_of(view, "box").value(), std::optional<fs::path>{"/usr/bin/init"}));
    fs::remove(init);
    expect(!static_cast<bool>(st::init_of(view, "box").has_value())) << "a dangling declared init is unreadable, not absent";
    fs::remove(view.instance_file("box"));
    fs::create_symlink("missing-instance", view.instance_file("box"));
    expect(!static_cast<bool>(st::init_of(view, "box").has_value()));
}};
