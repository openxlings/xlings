// What Luban keeps for released older parts (design 2026-10-19 §15.3): each
// entry's old behaviour, and the entries the compatibility spec lists.
import xlings.test.support;
import std;
import xlings.platform;
import luban.compat;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace compat = luban::compat;

Suite LubanCompat__AFrozenEditionNameMovesToItsSuccessor{"LubanCompat.AFrozenEditionNameMovesToItsSuccessor", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-UPGRADE-REVERSIBLE"}, [] {
    expect(static_cast<bool>(compat::frozen_edition("subos:luban-desktop@2026.10.15.1")));
    expect(!static_cast<bool>(compat::frozen_edition("luban:desktop@2026.10.18.1")));
    expect(eq(compat::without_frozen_prefix("subos:luban-core@1"), "core@1"));
    expect(eq(compat::without_frozen_prefix("luban:core"), "luban:core")) << "anything else unchanged";
    expect(eq(compat::successor("subos:luban-desktop@2026.10.15.1"), "luban:desktop"));
    expect(eq(compat::successor("luban:desktop"), std::nullopt));
    expect(eq(compat::frozen_ref("core", "@2026.10.16.2"), "subos:luban-core@2026.10.16.2"));
    expect(static_cast<bool>(compat::frozen_package("subos", "luban-core", "core")));
    expect(!static_cast<bool>(compat::frozen_package("subos", "luban-core", "tiny")));
}};

Suite LubanCompat__AnOldXdeskSessionGetsTheHostsArrow{"LubanCompat.AnOldXdeskSessionGetsTheHostsArrow", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-OS-POINTER"}, [] {
    expect(static_cast<bool>(compat::legacy_xdesk_pointer("xdesk-classic", false)));
    expect(static_cast<bool>(compat::legacy_xdesk_pointer("xdesk-canvas", false)));
    expect(!static_cast<bool>(compat::legacy_xdesk_pointer("xdesk-classic", true))) << "a new xdesk asks: the host draws its shapes";
    expect(!static_cast<bool>(compat::legacy_xdesk_pointer("labwc", false))) << "an old labwc draws its own: no second pointer";
}};

Suite LubanCompat__OldLubanOsWindowsAreFoundNotEnded{"LubanCompat.OldLubanOsWindowsAreFoundNotEnded", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-OS-TRAY-PROCESS"}, [] {
    const auto none = compat::unregistered_luban_os({});
    expect(eq(none.looked, xlings::platform::can_list_processes()));
    if (!none.looked) skip((std::ostringstream{} << "this system's processes cannot be listed").str());
    // This test process is not luban-os: whatever is found, it is not us.
    for (const auto& w : none.found) expect(ne(w.pid, xlings::platform::current_pid()));
    std::vector<int> all;
    for (const auto& w : none.found) all.push_back(w.pid);
    expect(static_cast<bool>(compat::unregistered_luban_os(all).found.empty())) << "a registered window is not an old one";
}};

Suite LubanCompat__EveryEntryIsListedWhereItIsDocumented{"LubanCompat.EveryEntryIsListedWhereItIsDocumented", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-UPGRADE-REVERSIBLE"}, [] {
    const auto spec = tk::read_file(std::filesystem::current_path() / "docs/specs/upgrade-and-compatibility.md");
    const auto readme = tk::read_file(std::filesystem::current_path() / "luban/os/compat/README.md");
    for (const auto& e : compat::kEntries) {
        expect(ne(spec.find(std::format("`{}`", e.name)), std::string::npos)) << e.name;
        expect(ne(readme.find(std::format("`{}`", e.name)), std::string::npos)) << e.name;
        expect(!static_cast<bool>(e.remove_when.empty())) << e.name << ": an entry says when it goes";
    }
}};
