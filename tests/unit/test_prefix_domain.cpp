import xlings.test.support;
import std;
import xlings.core.home.prefix_domain;
import xlings.core.home;
import xlings.core.home.domain_producer;
import xlings.libs.json;
import xlings.subos.rootfs;
import xlings.subos.home_view;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace d = xlings::home::prefix_domain;
namespace producer = xlings::home::domain_producer;

UTest PrefixDomain__SameOwnerStillRejectsInvalidHomeAuthority{"PrefixDomain.SameOwnerStillRejectsInvalidHomeAuthority", tag{"area:home"}, clause{"DOM-LAYOUTS"}, [] {
    auto home = tk::Home::isolated("domain-owner-marker");
    const auto owner = fs::canonical(home.dir());
    tk::write_file(owner / ".xlings-home", R"({"mode":"root","layout":"invalid"})");
    expect(!static_cast<bool>(d::resolve(owner, owner)));
    tk::write_file(owner / ".xlings-home", R"({"mode":"unknown","layout":2})");
    expect(!static_cast<bool>(d::resolve(owner, owner)));
    tk::write_file(owner / ".xlings-home", R"({"mode":"root","layout":"single"})");
    auto valid = d::resolve(owner, owner);
    expect(fatal(static_cast<bool>(valid))) << valid.error();
    expect(!static_cast<bool>(valid->privateHome));
    expect(eq(valid->physicalHome, owner));
    expect(eq(valid->layout, "single"));
}};

UTest PrefixDomain__DistinctOwnersReserveIndependentDomainsWithoutHostWrites{"PrefixDomain.DistinctOwnersReserveIndependentDomainsWithoutHostWrites", tag{"area:home"}, clause{"DOM-LAYOUTS"}, clause{"DOM-BUILD-INSIDE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto first = tk::Home::isolated("domain-first");
    auto second = tk::Home::isolated("domain-second");
    const auto missing = first.root() / "absent-system";
    auto one = d::resolve(first.dir(), "/xlings", missing);
    auto two = d::resolve(second.dir(), "/xlings", missing);
    expect(fatal(static_cast<bool>(one))) << one.error(); expect(fatal(static_cast<bool>(two))) << two.error();
    expect(fatal(static_cast<bool>(d::prepare_private(*one)))); expect(fatal(static_cast<bool>(d::prepare_private(*two))));
    expect(ne(one->physicalHome, two->physicalHome));
    expect(eq(one->logicalHome, two->logicalHome));
    expect(!static_cast<bool>(fs::exists(missing)));
    expect(static_cast<bool>(d::parse(d::serialize(*one), first.dir())));
    expect(!static_cast<bool>(d::parse(d::serialize(*one), second.dir())));
    expect(eq(nlohmann::json::parse(tk::read_file(one->physicalHome / ".xlings-domain.json"))["owner_home"], fs::canonical(first.dir()).generic_string()));
}};

UTest PrefixDomain__UnknownPrivateTreesAndRedirectedParentsArePreserved{"PrefixDomain.UnknownPrivateTreesAndRedirectedParentsArePreserved", tag{"area:home"}, clause{"DOM-LAYOUTS"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("domain-unknown");
    const auto missing = home.root() / "absent-system";
    const auto privateHome = home.dir() / "domains/xlings/private";
    tk::write_file(privateHome / "sentinel", "user-owned");
    expect(!static_cast<bool>(d::resolve(home.dir(), "/xlings", missing)));
    expect(eq(tk::read_file(privateHome / "sentinel"), "user-owned"));
    if constexpr (!tk::is_windows) {
        auto other = tk::Home::isolated("domain-linked-parent");
        fs::create_directory_symlink(home.dir() / "domains", other.dir() / "domains");
        expect(!static_cast<bool>(d::resolve(other.dir(), "/xlings", missing)));
        expect(eq(tk::read_file(privateHome / "sentinel"), "user-owned"));
    }
}};

UTest PrefixDomain__SystemSourceIsCheckedReadOnlyAndPinnedAgainstDrift{"PrefixDomain.SystemSourceIsCheckedReadOnlyAndPinnedAgainstDrift", tag{"area:home"}, clause{"DOM-LAYOUTS"}, clause{"HOME-LAYER-RESOLVE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("domain-system-proof");
    const auto system = home.root() / "system";
    tk::write_file(system / ".xlings-home", R"({"mode":"multi","layout":2})");
    tk::write_file(system / "sentinel", "system payload");
    auto domain = d::resolve(home.dir(), "/xlings", system);
    expect(fatal(static_cast<bool>(domain))) << domain.error();
    expect(fatal(static_cast<bool>(domain->systemSource)));
    expect(eq(*domain->systemSource, fs::canonical(system)));
    expect(fatal(static_cast<bool>(d::prepare_private(*domain))));
    expect(eq(tk::read_file(system / "sentinel"), "system payload"));
    auto marker = nlohmann::json::parse(tk::read_file(domain->physicalHome / ".xlings-domain.json"));
    marker["system_source"] = (home.root() / "unrelated").generic_string();
    tk::write_file(domain->physicalHome / ".xlings-domain.json", marker.dump());
    expect(!static_cast<bool>(d::resolve(home.dir(), "/xlings", system)));
    expect(eq(tk::read_file(system / "sentinel"), "system payload"));
    tk::write_file(system / ".xlings-home", R"({"mode":"root","layout":42})");
    expect(!static_cast<bool>(d::resolve(home.dir(), "/xlings", system)));
}};

