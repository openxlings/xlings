// The newer-xlings notice (#425, design 2026-11-27 §9.2): what the index sync
// offers is kept for the end of the command, the last offer winning.
import xlings.test.support;
import std;
import xlings.core.update_notice;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
Suite UpdateNotice__TheLastOfferIsWhatTheCommandSays{"UpdateNotice.TheLastOfferIsWhatTheCommandSays", tag{"area:xself"}, clause{"UPDATE-NOTICE"}, [] {
    namespace un = xlings::update_notice;
    expect(!static_cast<bool>(un::pending().has_value()));
    un::offer("2026.12.1.1");
    un::offer("2026.12.2.1");
    expect(fatal(static_cast<bool>(un::pending().has_value())));
    expect(eq(*un::pending(), "2026.12.2.1"));
}};
