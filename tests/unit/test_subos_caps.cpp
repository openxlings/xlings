import xlings.test.support;
import std;
import xlings.subos.caps;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;

UTest SubosCaps__ProbeRequestsUserNamespaceAndPreservesBackendFailure{"SubosCaps.ProbeRequestsUserNamespaceAndPreservesBackendFailure", tag{"area:subos"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("caps-probe");
    const auto backend = home.root() / "backend with spaces";
    tk::write_file(backend, R"SH(#!/bin/sh
if [ "$#" != 6 ] || [ "$1" != --unshare-user ] || [ "$2" != --ro-bind ] ||
   [ "$3" != / ] || [ "$4" != / ] || [ "$5" != -- ] || [ "$6" != /bin/true ]; then
    printf 'probe did not request its own user namespace\n' >&2
    exit 23
fi
)SH");
    fs::permissions(backend, fs::perms::owner_exec, fs::perm_options::add);
    xlings::subos::caps::Backend candidate{.name = "bwrap", .bin = backend, .source = "fixture"};
    xlings::subos::caps::probe_bwrap(candidate);
    expect(fatal(static_cast<bool>(candidate.usable))) << candidate.probe_output;
    expect(static_cast<bool>(candidate.probe_output.empty()));

    tk::write_file(backend, "#!/bin/sh\nprintf 'namespace denied by fixture\\n' >&2\nexit 1\n");
    xlings::subos::caps::probe_bwrap(candidate);
    expect(!static_cast<bool>(candidate.usable));
    expect(ne(candidate.probe_output.find("namespace denied by fixture"), std::string::npos));
}};
