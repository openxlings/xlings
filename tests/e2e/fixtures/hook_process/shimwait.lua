-- Fixture: shimwait. A program that waits the seconds it is given (`exec sleep <n>`), started
-- through its shim under `timeout` (SHIM-TERM-PASSED): a request to end the shim reaches the
-- program. Through 2026.12.20.2 an image's shim ran its program in a process group of its own
-- and ended alone at the TERM, and the program held its caller's pipe until it finished. A shell
-- script; POSIX systems only. No url: the payload is made by install(). Used by the candidate
-- smoke (tests/e2e/candidate-install/okb-smoke.sh), which runs it through the released door.
package = {
    spec = "1",
    name = "shimwait",
    description = "Fixture: a program that waits, ended through its shim",
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    programs = { "shimwait" },
    xpm = {
        linux   = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
        macosx  = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
    },
}

import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")

function install()
    local bin = path.join(pkginfo.install_dir(), "bin")
    os.mkdir(bin)
    local file = path.join(bin, "shimwait")
    local f = io.open(file, "w")
    if not f then return false end
    f:write("#!/bin/sh\nexec sleep \"${1:-30}\"\n")
    f:close()
    os.execute('chmod +x "' .. file .. '"')
    return true
end

function config()
    xvm.add("shimwait", { bindir = path.join(pkginfo.install_dir(), "bin") })
    return true
end

function uninstall()
    xvm.remove("shimwait")
    return true
end
