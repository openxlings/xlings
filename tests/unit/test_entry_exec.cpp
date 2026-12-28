// The request an image leaves for the entry that started it (xlings.entry.exec; design 2026-12-28 D253, D254, D256):
// in memory with no name where the system has /proc, in a file of the home elsewhere, and, for an image of
// 2026.12.27.1 to 2026.12.28.1, in a file the memory names. A request says where it ends.
import std;
import mcpplibs.mtest;
import mcpplibs.os;
import luban.platform;
import luban.testkit;
import xlings.entry.exec;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace ex = xlings::entry::exec;
using namespace std::string_literals;

namespace {

// Before the cases: started with XTEST_LEAVE_REQUEST=<name>, this binary is the image. It leaves a request there and
// says whether it was written.
[[maybe_unused]] const bool kWriter = [] {
    const char* name = std::getenv("XTEST_LEAVE_REQUEST");
    if (!name || !*name) return false;
    ex::set_handoff(name);
    std::println("left {}", ex::request_handoff({.cwd = "/", .argv = {"held"}, .env = {}}));
    std::fflush(nullptr);
    std::_Exit(0);
}();

std::vector<std::pair<std::string, std::string>> environment() {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& entry : mcpplibs::os::env::variables())
        if (const auto eq = entry.find('=', 1); eq != entry.npos) out.emplace_back(entry.substr(0, eq), entry.substr(eq + 1));
    return out;
}

void write_bytes(const fs::path& file, std::string_view text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// What a taken request says of `variable': nothing, that it is gone, or its value.
std::optional<std::optional<std::string>> said(const ex::Taken& taken, std::string_view variable) {
    for (const auto& [name, value] : taken.env)
        if (name == variable) return value;
    return std::nullopt;
}

// Bytes that are no UTF-8, an empty argument, and words the format reads elsewhere.
const std::vector<std::string> kArguments{"/bin/program", "", "a\xff" "b", "\x80\x81", "two words", "@no name", "A=B", ""};

void comes_back(const fs::path& name) {
    const std::string big(1 << 20, 'x');
    ex::Request left{.cwd = fs::temp_directory_path(), .argv = kArguments, .env = environment()};
    // Gone: one this program began with, which is what a request says its changes of.
    const auto dropped = std::ranges::find_if(left.env, [](const auto& entry) { return entry.first != "PATH"; });
    expect(fatal(dropped != left.env.end()));
    const std::string without = dropped->first;
    std::erase_if(left.env, [&](const auto& entry) { return entry.first == without; });
    left.env.emplace_back("XTEST_BIG", big);
    left.env.emplace_back("XTEST_BYTES", "\xc0\x01=\xfe");
    ex::set_handoff(name);
    const bool written = ex::request_handoff(left);
    ex::set_handoff({});
    expect(fatal(written)) << name.string();
    const auto taken = ex::take_handoff(name);
    expect(fatal(taken.has_value())) << name.string();
    expect(eq(taken->cwd.string(), left.cwd.string())) << name.string();
    expect(taken->argv == kArguments) << name.string();
    expect(!taken->whole) << name.string();
    expect(said(*taken, "XTEST_BIG") == std::optional<std::optional<std::string>>(big)) << name.string();
    expect(said(*taken, "XTEST_BYTES") == std::optional<std::optional<std::string>>("\xc0\x01=\xfe")) << name.string();
    const auto gone = said(*taken, without);
    expect(gone.has_value() && !gone->has_value()) << name.string() << ": a variable that is gone is named without a value";
    expect(!said(*taken, "PATH").has_value()) << name.string() << ": what did not change is not written down";
}

}  // namespace

UTest EntryExec__ARequestComesBackAsItWasLeft{"EntryExec.ARequestComesBackAsItWasLeft", clause{"ENTRY-REQUEST"}, [] {
    auto home = tk::Home::isolated("entry-exec");
    const auto file = home.dir() / "data" / "runtimedir" / "exec" / "request";
    comes_back(file);
    expect(!fs::exists(file)) << "a file is removed as it is read";
    if constexpr (mcpplibs::os::is_linux) {
        const auto place = ex::place_of_request(home.dir());
        expect(fatal(static_cast<bool>(place.name.generic_string().starts_with("/proc/")))) << place.name.string();
        fs::remove_all(home.dir() / "data");
        comes_back(place.name);
        expect(!fs::exists(home.dir() / "data")) << "memory takes nothing in the home";
    }
}};

