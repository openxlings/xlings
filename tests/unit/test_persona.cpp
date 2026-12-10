// A neutral identity's persona (Luban design §C4): made once, then the same;
// never remade from a file it cannot read.
import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.subos.home_view;
import xlings.subos.persona;
import xlings.subos.policy;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace persona = xlings::subos::persona;
namespace pol = xlings::subos::policy;
using xlings::subos::HomeView;

Suite Persona__IsMadeOnceAndThenTheSame{"Persona.IsMadeOnceAndThenTheSame", tag{"area:subos"}, clause{"PRIVACY-PERSONA-STABLE"}, [] {
    auto home = tk::Home::isolated("persona");
    const HomeView view{home.dir()};
    auto first = persona::read_or_make(view, "agent");
    expect(fatal(static_cast<bool>(first))) << first.error();
    expect(eq(first->hostname.size(), 12u));
    expect(eq(first->machine_id.size(), 32u));
    auto again = persona::read_or_make(view, "agent");
    expect(fatal(static_cast<bool>(again))) << again.error();
    expect(eq(again->hostname, first->hostname));
    expect(eq(again->machine_id, first->machine_id));
    auto other = persona::read_or_make(view, "other");
    expect(fatal(static_cast<bool>(other)));
    expect(ne(other->hostname, first->hostname)) << "two instances, two personas";

    tk::write_file(view.persona_file("agent"), "{not json");
    expect(!static_cast<bool>(persona::read_or_make(view, "agent"))) << "could not read is not a reason to become someone else";
    expect(eq(tk::read_file(view.persona_file("agent")), "{not json"));
}};

Suite Persona__AZoneIsUtcAnIanaNameOrNothing{"Persona.AZoneIsUtcAnIanaNameOrNothing", tag{"area:subos"}, clause{"PRIVACY-TZ-PROXY"}, [] {
    expect(eq(persona::normalize_zone("utc"), "UTC"));
    expect(eq(persona::normalize_zone("Asia/Tokyo"), "Asia/Tokyo"));
    expect(eq(persona::normalize_zone("America/Argentina/Buenos_Aires"), "America/Argentina/Buenos_Aires"));
    expect(eq(persona::normalize_zone("Etc/GMT+3"), "Etc/GMT+3"));
    expect(eq(persona::normalize_zone("../../etc/passwd"), ""));
    expect(eq(persona::normalize_zone("Asia/Tokyo; rm -rf"), ""));
    expect(eq(persona::normalize_zone("<html>"), ""));
}};

Suite Persona__AnUnchosenZoneIsNotWrittenAsUtc{"Persona.AnUnchosenZoneIsNotWrittenAsUtc", tag{"area:subos"}, clause{"PRIVACY-TZ-PROXY"}, [] {
    auto p = pol::preset(pol::Preset::Private);
    auto j = pol::to_json(p);
    expect(!static_cast<bool>(j["isolation"]["identity"].contains("tz")))
        << "an unchosen zone follows the network; written as UTC it becomes a choice nobody made\n" << j.dump();
    p.tz = "proxy";
    p.geo_lookup = "https://example.invalid/tz";
    j = pol::to_json(p);
    expect(eq(j["isolation"]["identity"]["tz"], "proxy"));
    expect(eq(j["isolation"]["identity"]["geo_lookup"], "https://example.invalid/tz"));
}};
