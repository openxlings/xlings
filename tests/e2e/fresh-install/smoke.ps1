# Fresh-install smoke suites — Windows.
#
# Verifies RELEASED xlings (floating latest, exactly what a new user gets) on a
# machine with no xlings state, from `quick_install.ps1` through the mainstream
# feature set. It does NOT test the code in the working tree — see
# xlings-ci-windows.yml for that.
#
#   usage: pwsh -File tests/e2e/fresh-install/smoke.ps1 -Suite <core|gcc|llvm>
#
# Note the `gcc` suite cannot test a version SWITCH on Windows: the package
# index ships exactly one Windows gcc (15.1.0, via mingw64). It asserts group
# registration and mutual consistency instead. Real group switching is covered
# by the Linux and CentOS 7 legs.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('core', 'gcc', 'llvm', 'luban-host', 'luban-wsl2-agent')]
    [string]$Suite
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'lib.ps1')

# ── Versions under test ───────────────────────────────────────────────
# Pinned rather than `latest` so an assertion can name an exact expected
# string. Two distinct versions per package, because the switch assertions are
# differential: one version alone would pass even if `use` did nothing.
# Overridable so a failure can be re-run against other versions locally.
$QuickInstallUrl = Get-EnvOr 'QUICK_INSTALL_URL' 'https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.ps1'
$NinjaVersion    = Get-EnvOr 'NINJA_VERSION' '1.12.1'
$McppOld         = Get-EnvOr 'MCPP_OLD'      '2026.7.28.2'
$McppNew         = Get-EnvOr 'MCPP_NEW'      '2026.7.29.1'
$MingwVersion    = Get-EnvOr 'MINGW_VERSION' '13.0.0'
$LlvmOld         = Get-EnvOr 'LLVM_OLD'      '20.1.7'
$LlvmNew         = Get-EnvOr 'LLVM_NEW'      '22.1.8'

$XlingsHome = Join-Path $env:USERPROFILE '.xlings'

# ── Phase 0: bootstrap ────────────────────────────────────────────────

function Use-NewTerminalEnvironment {
    $machine = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $user = [Environment]::GetEnvironmentVariable('Path', 'User')
    $env:PATH = (@($machine, $user) | Where-Object { $_ }) -join ';'
    $env:XLINGS_HOME = [Environment]::GetEnvironmentVariable('XLINGS_HOME', 'User')
    Write-Log "PATH (machine + user): $env:PATH"
    Write-Log "XLINGS_HOME (user): $env:XLINGS_HOME"
}

function Invoke-Bootstrap {
    Write-Section 'Bootstrap - quick_install on a cold machine'

    if (Test-Path $XlingsHome) {
        Fail "not a fresh environment: $XlingsHome already exists"
    }

    # No version argument: resolve to the newest release, which is the whole
    # point - this is the command printed in the README.
    #
    # ErrorActionPreference is relaxed to 'Continue' for exactly this call so
    # the installer runs under the same conditions a user gets from a bare
    # `irm ... | iex`. Under 'Stop' any non-terminating Write-Error inside the
    # installer would abort the run and report a failure the user would never
    # actually see.
    Write-Log "$ irm $QuickInstallUrl | iex"
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { Invoke-RestMethod $QuickInstallUrl | Invoke-Expression }
    finally { $ErrorActionPreference = $prevEap }

    $shim = Join-Path $XlingsHome 'subos\current\bin\xlings.exe'
    if (-not (Test-Path $shim)) {
        Fail "quick_install left no xlings shim at $shim - the published release is unusable"
    }

    # The environment a new terminal gets: the machine's and the user's PATH
    # and XLINGS_HOME as the installer left them in the registry -- what cmd,
    # Git Bash and a PowerShell that runs no profile have. Nothing added by
    # hand, so a command reachable only through the profile hook is not
    # reachable here either.
    Use-NewTerminalEnvironment

    if (-not (Get-Command xlings -ErrorAction SilentlyContinue)) {
        Fail 'xlings is not on the PATH a new terminal gets after quick_install'
    }
    Write-Ok "xlings $(Get-ToolVersion xlings) installed at $XlingsHome"

    # Runners reach github.com but not the gitee/gitcode endpoints, so force
    # GLOBAL rather than letting region detection guess.
    Invoke-Step 'config mirror' @('xlings', 'config', '--mirror', 'GLOBAL')
    # The release archive carries an index snapshot frozen at build time;
    # refresh it so recently added package versions resolve.
    Invoke-Step 'index update'  @('xlings', 'update')

    Invoke-IndexOverlay
}

