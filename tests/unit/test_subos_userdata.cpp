// What a person is asked before a SubOS goes: its name, and what of theirs goes with it.
import std;
import xlings.subos.userdata;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace userdata = xlings::subos::userdata;

UTest SubosUserdata__TheQuestionNamesWhatCannotBeBroughtBack{"SubosUserdata.TheQuestionNamesWhatCannotBeBroughtBack", tag{"area:subos"}, [] {
    expect(eq(userdata::question("box", {}), "Remove SubOS box?"));
    expect(eq(userdata::question("box", {.home = {.bytes = 812, .files = 1}}), "Remove SubOS box, with the 1 file (812 B) in its home? It cannot be brought back"));
    expect(eq(userdata::question("box", {.home = {.bytes = 2048, .files = 12}, .otherFiles = 3}),
              "Remove SubOS box, with the 12 files (2.0 KB) in its home and 3 files beside it? They cannot be brought back"));
    expect(eq(userdata::question("box", {.otherFiles = 1}), "Remove SubOS box, with 1 file beside it? It cannot be brought back"));
}};
