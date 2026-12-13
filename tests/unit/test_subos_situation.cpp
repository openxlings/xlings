import xlings.test.support;
import std;
import luban.subos.situation;
import luban.subos.broker;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace sit = luban::subos::situation;
namespace broker = luban::subos::broker;

namespace {

sit::Facts machine(bool root, bool broker_there = true) {
    return {.record = sit::RootRecord{"/home/user/.xlings", "m"}, .machine = true, .root = root,
            .writable = false, .read_only = true, .broker = broker_there};
}

sit::Touch touch(std::vector<std::string> argv) { return luban::subos::broker::classify(argv, "m").touch; }

}  // namespace

UTest SubosSituation__WhereAndWhoAndWhichStore{"SubosSituation.WhereAndWhoAndWhichStore", tag{"area:subos"}, clause{"SUBOS-SITUATION"}, [] {
    const auto host = sit::from({}, "/home/user/.xlings");
    expect(eq(host.place, sit::Place::Host));
    expect(eq(host.who, sit::Who::Owner));
    expect(eq(host.store, sit::Store::Personal));

    const auto sandbox = sit::from({.mode = "sandbox", .writable = false, .broker = true}, "/home/user/.xlings");
    expect(eq(sandbox.place, sit::Place::Sandbox));
    expect(eq(sandbox.who, sit::Who::Admin));
    expect(eq(sandbox.store, sit::Store::Shared));
    expect(eq(sit::from({.mode = "sandbox", .writable = true}, "/root/.mcpp").store, sit::Store::Own))
        << "a home of the sandbox's own is written there";

    const auto user = sit::from(machine(false), "/home/user/.xlings");
    expect(eq(user.place, sit::Place::Machine));
    expect(eq(user.who, sit::Who::User));
    expect(eq(user.store, sit::Store::Shared));
    expect(eq(user.system, "m"));
    expect(eq(user.system_home, "/home/user/.xlings"));

    // `sudo` cleared the environment: the root record and the kernel say it.
    const auto admin = sit::from(machine(true), "/home/user/.xlings");
    expect(eq(admin.who, sit::Who::Admin));

    // Booted as itself, its store its own.
    const auto installed = sit::from({.record = sit::RootRecord{"/xlings", "pc"}, .root = true, .writable = true},
                                     "/xlings");
    expect(eq(installed.place, sit::Place::System));
    expect(eq(installed.store, sit::Store::Own));
}};

UTest SubosSituation__OneTableSaysWhereAChangeGoes{"SubosSituation.OneTableSaysWhereAChangeGoes", tag{"area:subos"}, clause{"SUBOS-SITUATION"}, clause{"SUBOS-SUDO-SCOPE"}, [] {
    using sit::Way;
    const auto host = sit::from({}, "/home/user/.xlings");
    const auto user = sit::from(machine(false), "/home/user/.xlings");
    const auto admin = sit::from(machine(true), "/home/user/.xlings");
    const auto old_host = sit::from(machine(true, false), "/home/user/.xlings");
    const auto own = sit::from({.record = sit::RootRecord{"/xlings", "pc"}, .root = true, .writable = true}, "/xlings");
    const auto own_user = sit::from({.record = sit::RootRecord{"/xlings", "pc"}, .writable = false}, "/xlings");
    const auto sandbox = sit::from({.mode = "sandbox", .writable = false, .broker = true}, "/home/user/.xlings");

    struct Row { std::vector<std::string> argv; Way host, user, admin, old_host, own, own_user, sandbox; };
    const std::vector<Row> rows{
        {{"search", "node"},              Way::Here, Way::Here, Way::Here,   Way::Here,     Way::Here, Way::Here,  Way::Here},
        {{"install", "-y", "xim:jq"},     Way::Here, Way::Here, Way::Broker, Way::NoBroker, Way::Here, Way::Here,  Way::Broker},
        {{"__store-add", "xim:jq@1.8.2"}, Way::Here, Way::Here, Way::Broker, Way::NoBroker, Way::Here, Way::Here,  Way::Broker},
        {{"update"},                      Way::Here, Way::Admin, Way::Broker, Way::NoBroker, Way::Here, Way::Admin, Way::Broker},
        {{"update", "node"},              Way::Here, Way::Here, Way::Broker, Way::NoBroker, Way::Here, Way::Here,  Way::Broker},
        {{"use", "node", "24"},           Way::Here, Way::Here, Way::Broker, Way::NoBroker, Way::Here, Way::Here,  Way::Broker},
        {{"remove", "xim:jq"},            Way::Here, Way::Here, Way::Broker, Way::NoBroker, Way::Here, Way::Here,  Way::Broker},
        {{"config", "--mirror", "CN"},    Way::Here, Way::Here, Way::Owner,  Way::Owner,    Way::Here, Way::Here,  Way::Owner},
        {{"install", "xlings"},           Way::Here, Way::Here, Way::Owner,  Way::Owner,    Way::Here, Way::Here,  Way::Owner},
    };
    for (const auto& r : rows) {
        const auto t = touch(r.argv);
        std::string line;
        for (const auto& w : r.argv) line += w + " ";
        expect(eq(sit::route(host, t), r.host)) << line << "host";
        expect(eq(sit::route(user, t), r.user)) << line << "a user in a machine";
        expect(eq(sit::route(admin, t), r.admin)) << line << "sudo in a machine";
        expect(eq(sit::route(old_host, t), r.old_host)) << line << "sudo in a machine of an older host";
        expect(eq(sit::route(own, t), r.own)) << line << "root in a system with its own store";
        expect(eq(sit::route(own_user, t), r.own_user)) << line << "a user in a system with its own store";
        expect(eq(sit::route(sandbox, t), r.sandbox)) << line << "a sandbox";
    }
}};

UTest SubosSituation__TheRootRecordNamesTheStoreAndTheSystem{"SubosSituation.TheRootRecordNamesTheStoreAndTheSystem", tag{"area:subos"}, clause{"SUBOS-SITUATION"}, [] {
    const auto r = sit::parse_root_record("/home/user/.xlings/subos/desk/root/usr\n");
    expect(fatal(static_cast<bool>(r.has_value())));
    expect(eq(r->home.generic_string(), "/home/user/.xlings"));
    expect(eq(r->name, "desk"));
    expect(!static_cast<bool>(sit::parse_root_record("relative/subos/x/root/usr")));
    expect(!static_cast<bool>(sit::parse_root_record("/xlings/subos/x/usr")));
    expect(!static_cast<bool>(sit::parse_root_record("")));
}};
