export module xlings.test.support.index_fixture;
import std;
export namespace xlings::test::index_fixture {
// One owned loopback mirror per test process, shared by its isolated homes.
std::string config(std::string_view mirror);
std::string url();
}
