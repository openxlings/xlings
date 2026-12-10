// openbus's model and wire (luban/specs/openbus/SPEC.md): paths and
// patterns, frames, the fields codec, envelopes, region references, the
// histogram a router reports with.
import xlings.test.support;
import std;
import openbus;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace ob = openbus;

Suite Openbus__PathsAndPatterns{"Openbus.PathsAndPatterns", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    expect(static_cast<bool>(ob::valid_path("host/h1/system/desk/service/xdesk/state")));
    expect(!static_cast<bool>(ob::valid_path("host/H1")));
    expect(!static_cast<bool>(ob::valid_path("host//x")));
    expect(!static_cast<bool>(ob::valid_path("host/*/x"))) << "a wildcard is a pattern's, never an offer's";
    expect(static_cast<bool>(ob::valid_pattern("host/*/system/**")));
    expect(static_cast<bool>(ob::matches("host/*/topic/x", "host/h1/topic/x")));
    expect(!static_cast<bool>(ob::matches("host/*/topic/x", "host/h1/system/a/topic/x")));
    expect(static_cast<bool>(ob::matches("host/**/topic/x", "host/h1/system/a/topic/x")));
    expect(static_cast<bool>(ob::matches("host/**/topic/x", "host/topic/x"))) << "** takes zero segments too";
    expect(static_cast<bool>(ob::matches("**", "a/b/c")));
    expect(!static_cast<bool>(ob::matches("a/*", "a")));
    expect(eq(ob::endpoint_kind("device"), ob::EndpointKind::device));
}};

Suite Openbus__FramesRoundTripAndAStreamIsCutAnywhere{"Openbus.FramesRoundTripAndAStreamIsCutAnywhere", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    ob::Frame f{.kind = static_cast<std::uint8_t>(ob::Kind::reply), .flags = ob::with_priority(0, ob::Priority::bulk),
                .codec = 1, .channel = 77, .seq = 5, .trace = 0xdeadbeef, .payload = "{\"ok\":true}"};
    const auto bytes = ob::encode(f) + ob::encode(ob::Frame{.kind = static_cast<std::uint8_t>(ob::Kind::reply_end), .channel = 77});
    expect(eq(bytes.substr(0, 2), "OB"));
    ob::Decoder d;
    std::vector<ob::Frame> got;
    for (char c : bytes) {   // a byte at a time: frames are whole however the stream is cut
        d.feed(std::string_view(&c, 1));
        while (auto n = d.next()) {
            expect(fatal(static_cast<bool>(n.has_value())));
            if (!*n) break;
            got.push_back(std::move(**n));
        }
    }
    expect(fatal(eq(got.size(), 2u)));
    expect(eq(got[0].payload, f.payload));
    expect(eq(got[0].channel, 77u));
    expect(eq(got[0].trace, 0xdeadbeefu));
    expect(eq(ob::priority_of(got[0].flags), ob::Priority::bulk));
    expect(static_cast<bool>(got[1].is(ob::Kind::reply_end)));
    ob::Decoder bad;
    bad.feed("XX" + std::string(30, '\0'));
    expect(eq(bad.next().error(), ob::WireError::bad_magic));
    auto huge = ob::encode_header(f, static_cast<std::uint32_t>(ob::kMaxPayload + 1));
    ob::Decoder big;
    big.feed(std::string_view(huge.data(), huge.size()));
    expect(eq(big.next().error(), ob::WireError::too_large));
    expect(eq(ob::name_of(static_cast<ob::Kind>(200)), "?"));
}};

Suite Openbus__FieldsAndEnvelopes{"Openbus.FieldsAndEnvelopes", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    ob::Fields f{{"path", "service/x"}, {"feature", "regions"}, {"feature", "direct"}};
    f.add("n", 42);
    const auto back = ob::Fields::decode(f.encode());
    expect(fatal(static_cast<bool>(back.has_value())));
    expect(eq(back->value("path"), "service/x"));
    expect(eq(back->all("feature").size(), 2u));
    expect(eq(back->number("n"), 42));
    expect(!static_cast<bool>(ob::Fields::decode(std::string("\x05\x00" "ab", 4)).has_value())) << "a cut field is malformed";
    const auto payload = ob::address(ob::Fields{{"path", "service/x"}}, std::string("\0body", 5));
    const auto env = ob::open_envelope(payload);
    expect(fatal(static_cast<bool>(env.has_value())));
    expect(eq(env->fields.value("path"), "service/x"));
    expect(eq(env->body, std::string_view("\0body", 5)));
    expect(static_cast<bool>(ob::addressed(static_cast<std::uint8_t>(ob::Kind::publish))));
    expect(!static_cast<bool>(ob::addressed(static_cast<std::uint8_t>(ob::Kind::reply))));
}};

Suite Openbus__RegionsTasksAndTheHistogram{"Openbus.RegionsTasksAndTheHistogram", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-MODEL"}, [] {
    const ob::RegionRef r{.id = 3, .offset = 1ull << 40, .length = 8294400, .version = 9};
    const auto back = ob::decode_region_ref(ob::encode(r));
    expect(fatal(static_cast<bool>(back.has_value())));
    expect(eq(back->offset, r.offset));
    expect(eq(back->length, r.length));
    expect(eq(ob::region_kind("cuda-ipc"), ob::RegionKind::cuda_ipc));
    expect(eq(ob::coherence("owned"), ob::Coherence::owned));
    expect(eq(ob::task_state("input-required"), ob::TaskState::input_required));
    expect(static_cast<bool>(ob::finished(ob::TaskState::canceled)));
    expect(static_cast<bool>(ob::valid_effect("irreversible")));
    expect(!static_cast<bool>(ob::valid_effect("dangerous")));
    ob::Histogram h;
    for (int k = 0; k < 99; ++k) h.add(1000);    // ~1 µs
    h.add(1'000'000);                             // ~1 ms
    expect(eq(h.count(), 100u));
    expect(eq(h.percentile(0.5), 1024u));
    expect(ge(h.percentile(1.0), 1'000'000u));
    const auto again = ob::Histogram::decode(h.encode());
    expect(fatal(static_cast<bool>(again.has_value())));
    expect(eq(again->count(), 100u));
}};
