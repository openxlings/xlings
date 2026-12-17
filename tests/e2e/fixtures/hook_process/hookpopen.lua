-- Fixture: hookpopen. A hook's process layer (design 2026-12-18 D178, xlings#775): `io.popen` lists
-- a directory the way xim:llvm's recipe lists its bin/ (`dir /b` on Windows, `ls -1` elsewhere),
-- and `os.iorun` and `os.execute` run a command; config() fails when a call answers nil or the
-- listing is wrong, so a regression is a failed install, and records the answers in layers.txt.
-- No url: the payload is made by install(). Used by tests/e2e/hook_process_layer_test.sh and by the
-- candidate smoke (tests/e2e/candidate-install/okb-smoke.sh), which runs it in the image of each
-- system.
package = {
    spec = "1",
    name = "hookpopen",
    description = "Fixture: a hook that lists a directory through io.popen",
    type = "package",
    archs = {"x86_64", "aarch64"},
    status = "stable",
    xpm = {
        linux   = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
        macosx  = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
        windows = { ["latest"] = { ref = "1.0.0" }, ["1.0.0"] = {} },
    },
}

import("xim.libxpkg.pkginfo")
import("xim.libxpkg.log")

local function listing(dir)
    local cmd
    if os.host() == "windows" then
        cmd = 'dir /b "' .. dir:gsub("/", "\\") .. '" 2>nul'
    else
        cmd = 'ls -1 "' .. dir .. '" 2>/dev/null'
    end
    local f = io.popen(cmd)
    if not f then return nil end
    local names = {}
    for line in f:lines() do
        local clean = line:gsub("[\r\n]+$", "")
        if clean ~= "" then names[#names + 1] = clean end
    end
    f:close()
    table.sort(names)
    return names
end

function install()
    local bin = path.join(pkginfo.install_dir(), "bin")
    os.mkdir(bin)
    for _, name in ipairs({ "beta", "alpha" }) do
        local f = io.open(path.join(bin, name), "w")
        if not f then return false end
        f:write(name)
        f:close()
    end
    return true
end

function config()
    local names = listing(path.join(pkginfo.install_dir(), "bin"))
    if not names then
        log.error("hookpopen: io.popen answered nil")
        return false
    end
    local seen = table.concat(names, ",")
    local said = (os.iorun("echo iorun-ok") or ""):gsub("%s+$", "")
    local ran = os.execute("echo execute-ok > " .. (os.host() == "windows" and "nul" or "/dev/null"))
    local f = io.open(path.join(pkginfo.install_dir(), "layers.txt"), "w")
    if not f then return false end
    f:write("popen=" .. seen .. "\n")
    f:write("iorun=" .. said .. "\n")
    f:write("execute=" .. tostring(ran) .. "\n")
    f:close()
    if seen ~= "alpha,beta" then
        log.error("hookpopen: io.popen listed '" .. seen .. "', expected 'alpha,beta'")
        return false
    end
    return said == "iorun-ok" and ran == true
end
