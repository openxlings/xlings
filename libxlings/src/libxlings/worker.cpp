module libxlings.worker;

import std;
import xlings.core.xim.lua_boundary;

namespace libxlings::worker {

bool claims(int argc, char* argv[]) {
    return argc >= 2 && argv[1] != nullptr && std::string_view(argv[1]) == xlings::xim::lua_boundary::kWorkerWord;
}

int run(int argc, char* argv[]) { return xlings::xim::lua_boundary::worker_main(argc, argv); }

}  // namespace libxlings::worker
