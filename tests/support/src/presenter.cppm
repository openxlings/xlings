export module xlings.test.support.presenter;

import std;
import luban.testkit;

// A root's presenter for xlings' own tests (interface B, opensubos §6.1; convergence design §5.4):
// a root is presented by its owner (Luban in a release), and these tests need one that is not
// Luban's code. It is this test program itself in the presenter's role, reached through a package
// of the home that declares `presents`: it commits the content table's links as the root's /usr
// generation and lays the tree out -- what the cases of xlings look at -- with base's rootfs.
export namespace xlings::test {

namespace fs = std::filesystem;

inline constexpr const char* kPresenterRole = "XLINGS_TEST_PRESENTER_ROLE";

// The owner file a test's root is made with: `subos new <name> --owner <this>`.
std::string root_owner(std::string_view presenter = "luban");
// The presenter's program (a script that starts this test program in the role) and its recipe; a
// recipe of an index takes the same lines.
std::string presenter_script();
std::string presenter_recipe(std::string_view presenter = "luban");
// The presenter as an index's recipe (`<index>/pkgs/t/test-presenter.lua`): a root's edition that
// lists `fixture:test-presenter@1.0.0` first carries its presenter into the home the root lives in
// (a domain's), as an edition of Luban's carries xim:luban.
std::string presenter_index_recipe(std::string_view presenter = "luban");
// The presenter placed in a home's store, as an installed package leaves it.
void place_presenter(const fs::path& home, std::string_view presenter = "luban");
// A root of a test home: the presenter placed, then `subos new <name> --rootfs --owner ...` with the
// words given after it (`--from`, `--domain`, ...).
luban::testkit::RunResult new_root(const luban::testkit::Home& home, std::string name,
                                   std::vector<std::string> more = {},
                                   std::map<std::string, std::string> env = {});
// In the role: content/next.json of `scope_dir` presented as its root. 0, or 1 with why on stderr.
int present(const fs::path& scope_dir);

// What a test program does first: in the role, present and end.
struct PresenterRole {
    PresenterRole();
};

}  // namespace xlings::test
