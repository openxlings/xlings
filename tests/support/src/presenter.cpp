module xlings.test.support.presenter;

import std;
import nlohmann.json;
import luban.platform;
import luban.testkit;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.root;
import luban.subos.root_etc;
import luban.subos.roles;

namespace xlings::test {


// The owner file a test's root is made with: `subos new <name> --owner <this>`.
std::string root_owner(std::string_view presenter) {
    return nlohmann::json{{"kind", "rootfs"}, {"presenter", presenter}, {"owner", "test"}}.dump();
}

// The presenter's program and recipe: a package's script that starts this test program in the
// role, its instance directory in the role's variable. A recipe of an index takes the same lines.
std::string presenter_script() {
    return std::format("#!/bin/sh\n[ \"$1\" = __present ] || exit 2\n{}=\"$2\" exec '{}'\n", kPresenterRole,
                       luban::platform::get_executable_path().string());
}
std::string presenter_recipe(std::string_view presenter) {
    return std::format(R"(package = {{
    spec = "1",
    name = "test-presenter",
    description = "the presenter of the tests' roots",
    type = "package",
    programs = {{ "test-present" }},
    presents = {{ {} = {{ program = "test-present", command = {{ "${{program}}", "__present", "${{scope}}" }} }} }},
    xpm = {{ linux = {{ ["1.0.0"] = {{}} }} }},
}}
)", presenter);
}

// The presenter placed in a home's store, as an installed package leaves it.
std::string presenter_index_recipe(std::string_view presenter) {
    nlohmann::json script = presenter_script();
    return std::format(R"(package = {{
    spec = "1",
    name = "test-presenter",
    description = "the presenter of the tests' roots",
    type = "package",
    archs = {{ "x86_64", "aarch64" }},
    programs = {{ "test-present" }},
    presents = {{ {} = {{ program = "test-present", command = {{ "${{program}}", "__present", "${{scope}}" }} }} }},
    xpm = {{ linux = {{ ["1.0.0"] = {{}} }} }},
}}

import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")

function install()
    local bin = path.join(pkginfo.install_dir(), "bin")
    os.mkdir(bin)
    io.writefile(path.join(bin, "test-present"), {})
    os.exec("chmod +x " .. path.join(bin, "test-present"))
    return true
end

function config()
    xvm.add("test-present", {{ bindir = path.join(pkginfo.install_dir(), "bin") }})
    return true
end
)", presenter, script.dump());
}

void place_presenter(const fs::path& home, std::string_view presenter) {
    const auto payload = home / "data/xpkgs/xim-x-test-presenter/1.0.0";
    luban::testkit::write_file(payload / "bin/test-present", presenter_script());
    fs::permissions(payload / "bin/test-present", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    luban::testkit::write_file(payload / ".xpkg/pkgs/t/test-presenter.lua", presenter_recipe(presenter));
}

// A root of a test home: the presenter placed, then `subos new <name> --rootfs --owner ...` with the
// words given after it (`--from`, `--domain`, ...).
luban::testkit::RunResult new_root(const luban::testkit::Home& home, std::string name,
                                   std::vector<std::string> more, std::map<std::string, std::string> env) {
    place_presenter(home.dir());
    std::vector<std::string> args{"subos", "new", std::move(name), "--rootfs", "--owner", root_owner()};
    args.insert(args.end(), more.begin(), more.end());
    return home.xlings(std::move(args), std::move(env));
}

// In the role: content/next.json of `scope_dir` presented as its root. 0, or 1 with why on stderr.
int present(const fs::path& scope_dir) {
    namespace rf = luban::subos::rootfs;
    const auto home = scope_dir.parent_path().parent_path();
    const auto name = scope_dir.filename().string();
    auto kind = luban::subos::root::read_kind(home, name);
    if (!kind) { std::println(std::cerr, "test presenter: {}", kind.error()); return 1; }
    if (*kind != luban::subos::roles::Kind::Rootfs) return 0;
    auto text = luban::platform::read_file(scope_dir / "content" / "next.json");
    if (!text) { std::println(std::cerr, "test presenter: no content/next.json"); return 1; }
    auto table = nlohmann::json::parse(*text, nullptr, false);
    auto links = rf::inputs_from_json(table.is_object() ? table.value("links", nlohmann::json()) : nlohmann::json());
    if (!links) { std::println(std::cerr, "test presenter: {}", links.error()); return 1; }
    auto gen = rf::commit(scope_dir, rf::plan(*links), "workspace change");
    if (!gen) { std::println(std::cerr, "test presenter: {}", gen.error()); return 1; }
    const auto tree = luban::subos::root::tree_of(home, name);
    if (tree != "/")
        if (auto laid = rf::lay_out(tree, rf::usr_of(scope_dir), home); !laid) {
            std::println(std::cerr, "test presenter: {}", laid.error());
            return 1;
        }
    // Its machine state, as a root's presenter fills it: /etc, its users, the scripts a login runs.
    namespace re = luban::subos::root_etc;
    const auto etc = tree / "etc";
    const auto failed = [](const std::string& why) {
        std::println(std::cerr, "test presenter: {}", why);
        return 1;
    };
    if (auto r = re::fill_machine_etc(etc, scope_dir); !r) return failed(r.error());
    if (auto r = re::apply_sysusers(etc, rf::usr_of(scope_dir)); !r) return failed(r.error());
    if (auto r = re::ensure_prompt_script(etc); !r) return failed(r.error());
    if (auto r = re::ensure_user_layer_scripts(etc); !r) return failed(r.error());
    if (auto r = re::ensure_sudoers(etc); !r) return failed(r.error());
    if (auto r = re::ensure_machine_id(etc); !r) return failed(r.error());
    // The newest generations kept, as a presenter keeps them.
    (void)rf::prune(scope_dir, rf::kKeepGenerations);
    return 0;
}

// What a test program does first: in the role, present and end.
PresenterRole::PresenterRole() {
    const char* scope = std::getenv(kPresenterRole);
    if (!scope || !*scope) return;
    std::_Exit(present(scope));
}

}  // namespace xlings::test
