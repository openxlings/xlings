module libxlings.worker;

import std;
import xlings.core.xim.lua_boundary;

namespace libxlings::worker {

bool claims(int argc, char* argv[]) { return xlings::xim::lua_boundary::claims_worker(argc, argv); }

int run(int argc, char* argv[]) { return xlings::xim::lua_boundary::worker_main(argc, argv); }

}  // namespace libxlings::worker
