-- The xlings recipe's release hooks for the old-client upgrade smoke (design 2026-12-16 V80).
-- This is an in-tree copy of the hooks in xim-pkgindex's pkgs/x/xlings.lua (whose static checks
-- live in that repository's tests/x/test_xlings.py): install() copies the raw .okb to the payload
-- root and, on an old client, extracts the host door as the payload root's native xlings[.exe];
-- config() registers format "ok" on the new client and the payload root on the old client.
package = {
    spec = "1",
    name = "xlings",
    description = "xlings release fixture for the old-client upgrade smoke",
    type = "package",
    authors = {"openxlings"},
    licenses = {"Apache-2.0"},
    repo = "https://github.com/openxlings/xlings",
    archs = {"x86_64", "aarch64"},
    programs = {"xlings"},
    xvm_enable = true,
    xpm = {
        linux = {
            ["latest"] = { ref = "2026.12.5.3" },
        },
        macosx = {
            ["latest"] = { ref = "2026.12.5.3" },
        },
        windows = {
            ["latest"] = { ref = "2026.12.5.3" },
        },
    },
}

import("xim.libxpkg.fs")
import("xim.libxpkg.pkginfo")
import("xim.libxpkg.system")
import("xim.libxpkg.xvm")

local function is_okb(file)
    return file ~= nil and file:sub(-4) == ".okb"
end

local function supports_ok_format()
    local ok, elf = pcall(import, "xim.libxpkg.elf")
    return ok and type(elf) == "table" and type(elf.read) == "function"
end

local function install_old_entry(okb)
    local platform = pkginfo.platform()
    local osname = ({ linux = "linux", macosx = "macos", windows = "windows" })[platform]
    local arch = pkginfo.arch()
    local work = path.join(pkginfo.install_dir(), ".okb-unpack")
    os.tryrm(work)
    fs.extract(okb, work)
    local doorname = platform == "windows" and "xlings-door.exe" or "xlings-door"
    local door = path.join(work, "libexec", "xlings", osname .. "-" .. arch, doorname)
    local launcher = path.join(pkginfo.install_dir(), platform == "windows" and "xlings.exe" or "xlings")
    fs.copy(door, launcher, { replace = true })
    fs.chmod(launcher, "+x")
    os.tryrm(work)
end

function install()
    if is_okb(pkginfo.install_file()) then
        local okb = path.join(pkginfo.install_dir(), "xlings.okb")
        os.cp(pkginfo.install_file(), okb, { force = true })
        if not supports_ok_format() then
            install_old_entry(okb)
        end
        return true
    end
    local xlingsdir = pkginfo.install_file()
        :replace(".zip", "")
        :replace(".tar.gz", "")
    os.tryrm(pkginfo.install_dir())
    os.mv(xlingsdir, pkginfo.install_dir())
    return true
end

function config()
    local okb = path.join(pkginfo.install_dir(), "xlings.okb")
    if os.isfile(okb) then
        if supports_ok_format() then
            xvm.add("xlings", { file = "xlings.okb", format = "ok" })
        else
            xvm.add("xlings", {
                bindir = pkginfo.install_dir(),
            })
        end
    else
        xvm.add("xlings", {
            bindir = path.join(pkginfo.install_dir(), "bin"),
        })
    end
    return true
end

function uninstall()
    xvm.remove("xlings")
    return true
end
