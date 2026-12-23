// The command line's grammar (cmdline 0.5.0, cmdline#21): short options written together are
// the same as written apart, and a word that starts with `-` and names no option is a usage
// error -- not an argument the command quietly takes (`list -av` filtered by "-av", E0 GLAV).

import luban.testkit;
import std;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;

E2E CliGrammar__ShortOptionsTogetherAreTheSameAsApartAndAnUnknownOneIsAUsageError{"CliGrammar.ShortOptionsTogetherAreTheSameAsApartAndAnUnknownOneIsAUsageError", tag{"area:cli"}, clause{"CLI-SHORT-CLUSTER"}, cap::xlings_bin, [] {
    auto home = tk::Home::isolated("cli-grammar");
    const auto apart = home.xlings({"list", "-a", "-v"});
    const auto together = home.xlings({"list", "-av"});
    const auto reversed = home.xlings({"list", "-va"});
    expect(eq(together.exit_code, apart.exit_code)) << together.transcript() << apart.transcript();
    expect(eq(together.out, apart.out));
    expect(eq(together.err, apart.err));
    expect(eq(reversed.exit_code, apart.exit_code));
    expect(eq(reversed.out, apart.out));
    // `-v` was read as the option it is: the verbose lines are there, as apart.
    expect(ne(together.transcript().find("[debug]"), std::string::npos)) << together.transcript();

    // A letter no option has, alone or in a cluster: exit 2, the letter named.
    const auto unknown = home.xlings({"list", "-zq"});
    expect(eq(unknown.exit_code, 2)) << unknown.transcript();
    expect(ne(unknown.transcript().find("-z"), std::string::npos)) << unknown.transcript();
    expect(eq(home.xlings({"search", "-x", "foo"}).exit_code, 2));

    // After `--` it is an argument again.
    const auto argument = home.xlings({"list", "--", "-av"});
    expect(ne(argument.exit_code, 2)) << argument.transcript();
}};

// A home stated on the command line is the run's, whatever home the single-file entry hands the image
// (`__entry-home`, #790): before, the entry's home won and `--home` was ignored without a word, so a run
// meant to be isolated wrote into the user's home. Where the program under test is the entry (Windows,
// the okb), the entry hands its home over as it does for a user.
E2E CliGrammar__TheStatedHomeWinsOverTheEntrysHome{"CliGrammar.TheStatedHomeWinsOverTheEntrysHome", tag{"area:cli"}, clause{"CLI-HOME-STATED"}, cap::xlings_bin, [] {
    auto entry = tk::Home::isolated("cli-home-entry");
    const auto own = [&] { return tk::read_file(entry.dir() / ".xlings.json"); };
    const auto before = own();
    const auto apart = entry.root() / "stated-apart";
    const auto joined = entry.root() / "stated-joined";
    // Which home is made is asked, not what its index holds: no network.
    const std::map<std::string, std::string> offline{{"XLINGS_NET_UNREACHABLE", "this case asks for none"}};
    const auto first = entry.xlings({"--home", apart.string(), "self", "init"}, offline);
    expect(eq(first.exit_code, 0)) << first.transcript();
    expect(static_cast<bool>(std::filesystem::exists(apart / ".xlings.json"))) << first.transcript();
    const auto second = entry.xlings({"--home=" + joined.string(), "self", "init"}, offline);
    expect(eq(second.exit_code, 0)) << second.transcript();
    expect(static_cast<bool>(std::filesystem::exists(joined / ".xlings.json"))) << second.transcript();
    expect(eq(own(), before)) << "the entry's home was written by a run that stated another";
    // Two homes in one line are refused in either spelling of the command's own flag, and nothing is made.
    const auto one = entry.root() / "one", other = entry.root() / "other";
    for (const std::vector<std::string>& own_flag : {std::vector<std::string>{"--home", other.string()}, {"--home=" + other.string()}}) {
        std::vector<std::string> line{"--home", one.string(), "self", "init"};
        line.insert(line.end(), own_flag.begin(), own_flag.end());
        const auto both = entry.xlings(line);
        expect(eq(both.exit_code, 2)) << both.transcript();
        expect(!std::filesystem::exists(one / "home.json") && !std::filesystem::exists(other / ".xlings.json")) << both.transcript();
    }
}};
