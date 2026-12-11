// One default runtime per environment (Luban OS part 3 §4): a home's runtime
// indirection points at the pinned or newest runtime it has, switches with
// one rename, and says what changed and why.
import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.core.abi;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace rt = xlings::abi;

namespace {
void glibc(const fs::path& home, std::string_view version) {
    const auto lib = home / "data/xpkgs/xim-x-glibc" / version / "lib64";
    tk::write_file(lib / "ld-linux-x86-64.so.2", std::format("loader {}", version));
    tk::write_file(lib / "libc.so.6", std::format("libc {}", version));
    tk::write_file(lib / "libm.so.6", std::format("libm {}", version));
}
void gcc_runtime(const fs::path& home, std::string_view version) {
    const auto lib = home / "data/xpkgs/xim-x-gcc-runtime" / version / "lib64";
    tk::write_file(lib / "libstdc++.so.6", std::format("libstdc++ {}", version));
    tk::write_file(lib / "libgcc_s.so.1", std::format("libgcc_s {}", version));
}
std::string through(const fs::path& home, std::string_view file) {
    return tk::read_file(home / "abi/linux-x86_64-glibc" / file);
}
}  // namespace

UTest Abi__AHomesRuntimeIsItsNewestOrItsPinAndSwitchesWholeWithOneRename{"Abi.AHomesRuntimeIsItsNewestOrItsPinAndSwitchesWholeWithOneRename", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, clause{"RUNTIME-PIN"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "the runtime indirection is Linux's").str());
    auto home = tk::Home::isolated("abi-home");
    const auto h = home.dir();
    // Nothing installed: an empty generation, so a root can mount over it.
    auto first = rt::refresh(h, "first");
    expect(fatal(static_cast<bool>(first))) << first.error();
    expect(static_cast<bool>(fs::is_symlink(h / "abi")));

    glibc(h, "2.39");
    glibc(h, "2.44.3");
    gcc_runtime(h, "15.1.0");
    auto moved = rt::refresh(h, "install xz");
    expect(fatal(static_cast<bool>(moved))) << moved.error();
    expect(static_cast<bool>(moved->changed));
    expect(eq(through(h, "libc.so.6"), "libc 2.44.3")) << "the newest installed";
    expect(eq(through(h, "ld-linux-x86-64.so.2"), "loader 2.44.3")) << "loader and libc from one payload";
    expect(eq(through(h, "libstdc++.so.6"), "libstdc++ 15.1.0")) << "the C++ runtime beside it";
    expect(fatal(eq(moved->what.size(), 1u)));
    expect(ne(moved->what.front().find("2.44.3"), std::string::npos)) << moved->what.front();

    // Asked again with nothing new: nothing written.
    auto same = rt::refresh(h, "again");
    expect(fatal(static_cast<bool>(same)));
    expect(!static_cast<bool>(same->changed));

    // A pin, and back to the newest.
    auto doc = nlohmann::json::parse(tk::read_file(h / ".xlings.json"), nullptr, false);
    if (!doc.is_object()) doc = nlohmann::json::object();
    doc["runtime"] = {{"glibc", "2.39"}};
    tk::write_file(h / ".xlings.json", doc.dump());
    expect(fatal(static_cast<bool>(rt::refresh(h, "pin"))));
    expect(eq(through(h, "libc.so.6"), "libc 2.39"));
    doc.erase("runtime");
    tk::write_file(h / ".xlings.json", doc.dump());
    expect(fatal(static_cast<bool>(rt::refresh(h, "unpin"))));
    expect(eq(through(h, "libc.so.6"), "libc 2.44.3"));

    // What it is and how it got there: the state file and the log.
    const auto state = nlohmann::json::parse(tk::read_file(h / "abi.json"));
    expect(eq(state["families"]["linux-x86_64-glibc"]["libc"], "glibc@2.44.3"));
    const auto log = tk::read_file(h / "logs/abi.ndjson");
    expect(ne(log.find("\"reason\":\"pin\""), std::string::npos)) << log;
    expect(ne(log.find("\"reason\":\"unpin\""), std::string::npos)) << log;
    // Old generations are kept for a rollback by pin, three of them.
    std::size_t generations = 0;
    for (auto& e : fs::directory_iterator(h / "abi.gen")) generations += e.is_directory() ? 1 : 0;
    expect(le(generations, 3u));
}};

UTest Abi__AConsumerIsBoundToTheIndirectionNotToAPayload{"Abi.AConsumerIsBoundToTheIndirectionNotToAPayload", tag{"area:xim"}, clause{"RUNTIME-SCOPE"}, [] {
    expect(eq(rt::loader_path("/xlings", "linux-x86_64-glibc", "/x/xim-x-glibc/2.44.3/lib64/ld-linux-x86-64.so.2"), fs::path("/xlings/abi/linux-x86_64-glibc/ld-linux-x86-64.so.2")));
    expect(static_cast<bool>(rt::is_runtime("glibc")));
    expect(static_cast<bool>(rt::is_runtime("gcc-runtime")));
    expect(!static_cast<bool>(rt::is_runtime("openssl"))) << "an ordinary library stays bound by its payload";
}};
