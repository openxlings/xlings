import luban.testkit;
import std;
import nlohmann.json;
import xlings.core.subos.root;
import luban.subos.boot;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.roles;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace sr = xlings::subos_root;
namespace bt = luban::subos::boot;
namespace rf = luban::subos::rootfs;
namespace rl = luban::subos::roles;
using luban::subos::HomeView;

UTest SubosState__OnlyMissingLegacyKindDefaultsToViewAndUpdatesKeepUnknownKeys{"SubosState.OnlyMissingLegacyKindDefaultsToViewAndUpdatesKeepUnknownKeys", tag{"area:subos"}, clause{"STATE-STRICT"}, clause{"STATE-KEEP-UNKNOWN"}, [] {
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

UTest SubosState__PresentUnreadableAndDanglingMetadataCannotBecomeMissingDefaults{"SubosState.PresentUnreadableAndDanglingMetadataCannotBecomeMissingDefaults", tag{"area:subos"}, clause{"STATE-STRICT"}, [] {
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

UTest SubosState__BootUpdatesPreserveUnknownTopLevelAndLastFieldsFromTheCurrentFile{"SubosState.BootUpdatesPreserveUnknownTopLevelAndLastFieldsFromTheCurrentFile", tag{"area:subos"}, clause{"STATE-KEEP-UNKNOWN"}, clause{"BOOT-ONCE-FALLBACK"}, [] {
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

UTest SubosState__InvalidBootTypesAreRejectedAndSaveLeavesTheDocumentUntouched{"SubosState.InvalidBootTypesAreRejectedAndSaveLeavesTheDocumentUntouched", tag{"area:subos"}, clause{"STATE-STRICT"}, [] {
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

