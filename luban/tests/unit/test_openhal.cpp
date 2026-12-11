// openhal: the device source of the machine a test runs on passes the
// conformance check, and the check refuses what breaks the specification
// (each clause has a source that breaks it, so a check that holds nothing
// cannot pass).
import xlings.test.support;
import std;
import openhal;
import openhal.conformance;
import openhal.host;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace {

using openhal::Device;
using openhal::Kind;
using openhal::Listing;

// A source with a fixed answer per kind; `flip` changes the ids between calls.
struct Fixed {
    std::map<Kind, Listing> answers;
    mutable int calls { 0 };
    bool flip { false };
    std::string label { "fixed" };
    std::string_view name() const { return label; }
    Listing list(Kind k) const {
        ++calls;
        auto it = answers.find(k);
        if (it == answers.end()) return std::vector<Device>{};
        if (flip && it->second)
            if (auto copy = *it->second; !copy.empty()) {
                copy.front().id += std::to_string(calls);
                return copy;
            }
        return it->second;
    }
};

bool failed_(const openhal::conformance::Report& r, std::string_view clause) {
    return std::ranges::any_of(r.failed, [&](const std::string& f) { return f.starts_with(clause); });
}

}  // namespace

static_assert(openhal::Source<openhal::host::Host>);
static_assert(openhal::Source<Fixed>);
static_assert(!openhal::Source<int>);

Suite OpenHal__ThisMachinesSourceConforms{"OpenHal.ThisMachinesSourceConforms", tag{"luban"}, tag{"area:luban"}, clause{"HAL-DEVICES"}, [] {
    const openhal::host::Host here;
    const auto report = openhal::conformance::check(here);
    for (const auto& f : report.failed) expect(false) << f;
    expect(gt(report.held, 0));
    expect(!static_cast<bool>(here.name().empty()));
    // Every kind answers: devices, none, or a reason.
    for (const auto kind : openhal::kKinds) {
        const auto l = here.list(kind);
        if (!l) expect(!static_cast<bool>(l.error().reason.empty())) << openhal::name_of(kind);
    }
}};

Suite OpenHal__TheCheckRefusesEachBrokenClause{"OpenHal.TheCheckRefusesEachBrokenClause", tag{"luban"}, tag{"area:luban"}, clause{"HAL-DEVICES"}, [] {
    namespace c = openhal::conformance;
    const Device gpu{Kind::Gpu, "pci:0000:01:00.0", "A GPU", "nvidia", {}};
    {
        Fixed good;
        good.answers[Kind::Gpu] = std::vector<Device>{gpu};
        good.answers[Kind::Input] = std::unexpected(openhal::Unreadable{"not here"});
        expect(static_cast<bool>(c::check(good).ok()));
    }
    {
        Fixed nameless;
        nameless.label.clear();
        expect(static_cast<bool>(failed_(c::check(nameless), "4.1")));
    }
    {
        Fixed silent;
        silent.answers[Kind::Display] = std::unexpected(openhal::Unreadable{""});
        expect(static_cast<bool>(failed_(c::check(silent), "4.2")));
    }
    {
        Fixed wrongKind;
        wrongKind.answers[Kind::Display] = std::vector<Device>{gpu};
        expect(static_cast<bool>(failed_(c::check(wrongKind), "4.3")));
    }
    {
        Fixed anonymous;
        anonymous.answers[Kind::Gpu] = std::vector<Device>{Device{Kind::Gpu, "", "", {}, {}}};
        expect(static_cast<bool>(failed_(c::check(anonymous), "4.4")));
    }
    {
        Fixed twice;
        twice.answers[Kind::Gpu] = std::vector<Device>{gpu, gpu};
        expect(static_cast<bool>(failed_(c::check(twice), "4.5")));
    }
    {
        Fixed unstable;
        unstable.answers[Kind::Gpu] = std::vector<Device>{gpu};
        unstable.flip = true;
        expect(static_cast<bool>(failed_(c::check(unstable), "4.6")));
    }
}};

namespace {
// A granter that answers as told: a whole grant, one with a right dropped, or
// unavailable with or without a reason.
struct Told {
    enum class How { whole, partial, reasoned, silent } how { How::whole };
    openhal::Granted grant(const openhal::GrantRequest& r) {
        switch (how) {
        case How::whole: return openhal::Grant{r, {"/dev/dri/renderD128"}};
        case How::partial: {
            auto less = r;
            if (!less.rights.empty()) less.rights.pop_back();
            return openhal::Grant{less, {}};
        }
        case How::reasoned: return std::unexpected(openhal::Unavailable{"no render node on this host"});
        case How::silent: return std::unexpected(openhal::Unavailable{""});
        }
        return std::unexpected(openhal::Unavailable{"unreachable"});
    }
};
}  // namespace

static_assert(openhal::Granter<Told>);
static_assert(!openhal::Granter<Fixed>);

// A grant is whole or unavailable with its reason (openhal 0.5, §12.2): the check
// holds a whole grant and a reasoned refusal, and refuses a grant given in part and
// a refusal that says nothing.
Suite OpenHal__AGrantIsWholeOrUnavailableWithItsReason{"OpenHal.AGrantIsWholeOrUnavailableWithItsReason", tag{"luban"}, tag{"area:luban"}, clause{"HAL-GRANT-WHOLE"}, [] {
    namespace c = openhal::conformance;
    const std::vector<openhal::GrantRequest> asked{
        {Kind::Gpu, "pci:0000:01:00.0", "sandbox:dev", {"render", "compute"}},
    };
    Told whole;
    expect(static_cast<bool>(c::check_grants(whole, asked).ok()));
    Told reasoned{Told::How::reasoned};
    expect(static_cast<bool>(c::check_grants(reasoned, asked).ok()));
    Told partial{Told::How::partial};
    expect(static_cast<bool>(failed_(c::check_grants(partial, asked), "12.2")));
    Told silent{Told::How::silent};
    expect(static_cast<bool>(failed_(c::check_grants(silent, asked), "12.2")));
}};