# Invoke-IndexOverlay — swap in a candidate xim-pkgindex, if one was requested.
#
# Recipe bugs are only ever caught on a real install, and a recipe fix
# therefore cannot be validated until it is already published. This lets an
# unmerged xim-pkgindex branch be run through the whole suite before it lands.
# Only pkgs/ is replaced; the rest of the directory is metadata the fetch wrote.
function Invoke-IndexOverlay {
    $ref = Get-EnvOr 'XIM_PKGINDEX_REF' ''
    if (-not $ref) { return }

    Write-Section "Index override - xim-pkgindex@$ref"
    $dst = Join-Path $XlingsHome 'data\xim-pkgindex'
    if (-not (Test-Path (Join-Path $dst 'pkgs'))) {
        Fail "no published index at $dst\pkgs to override"
    }

    $tmp = New-TempDir
    Invoke-Step "clone xim-pkgindex@$ref" @(
        'git', 'clone', '-q', '--depth', '1', '--branch', $ref,
        'https://github.com/openxlings/xim-pkgindex.git', (Join-Path $tmp 'idx')
    )

    Remove-Item -Recurse -Force (Join-Path $dst 'pkgs')
    Copy-Item -Recurse -Force (Join-Path $tmp 'idx\pkgs') (Join-Path $dst 'pkgs')
    # The catalog is the published index's, keyed on its version: kept, it
    # does not know a package the branch adds, and the miss refreshes the
    # index -- replacing these pkgs/ with the published ones again. Rebuilt
    # (smoke.sh's overlay_index does the same).
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $dst '.xlings-index-cache.json')
    Write-Ok "pkgs/ replaced from xim-pkgindex@$ref"
}

# ── core: lifecycle + multi-version switch on mcpp ────────────────────

