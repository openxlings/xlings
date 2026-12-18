// The newer-xlings notice (#425, design 2026-11-27 §9.2): what the index sync
// offers is kept for the end of the command, the last offer winning.
import luban.testkit;
import std;
import xlings.core.update_notice;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
UTest UpdateNotice__TheLastOfferIsWhatTheCommandSays{"UpdateNotice.TheLastOfferIsWhatTheCommandSays", tag{"area:xself"}, clause{"UPDATE-NOTICE"}, [] {
    namespace un = xlings::update_notice;
    expect(!static_cast<bool>(un::pending().has_value()));
    un::offer("2026.12.1.1");
    un::offer("2026.12.2.1");
    expect(fatal(static_cast<bool>(un::pending().has_value())));
    expect(eq(*un::pending(), "2026.12.2.1"));
}};

// The newer-xlings line's cadence (design 2026-12-17 D151): `update` says it every time; another command
// at most once in seven days, an older client's `<version>@<day>` read as its day.
UTest UpdateNotice__TheNewerVersionIsSaidEverySevenDays{"UpdateNotice.TheNewerVersionIsSaidEverySevenDays", tag{"area:xself"}, clause{"UPDATE-NOTICE-CADENCE"}, [] {
    namespace un = xlings::update_notice;
    using namespace std::chrono;
    const sys_days today{year{2026} / 12 / 18};
    expect(un::notice_due("", today, false)) << "never said";
    expect(!un::notice_due("2026-12-18", today, false)) << "said today";
    expect(!un::notice_due("2026-12-12", today, false)) << "six days ago";
    expect(un::notice_due("2026-12-11", today, false)) << "seven days ago";
    expect(!un::notice_due("2026.12.17.1@2026-12-15", today, false)) << "an older client's key";
    expect(un::notice_due("garbled", today, false)) << "a day that cannot be read";
    expect(un::notice_due("2026-12-18", today, true)) << "`update` asked";
}};

// The advisories the pointer names for a range of clients (design 2026-12-17 D152): a range is every
// constraint of its words, versions compared part by part.
UTest UpdateNotice__AnAdvisoryConcernsTheClientsOfItsRange{"UpdateNotice.AnAdvisoryConcernsTheClientsOfItsRange", tag{"area:xself"}, clause{"CLIENT-ADVISORY"}, [] {
    namespace un = xlings::update_notice;
    expect(un::in_range("2026.12.17.1", ">=2026.12.17.1 <2026.12.18.1"));
    expect(un::in_range("2026.12.17.1", "2026.12.17.1"));
    expect(!un::in_range("2026.12.18.1", ">=2026.12.17.1, <2026.12.18.1"));
    expect(!un::in_range("2026.12.5.3", ">=2026.12.17.1"));
    expect(!un::in_range("2026.12.17.1", ""));
    un::advise({{"a1", "warn", "shims fail", "2026.12.18.1"}});
    un::advise({{"a1", "warn", "shims fail", "2026.12.18.1"}, {"a2", "critical", "x", ""}});
    expect(eq(un::advisories().size(), std::size_t{2}));
}};
