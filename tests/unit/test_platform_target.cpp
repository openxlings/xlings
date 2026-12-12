import std;
import xlings.platform.target;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
using namespace xlings::platform;

// The build target is what packages must match: this process's ABI. Reading it
// from the machine would install aarch64 artifacts into an x86_64 process's
// world the moment anyone runs the emulated build.
UTest PlatformTarget__BuildDescribesThisProcess{"PlatformTarget.BuildDescribesThisProcess", [] {
    expect(!static_cast<bool>(build().os.empty()));
    expect(ne(build().arch, "unknown"))
        << "this build has no arch token, so no package can be matched to it";
    expect(eq(build().str(), build().os + "-" + build().arch));

    // Per-OS spelling, matching release asset names.
    if (build().os == "macosx") {
        expect(ne(build().arch, "aarch64")) << "macOS spells it arm64";
    } else {
        expect(ne(build().arch, "arm64")) << "Linux and Windows spell it aarch64";
    }
}};

// The host is what the kernel reports, and it only ever differs under
// emulation. Falling back to the build target means a caller never has to
// handle "unknown machine" -- the only interesting case is disagreement.
UTest PlatformTarget__HostIsReadableAndAgreesUnlessEmulated{"PlatformTarget.HostIsReadableAndAgreesUnlessEmulated", [] {
    expect(!static_cast<bool>(xlings::platform::host().os.empty()));
    expect(!static_cast<bool>(xlings::platform::host().arch.empty()));
    expect(eq(xlings::platform::host().os, build().os)) << "the OS cannot be emulated away here";
    expect(eq(is_emulated(), build().arch != xlings::platform::host().arch));

    // Memoised: two reads of the same question give the same answer.
    expect(eq(xlings::platform::host(), xlings::platform::host()));
    expect(eq(build(), build()));
}};
