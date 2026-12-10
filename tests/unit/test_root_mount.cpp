import xlings.test.support;
import std;
import xlings.platform;
import xlings.platform.root_mount;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace rm = xlings::platform::root_mount;

Suite RootMount__InvalidDescriptorsCannotSelectAHostNamespace{"RootMount.InvalidDescriptorsCannotSelectAHostNamespace", tag{"area:subos"}, clause{"ROOT-NO-HOST"}, [] {
    const std::array<int, 3> invalid{-1, -1, -1};
    auto untrusted = invalid;
    expect(!static_cast<bool>(rm::normalize(untrusted)));
    expect(eq(untrusted, invalid));
    const auto result = rm::update(invalid, {}, {});
    expect(fatal(!static_cast<bool>(result)));
    expect(!static_cast<bool>(result.error().empty()));
    if constexpr (!tk::is_linux)
        expect(!static_cast<bool>(rm::capture()));
}};

// A captured namespace is normalised to the owner of its mount namespace, and
// a binding that leaves the root is refused. Normalising proves the captured
// user namespace's ancestry from that owner (NS_GET_USERNS), which a process in
// a user namespace nested under another process's cannot name (EPERM): the
// capability states it, and a lane that declares it fails without it.
Suite RootMount__ACapturedNamespaceRefusesABindingOutsideTheRoot{"RootMount.ACapturedNamespaceRefusesABindingOutsideTheRoot", tag{"area:subos"}, clause{"ROOT-NO-HOST"}, only{mcpplibs::mtest::platform::linux}, cap::mntns_owner, [] {
    auto captured = rm::capture();
    expect(fatal(static_cast<bool>(captured))) << captured.error();
    const auto normalized = rm::normalize(*captured);
    expect(fatal(static_cast<bool>(normalized))) << normalized.error();
    const std::vector<rm::Binding> escape{{.source = "/", .destination = "../outside"}};
    const auto rejected = rm::update(*captured, escape, {});
    expect(!static_cast<bool>(rejected));
    for (const int fd : *captured)
        xlings::platform::close_fd(fd);
}};
