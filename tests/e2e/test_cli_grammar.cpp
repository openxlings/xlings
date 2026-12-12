// The command line's grammar (cmdline 0.5.0, cmdline#21): short options written together are
// the same as written apart, and a word that starts with `-` and names no option is a usage
// error -- not an argument the command quietly takes (`list -av` filtered by "-av", E0 GLAV).

import xlings.test.support;
import std;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;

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