function Invoke-SuiteCore {
    Write-Section 'Discovery - search on a cold index'
    $global:LASTEXITCODE = 0
    $out = (xlings search mcpp 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) { Fail "xlings search mcpp exited $LASTEXITCODE" }
    if ($out -notlike '*mcpp*') { Fail "xlings search mcpp did not mention mcpp:`n$out" }
    Write-Ok 'search found mcpp'

    Write-Section 'Install and run - ninja'
    # ninja is the install-and-run probe: tiny, self-contained, and present on
    # every platform in the matrix, so a failure here is xlings's, not the
    # package's.
    Invoke-Step 'install ninja' @('xlings', 'install', "ninja@$NinjaVersion", '-y', '-g')
    Assert-ToolVersion ninja $NinjaVersion

    Write-Section 'Multi-version switch - mcpp'
    Invoke-Step "install mcpp $McppOld" @('xlings', 'install', "mcpp@$McppOld", '-y', '-g')
    Invoke-Step "install mcpp $McppNew" @('xlings', 'install', "mcpp@$McppNew", '-y', '-g')
    # Two switches, two distinct versions: a `use` that silently no-ops fails
    # one of them no matter which version happened to be active.
    Assert-Switch mcpp $McppOld @('mcpp')
    Assert-Switch mcpp $McppNew @('mcpp')

    Write-Section 'Inventory - list'
    $global:LASTEXITCODE = 0
    $out = (xlings list 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) { Fail "xlings list exited $LASTEXITCODE" }
    if ($out -notlike '*ninja*') { Fail "xlings list omits ninja:`n$out" }
    if ($out -notlike '*mcpp*')  { Fail "xlings list omits mcpp:`n$out" }
    Write-Ok 'list reports ninja and mcpp'

    Write-Section 'Project mode - .xlings.json workspace'
    $proj = New-TempDir
    Write-TextFile (Join-Path $proj '.xlings.json') @"
{
  "mirror": "GLOBAL",
  "workspace": {
    "ninja": "$NinjaVersion"
  }
}
"@

    Push-Location $proj
    try { Invoke-Step 'project install' @('xlings', 'install', '-y') }
    finally { Pop-Location }

    $projShim = Join-Path $proj '.xlings\subos\_\bin\ninja.exe'
    if (-not (Test-Path $projShim)) {
        Fail "project install produced no project-local shim at $projShim"
    }
    $got = Get-VersionFrom ((& $projShim --version 2>&1) | Out-String)
    if ($got -ne $NinjaVersion) {
        Fail "project-local ninja shim reports $got, expected $NinjaVersion"
    }
    Write-Ok "project-local shim resolves ninja $got"

    Write-Section 'Routing survives a project-scope install'
    # Named, so this cell fails with a CAUSE rather than a generic doctor exit
    # code. Every `fresh (core)` cell was red from 2026-09-03 to 2026-09-20
    # because a project-scope install rebuilt the GLOBAL shim table from a
    # workspace it had read out of the project's subos - empty - and removed
    # everything the project did not itself declare (#582, #604). `ninja`
    # survived because the project declares it; `mcpp` did not.
    $mcppShim = Join-Path $XlingsHome 'subos\default\bin\mcpp.exe'
    if (-not (Test-Path $mcppShim)) {
        $binNow = (Get-ChildItem (Join-Path $XlingsHome 'subos\default\bin') -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name) -join ' '
        Fail "the project install removed the globally-installed mcpp shim:`n  expected: $mcppShim`n  bin now:  $binNow"
    }
    Write-Ok 'globally-installed shims survived the project install'

    Write-Section 'Self-management - doctor'
    Invoke-Step 'self doctor' @('xlings', 'self', 'doctor')

    Write-Section 'Teardown - self uninstall'
    Invoke-Step 'self uninstall' @('xlings', 'self', 'uninstall', '-y')
    if (Test-Path $XlingsHome) { Fail "self uninstall left $XlingsHome behind" }
    Write-Ok "self uninstall removed $XlingsHome"
}

# ── gcc: group registration (no switch available on Windows) ──────────

function Invoke-SuiteGcc {
    # `mingw-w64`, NOT `gcc`. On Windows gcc.lua registers nothing — its
    # config() returns early with "config in mingw-w64.lua", and its lone
    # windows entry declares no payload. mingw-w64.lua is what actually
    # registers the gcc/g++/c++ shims, so that is the package a Windows user
    # installs to get a C++ compiler.
    Write-Section "Install mingw-w64 $MingwVersion (provides gcc/g++/c++)"
    Invoke-Step "install mingw-w64 $MingwVersion" @('xlings', 'install', "mingw-w64@$MingwVersion", '-y', '-g')

    Write-Section 'Release group - gcc/g++/c++ must agree'
    # Only one mingw-w64 version exists in the index, so there is nothing to
    # switch BETWEEN — hence consistency rather than a switch. A registration
    # that wires up `gcc` but leaves `g++` pointing elsewhere is the same
    # defect the Linux switch test catches.
    Assert-GroupConsistent 'mingw-w64' @('gcc', 'g++', 'c++')

    Write-Section 'The toolchain compiles and runs'
    $work = New-TempDir
    Write-TextFile (Join-Path $work 'hello.cpp') @'
#include <iostream>
#include <string>
#include <vector>
int main() {
    std::vector<std::string> parts{"fresh", "install", "ok"};
    for (const auto& p : parts) std::cout << p << ' ';
    std::cout << '\n';
}
'@

    Push-Location $work
    try { Invoke-Step 'g++ compile' @('g++', '-std=c++20', 'hello.cpp', '-o', 'hello.exe') }
    finally { Pop-Location }
    Assert-Runs "mingw-w64 $MingwVersion g++ binary" (Join-Path $work 'hello.exe') 'fresh install ok'
}

