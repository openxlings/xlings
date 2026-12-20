-- Fixture: shimwords. A program that writes its arguments, `[<a>][<b>]`, started through its shim
-- (SHIM-ARGV-INTACT): okrun's words first (`--`, `cache`) are the program's under a shim's name;
-- the door took them for okrun's from 2026.12.17.1 to 2026.12.20.1. A shell script on POSIX
-- systems, a command script on Windows. No url: the payload is made by install(). Used by the
-- candidate smoke (tests/e2e/candidate-install/okb-smoke.sh), which runs it through the released door.
package = {
    spec = "1",
    name = "shimwords",
    description = "Fixture: a program that writes the arguments its shim gave it",
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    programs = { "shimwords" },
    xpm = {
        linux   = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
        macosx  = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
        windows = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
    },
}

import("xim.libxpkg.pkginfo")
import("xim.libxpkg.xvm")

function install()
    local bin = path.join(pkginfo.install_dir(), "bin")
    os.mkdir(bin)
    if os.host() == "windows" then
        local f = io.open(path.join(bin, "shimwords.cmd"), "w")
        if not f then return false end
        f:write("@echo [%~1][%~2]\r\n")
        f:close()
    else
        local file = path.join(bin, "shimwords")
        local f = io.open(file, "w")
        if not f then return false end
        f:write("#!/bin/sh\nprintf '[%s]' \"$@\"\nprintf '\\n'\n")
        f:close()
        os.execute('chmod +x "' .. file .. '"')
    end
    return true
end

function config()
    xvm.add("shimwords", { bindir = path.join(pkginfo.install_dir(), "bin") })
    return true
end

function uninstall()
    xvm.remove("shimwords")
    return true
end
