import xlings.test.support;
import std;
import xlings.core.home.prefix_domain;
import xlings.core.home.domain_producer_source;
import xlings.libs.json;
import xlings.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace domain = xlings::home::prefix_domain;
namespace source = xlings::home::domain_producer_source;
using Json = nlohmann::json;
namespace {
struct Fixture {
    fs::path home, root;
    explicit Fixture(const fs::path& directory) {
        fs::create_directories(directory);
        home = fs::canonical(directory);
        root = home / "data/xpkgs/fixture-x-tool/1.0.0";
        tk::write_file(home / ".xlings-home", R"({"mode":"root","layout":"multi","future":42})");
        tk::write_file(root / "bin/tool", "immutable package bytes");
        tk::write_file(root / ".xlings-resolution.json", Json{{"package", "fixture:tool@1.0.0"},
            {"deps", Json::array()}, {"future", "retain record"}}.dump());
        Json versions{{"tool", {{"type", "program"}, {"future", true}, {"versions", {
            {"fixture:1.0.0", {{"path", (root / "bin").generic_string()},
             {"alias", Json::array({"/xlings/data/xpkgs/fixture-x-tool/1.0.0/bin/tool"})},
             {"future", "keep literal /xlings/data"}}}}}}}};
        tk::write_file(home / ".xlings.json", Json{{"versions", versions}, {"future", 77}}.dump());
        tk::write_file(home / "subos/default/.xlings.json", Json{{"workspace", {
            {"tool", {{"active", "fixture:1.0.0"}, {"installed", Json::array({"fixture:1.0.0"})}}}}}}.dump());
    }
};
}

UTest DomainSource__FacadeUsesCheckedPathsAndPreservesPackageBytesAndUnknownFields{"DomainSource.FacadeUsesCheckedPathsAndPreservesPackageBytesAndUnknownFields", tag{"area:home"}, clause{"DOM-PREFIX"}, clause{"HOME-LAYER-RESOLVE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto owner = tk::Home::isolated("domain-source-facade");
    Fixture original(owner.root() / "source");
    const auto originalConfig = tk::read_file(original.home / ".xlings.json");
    const auto originalRecord = tk::read_file(original.root / ".xlings-resolution.json");
    tk::write_file(original.home / "data/versions.json", "{}");
    auto selected = domain::resolve(owner.dir(), "/xlings", original.home);
    expect(fatal(static_cast<bool>(selected))) << selected.error();
    expect(fatal(static_cast<bool>(domain::prepare_private(*selected))));
    const auto stage = owner.root() / "facade";
    fs::create_directory(stage);
    auto facade = source::prepare(*selected, stage);
    expect(fatal(static_cast<bool>(facade))) << facade.error();
    expect(fatal(eq(facade->payloads.size(), 1)));
    expect(eq(facade->payloads[0].source, original.root));
    expect(eq(facade->payloads[0].destination, fs::path("/xlings/data/xpkgs/fixture-x-tool/1.0.0")));
    const auto mapped = Json::parse(tk::read_file(stage / "primary.json"));
    const auto& version = mapped["versions"]["tool"]["versions"]["fixture:1.0.0"];
    expect(eq(version["path"], "/run/xlings-system-source/data/xpkgs/fixture-x-tool/1.0.0/bin"));
    expect(eq(version["alias"][0], "/xlings/data/xpkgs/fixture-x-tool/1.0.0/bin/tool"));
    expect(eq(version["future"], "keep literal /xlings/data"));
    expect(eq(mapped["future"], 77));
    expect(eq(tk::read_file(original.home / ".xlings.json"), originalConfig));
    expect(eq(tk::read_file(original.root / ".xlings-resolution.json"), originalRecord));
    expect(eq(tk::read_file(original.root / "bin/tool"), "immutable package bytes"));
    expect(eq(Json::parse(tk::read_file(stage / "versions-cache.json")), Json::object()));
    expect(static_cast<bool>(fs::is_empty(selected->physicalHome / "data/xpkgs/fixture-x-tool/1.0.0")));
    const auto nextStage = owner.root() / "facade-again";
    fs::create_directory(nextStage);
    auto next = source::prepare(*selected, nextStage);
    expect(fatal(static_cast<bool>(next))) << next.error();
    expect(eq(next->payloads.size(), 1)) << "only inode-proved empty source slots are reusable";
}};

UTest DomainSource__UserOwnedPrivatePayloadIsNeverHiddenByAReadOnlySourceMount{"DomainSource.UserOwnedPrivatePayloadIsNeverHiddenByAReadOnlySourceMount", tag{"area:home"}, clause{"DOM-LAYOUTS"}, clause{"HOME-LAYER-RESOLVE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto owner = tk::Home::isolated("domain-source-conflict");
    Fixture original(owner.root() / "source");
    auto selected = domain::resolve(owner.dir(), "/xlings", original.home);
    expect(fatal(static_cast<bool>(selected))); expect(fatal(static_cast<bool>(domain::prepare_private(*selected))));
    const auto local = selected->physicalHome / "data/xpkgs/fixture-x-tool/1.0.0";
    tk::write_file(local / "sentinel", "private user data");
    const auto stage = owner.root() / "facade"; fs::create_directory(stage);
    auto facade = source::prepare(*selected, stage);
    expect(fatal(static_cast<bool>(facade))) << facade.error();
    expect(static_cast<bool>(facade->payloads.empty()));
    expect(fatal(eq(facade->mapping.payloads.size(), 1)));
    expect(!static_cast<bool>(facade->mapping.payloads[0].logicalBound));
    expect(eq(tk::read_file(local / "sentinel"), "private user data"));
}};

UTest DomainSource__MissingEvidenceAndCorruptSlotAuthorityRefuseInsteadOfGuessing{"DomainSource.MissingEvidenceAndCorruptSlotAuthorityRefuseInsteadOfGuessing", tag{"area:home"}, clause{"HOME-LAYER-RESOLVE"}, clause{"DOM-PREFIX"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto owner = tk::Home::isolated("domain-source-strict");
    Fixture original(owner.root() / "source");
    auto selected = domain::resolve(owner.dir(), "/xlings", original.home);
    expect(fatal(static_cast<bool>(selected))); expect(fatal(static_cast<bool>(domain::prepare_private(*selected))));
    const auto stage = owner.root() / "facade"; fs::create_directory(stage);
    const auto record = tk::read_file(original.root / ".xlings-resolution.json");
    fs::remove(original.root / ".xlings-resolution.json");
    expect(!static_cast<bool>(source::prepare(*selected, stage)));
    tk::write_file(original.root / ".xlings-resolution.json", record);
    const auto slots = selected->physicalHome.parent_path() / "source-slots.json";
    tk::write_file(slots, R"({"schema":"bad","physical_home":1,"slots":{}})");
    expect(!static_cast<bool>(source::prepare(*selected, stage)));
    expect(eq(tk::read_file(slots), R"({"schema":"bad","physical_home":1,"slots":{}})"));
    expect(eq(tk::read_file(original.root / "bin/tool"), "immutable package bytes"));
}};