# ── llvm: version switch ──────────────────────────────────────────────

function Invoke-SuiteLlvm {
    Write-Section 'Install two llvm versions'
    Invoke-Step "install llvm $LlvmOld" @('xlings', 'install', "llvm@$LlvmOld", '-y', '-g')
    Invoke-Step "install llvm $LlvmNew" @('xlings', 'install', "llvm@$LlvmNew", '-y', '-g')

    Write-Section 'Version switch - clang/clang++ must move together'
    Assert-Switch llvm $LlvmOld @('clang', 'clang++')
    Assert-Switch llvm $LlvmNew @('clang', 'clang++')

    Write-Section 'The switched toolchain compiles and runs'
    # C, not C++, on purpose: this asserts the compiler driver and its runtime
    # work end to end without also betting on the C++ standard library wiring,
    # which is a separate concern from the version switch under test here.
    $work = New-TempDir
    Write-TextFile (Join-Path $work 'hello.c') @'
#include <stdio.h>
int main(void) { printf("fresh install ok\n"); return 0; }
'@

    Push-Location $work
    try { Invoke-Step 'clang compile' @('clang', 'hello.c', '-o', 'hello.exe') }
    finally { Pop-Location }
    Assert-Runs "clang $LlvmNew binary" (Join-Path $work 'hello.exe') 'fresh install ok'
}

# ── entry point ───────────────────────────────────────────────────────

Write-Host "+- fresh-install: $Suite suite on Windows $env:PROCESSOR_ARCHITECTURE" -ForegroundColor Yellow

Invoke-Bootstrap
# ── luban-host: what a computer that cannot run Luban systems says ────

# A command that must fail, saying why: not a crash, not silence.
function Assert-Refuses {
    param([string]$Desc, [string[]]$Command)
    Write-Log "$ $($Command -join ' ')"
    $exe = $Command[0]
    $rest = @()
    if ($Command.Count -gt 1) { $rest = $Command[1..($Command.Count - 1)] }
    $out = (& $exe @rest 2>&1 | Out-String)
    $code = $LASTEXITCODE
    Write-Host $out
    if ($code -eq 0) { Fail "${Desc}: '$($Command -join ' ')' succeeded" }
    if ($code -ge 128 -or $code -lt 0) { Fail "${Desc}: '$($Command -join ' ')' died (exit $code)" }
    if ([string]::IsNullOrWhiteSpace($out)) { Fail "${Desc}: '$($Command -join ' ')' failed without a word" }
    Write-Ok $Desc
}

