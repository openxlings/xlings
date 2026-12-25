import std;
import mcpplibs.mtest;
import luban.testkit;
import xlings.entry.record;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace rec = xlings::entry::record;
namespace fs = std::filesystem;

UTest EntryRecord__RoundTripsAndGoesStaleOnABasisChange{"EntryRecord.RoundTripsAndGoesStaleOnABasisChange", clause{"ENTRY-RECORD"}, [] {
    auto home = tk::Home::isolated("entry-record");
    const auto scope = home.dir() / "subos" / "default";
    const auto file = rec::record_file(scope, "tool");
    const auto basisFile = home.dir() / "state.json";
    tk::write_file(basisFile, "{}");

    rec::Record r;
    r.name = "tool";
    r.file = (home.dir() / "bin/tool").string();
    r.format = "native";
    r.path_prefix = {(home.dir() / "bin").string()};
    r.envs.push_back({"XLINGS_SUBOS_LIB", (scope / "lib").string(), "set", "program"});
    r.basis.push_back(rec::basis_of(basisFile));
    expect(rec::write(file, r).has_value());

    auto loaded = rec::read(file);
    expect(fatal(loaded.has_value())) << loaded.error();
    expect(eq(loaded->name, "tool"));
    expect(eq(loaded->format, "native"));
    expect(eq(loaded->path_prefix.size(), std::size_t{1}));
    expect(eq(loaded->envs.size(), std::size_t{1}));
    expect(eq(loaded->envs[0].value, (scope / "lib").string()));
    expect(rec::fresh(*loaded));

    tk::write_file(basisFile, "{\"changed\":true}");
    expect(!rec::fresh(*loaded));
    auto after = rec::basis_of(basisFile);
    expect(eq(after.size, static_cast<std::int64_t>(std::string("{\"changed\":true}").size())));
    loaded->basis[0] = after;
    expect(rec::fresh(*loaded));
}};

UTest EntryRecord__FallbackAndMissingBasis{"EntryRecord.FallbackAndMissingBasis", clause{"ENTRY-RECORD"}, [] {
    auto home = tk::Home::isolated("entry-record-fallback");
    const auto scope = home.dir() / "subos" / "default";
    const auto file = rec::record_file(scope, "script");
    rec::Record r;
    r.name = "script";
    r.fallback = true;
    r.basis.push_back(rec::basis_of(home.dir() / "absent.json"));
    expect(rec::write(file, r).has_value());
    auto loaded = rec::read(file);
    expect(fatal(loaded.has_value())) << loaded.error();
    expect(loaded->fallback);
    expect(eq(loaded->basis[0].size, std::int64_t{-1}));
    expect(rec::fresh(*loaded));
    expect(!rec::read(rec::record_file(scope, "missing")).has_value());
    expect(eq(rec::program_name_of("tool.exe", ".exe"), std::string("tool")));
}};

// The entry's loader gives its start words (`__entry-home`, `__door-program`) to xlings' image
// alone; mcpp's okb, started through its record with them, answered `unknown command`.
UTest EntryRecord__OnlyXlingsImageTakesTheEntryWords{"EntryRecord.OnlyXlingsImageTakesTheEntryWords", clause{"ENTRY-OK-PROGRAM"}, [] {
    expect(rec::takes_entry_words("xlings"));
    expect(rec::takes_entry_words("/home/u/.xlings/bin/xlings"));
    expect(rec::takes_entry_words("xlings.exe"));
    expect(!rec::takes_entry_words("mcpp"));
    expect(!rec::takes_entry_words("/home/u/.xlings/subos/default/bin/mcpp"));
    expect(!rec::takes_entry_words("xlings-door"));
}};