UTest EntryExec__ARequestCutOffIsNone{"EntryExec.ARequestCutOffIsNone", clause{"ENTRY-REQUEST"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-exec-cut");
    const auto place = ex::place_of_request(home.dir());
    ex::set_handoff(place.name);
    const bool written = ex::request_handoff({.cwd = "/", .argv = {"program", "", "last", ""}, .env = environment()});
    ex::set_handoff({});
    expect(fatal(written));
    const std::string whole = tk::read_file(place.name);
    expect(fatal(ex::take_handoff(place.name).has_value()));
    for (std::size_t length = 0; length < whole.size(); ++length) {
        write_bytes(place.name, std::string_view(whole).substr(0, length));
        expect(!ex::take_handoff(place.name).has_value()) << length << " of " << whole.size() << " bytes";
    }
}};

// What an image of before 2026.12.28.2 writes has no end mark: it is read from a file, which was given its name when it
// was written, and is none in memory.
UTest EntryExec__AFileOfAnOlderImageSaysNoEnd{"EntryExec.AFileOfAnOlderImageSaysNoEnd", clause{"ENTRY-REQUEST"}, [] {
    auto home = tk::Home::isolated("entry-exec-older");
    const std::string older = "/tmp\0" "2\0" "prog\0" "one\0" "A=1\0" "GONE\0"s;
    const auto file = home.dir() / "request";
    write_bytes(file, older);
    const auto taken = ex::take_handoff(file);
    expect(fatal(taken.has_value()));
    expect(taken->argv == std::vector<std::string>{"prog", "one"});
    expect(said(*taken, "A") == std::optional<std::optional<std::string>>("1"));
    const auto gone = said(*taken, "GONE");
    expect(gone.has_value() && !gone->has_value());
    expect(!fs::exists(file));
    if constexpr (mcpplibs::os::is_linux) {
        const auto place = ex::place_of_request(home.dir());
        write_bytes(place.name, older);
        expect(!ex::take_handoff(place.name).has_value());
    }
}};

// An image of 2026.12.27.1 to 2026.12.28.1 writes beside its name and renames (D256): it is given a file in the home,
// and the memory the entry holds says where to look.
UTest EntryExec__AnImageOfBeforeIsGivenAFileTheMemoryNames{"EntryExec.AnImageOfBeforeIsGivenAFileTheMemoryNames", clause{"ENTRY-REQUEST"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-exec-before");
    const auto place = ex::place_of_request(home.dir());
    expect(eq(ex::name_for(home.dir(), place.name, false).string(), place.name.string()));
    expect(!fs::exists(home.dir() / "data"));
    const auto file = ex::name_for(home.dir(), place.name, true);
    expect(fatal(eq(file.parent_path().string(), (home.dir() / "data" / "runtimedir" / "exec").string())));
    expect(eq(tk::read_file(place.name), "@" + file.string()));
    ex::set_handoff(file);
    const bool written = ex::request_handoff({.cwd = "/", .argv = {"prog"}, .env = environment()});
    ex::set_handoff({});
    expect(fatal(written));
    const auto taken = ex::take_handoff(place.name);
    expect(fatal(taken.has_value()));
    expect(taken->argv == std::vector<std::string>{"prog"});
    expect(!fs::exists(file));
    expect(!ex::take_handoff(place.name).has_value()) << "an image that left nothing there";
}};

// A writer that cannot open the name says so and nothing else (D253): a process in a Landlock domain its parent is not
// in may not open its parent's descriptors, though /proc is there. Beside it, one that is not held.
UTest EntryExec__AWriterHeldApartSaysItCannotAndOneThatIsNotWrites{"EntryExec.AWriterHeldApartSaysItCannotAndOneThatIsNotWrites", clause{"ENTRY-REQUEST"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("entry-exec-held");
    const auto place = ex::place_of_request(home.dir());
    for (const bool held : {false, true}) {
        mcpplibs::os::process::spawn_options o;
        o.program = luban::platform::get_executable_path();
        o.env = {{"XTEST_LEAVE_REQUEST", place.name.string()}};
        if (held) {
            o.grants = std::vector<mcpplibs::os::process::grant>{{.name = "/", .path = "/"}};
            o.confine = true;
        }
        const auto ran = mcpplibs::os::process::run(std::move(o));
        if (!ran && ran.error().code == mcpplibs::os::errc::not_supported) skip("this kernel holds no program to its grants");
        expect(fatal(ran.has_value())) << (ran ? std::string() : ran.error().message());
        expect(eq(ran->status.shell_code(), 0)) << ran->err;
        expect(eq(ran->out, std::format("left {}\n", !held))) << ran->err;
        expect(eq(ran->err, std::string())) << "nothing is said of a place that cannot be used";
        expect(eq(ex::take_handoff(place.name).has_value(), !held));
        write_bytes(place.name, "");
    }
}};