function Invoke-SuiteLubanHost {
    # luban is a package (xim:luban): installed, its command is in the routing
    # table -- subos\current\bin, the directory the installer put on the
    # user's PATH -- not only in <home>\bin, which only the profile adds.
    Write-Section 'luban: installed as a package, on the PATH of a new terminal'
    Invoke-Step 'install luban' @('xlings', 'install', 'luban', '-y')
    $luban = Get-Command luban -ErrorAction SilentlyContinue
    if (-not $luban) { Fail 'luban is not on the PATH a new terminal gets after xlings install luban' }
    $want = Join-Path $XlingsHome 'subos\current\bin\luban.exe'
    if ($luban.Source -ne $want) { Fail "luban resolves to $($luban.Source), not the routing table's $want" }
    Write-Ok "luban at $($luban.Source)"
    $lv = Get-ToolVersion luban
    $xv = Get-ToolVersion xlings
    if ($lv -ne $xv) { Fail "luban ${lv} beside xlings ${xv}: xim:luban's latest is not the release's" }
    Write-Ok "luban $lv, the version of xlings"

    Write-Section 'luban on Windows: what this computer can do'
    Invoke-Step 'version' @('luban', '--version')
    $overview = (& luban 2>&1 | Out-String)
    Write-Host $overview
    if ($overview -notmatch 'Luban OS') { Fail "the overview does not say Luban OS" }
    Write-Ok 'the overview answers'
    # Ready or not, it answers (exit 1 is "not ready", with what to do).
    $status = (& luban status 2>&1 | Out-String)
    Write-Host $status
    if ($status -notmatch 'ready') { Fail "luban status did not say whether this host is ready" }
    Write-Ok 'the host status answers'
    # With WSL 2 (a runner may have it), a system is made in the Luban host
    # machine and used; without it, refused with what to do.
    if ($status -match 'sandbox\s+ready') {
        Invoke-Step 'a Luban system in the Luban host machine' @('luban', 'new', 'box', '--edition', 'tiny', '-y')
        $uname = (& luban run box -- uname -s 2>&1 | Out-String)
        if ($LASTEXITCODE -ne 0 -or $uname -notmatch 'Linux') { Fail "a command did not run in the system: $uname" }
        Write-Ok 'a command ran in it'
        Invoke-Step 'removed' @('luban', 'rm', 'box', '-y')
    } else {
        Assert-Refuses 'a Luban system is not made here without WSL2' @('luban', 'new', 'box', '--edition', 'tiny')
    }
    # The window: published for Windows from 2026.10.15.1 (part 4 §8.2) --
    # installed and answering; before that, refused (the latest a fresh
    # install meets decides which).
    $app = (& xlings install luban-os -y 2>&1 | Out-String)
    if ($LASTEXITCODE -eq 0) {
        $v = (& luban-os --version 2>&1 | Out-String)
        if ($v -notmatch 'luban-os|Luban OS') { Fail "luban-os was installed but does not answer --version: $v" }
        Write-Ok 'the Luban OS window is installed'
    } else {
        if ($app -notmatch 'windows|platform|not (published|available)') { Fail "luban-os was refused without saying why: $app" }
        Write-Ok 'the window is not published for this platform yet'
    }
}

# ── luban-wsl2-agent: the agent workspace in the Luban host machine (#724) ──
# Its packages' hooks run in the host machine: bun's started a program it
# downloaded, which has no loader there; and a failure came back as "no error
# detail". Made from the published release and index, used, removed.
function Invoke-SuiteLubanWsl2Agent {
    Write-Section 'luban: the agent workspace in the Luban host machine (WSL 2)'
    Invoke-Step 'install luban' @('xlings', 'install', 'luban', '-y')
    $status = (& luban status 2>&1 | Out-String)
    Write-Host $status
    if ($status -notmatch 'sandbox\s+ready') { Fail "this runner's WSL 2 is not ready for a Luban system: $status" }
    Invoke-Step 'luban new agent --edition agent-workspace' @('luban', 'new', 'agent', '--edition', 'agent-workspace', '-y')
    # The edition's network is only a proxy (net=proxy), which a person names
    # once; bun --version uses none, so one that answers nothing will do.
    Invoke-Step 'luban config agent --proxy' @('luban', 'config', 'agent', '--proxy', 'socks5h://127.0.0.1:9')
    $bun = (& luban run agent -- bun --version 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0 -or $bun -notmatch '\d+\.\d+\.\d+') { Fail "bun does not run in the agent workspace: $bun" }
    Write-Ok "bun $($bun.Trim()) in the agent workspace"
    $status = (& luban status 2>&1 | Out-String)
    Write-Host $status
    if ($status -notmatch "its xlings $([regex]::Escape((Get-ToolVersion xlings)))") { Fail "luban status does not name the host machine's xlings as this release" }
    Write-Ok 'the host machine runs this release'
    Invoke-Step 'removed' @('luban', 'rm', 'agent', '-y')
}

switch ($Suite) {
    'luban-wsl2-agent' { Invoke-SuiteLubanWsl2Agent }
    'luban-host' { Invoke-SuiteLubanHost }
    'core' { Invoke-SuiteCore }
    'gcc'  { Invoke-SuiteGcc }
    'llvm' { Invoke-SuiteLlvm }
}

Write-Section "PASS - $Suite suite"

# Land an explicit success: this script checks for exit codes it expects to be
# non-zero, and `pwsh -command ". script.ps1"` returns whatever $LASTEXITCODE
# happens to hold as the step's exit code -- turning a passing test into a red
# job with "PASS" printed right above the failure.
exit 0