UTest PrefixDomain__TypedMappingsRejectTraversalAndKeepPhysicalAuthority{"PrefixDomain.TypedMappingsRejectTraversalAndKeepPhysicalAuthority", tag{"area:home"}, clause{"DOM-PREFIX"}, clause{"DOM-LAYOUTS"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("domain-maps");
    auto domain = d::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(domain))) << domain.error();
    expect(eq(*d::map_host(*domain, "/xlings/data/xpkgs/tool/1"), domain->physicalHome / "data/xpkgs/tool/1"));
    expect(eq(*d::map_guest(*domain, domain->physicalHome / "data/xpkgs/tool/1"), fs::path("/xlings/data/xpkgs/tool/1")));
    expect(!static_cast<bool>(d::map_host(*domain, "/xlings/../etc")));
    expect(!static_cast<bool>(d::map_host(*domain, "/xlings-foreign/data")));
    expect(!static_cast<bool>(d::map_host(*domain, "relative")));
    expect(!static_cast<bool>(d::map_guest(*domain, home.dir() / "data/xpkgs/tool/1")));
}};

UTest PrefixDomain__ProducerCannotPublishAnUncommittedOrForeignControlScope{"PrefixDomain.ProducerCannotPublishAnUncommittedOrForeignControlScope", tag{"area:home"}, clause{"DOM-BUILD-INSIDE"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("domain-control-proof");
    auto domain = d::resolve(home.dir(), "/xlings", home.root() / "absent-system");
    expect(fatal(static_cast<bool>(domain))); expect(fatal(static_cast<bool>(d::prepare_private(*domain))));
    const auto actual = domain->physicalHome / "subos/demo";
    tk::write_file(actual / ".xlings.json", R"({"workspace":{}})");
    tk::write_file(xlings::subos::HomeView{domain->physicalHome}.instance_file("demo"), R"({"kind":"rootfs"})");
    expect(!static_cast<bool>(producer::publish_scope(*domain, "demo")));
    expect(!static_cast<bool>(fs::exists(home.dir() / "subos/demo")));
    auto committed = xlings::subos::rootfs::commit(actual, {}, "domain unit fixture");
    expect(fatal(static_cast<bool>(committed))) << committed.error();
    expect(fatal(static_cast<bool>(producer::publish_scope(*domain, "demo"))));
    auto scope = producer::read_scope(home.dir(), "demo");
    expect(fatal(static_cast<bool>(scope))) << scope.error(); expect(fatal(static_cast<bool>(*scope)));
    expect(eq((**scope).producerInstance, actual));
    expect(eq((**scope).logicalInstance, fs::path("/xlings/subos/demo")));
    expect(!static_cast<bool>(producer::publish_scope(*domain, "demo")));
    tk::write_file(actual / ".xlings.json", "{corrupt");
    expect(!static_cast<bool>(producer::read_scope(home.dir(), "demo")));
}};

UTest PrefixDomain__KnownLegacyRootLayoutMigratesWithoutAcceptingUnknownNumbers{"PrefixDomain.KnownLegacyRootLayoutMigratesWithoutAcceptingUnknownNumbers", tag{"area:home"}, clause{"DOM-LAYOUTS"}, [] {
    auto home = tk::Home::isolated("domain-legacy-layout");
    for (const auto* layout : {"multi", "single"}) {
        tk::write_file(home.dir() / ".xlings-home", nlohmann::json{{"mode", "root"}, {"layout", 2},
            {"root_layout", layout}, {"future", 42}}.dump());
        auto shared = xlings::home::shares_store(home.dir());
        expect(fatal(static_cast<bool>(shared))) << shared.error();
        expect(eq(*shared, std::string_view(layout) == "multi"));
        auto sameOwner = d::resolve(home.dir(), fs::canonical(home.dir()));
        expect(fatal(static_cast<bool>(sameOwner))) << sameOwner.error();
        expect(fatal(static_cast<bool>(xlings::home::declare(home.dir(), std::nullopt, 2))));
        const auto migrated = nlohmann::json::parse(tk::read_file(home.dir() / ".xlings-home"));
        expect(eq(migrated["layout"], layout));
        expect(eq(migrated["future"], 42));
    }
    for (auto marker : {nlohmann::json{{"mode", "root"}, {"layout", 3}, {"root_layout", "multi"}},
                        nlohmann::json{{"mode", "root"}, {"layout", 2}},
                        nlohmann::json{{"mode", "root"}, {"layout", "single"}, {"root_layout", "multi"}}}) {
        tk::write_file(home.dir() / ".xlings-home", marker.dump());
        expect(!static_cast<bool>(xlings::home::shares_store(home.dir())));
        expect(!static_cast<bool>(d::resolve(home.dir(), fs::canonical(home.dir()))));
    }
}};
