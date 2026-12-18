# The Windows quick installer, verified by RUNNING it.
#
# Its predecessor asserted that quick_install.ps1 CONTAINS the strings
# "Get-FileHash" and "checksum sidecar is missing or malformed" -- and it
# replaced the CI step that used to do `irm ... | iex` for real, so the path
# most Windows users take lost its executable coverage at the same moment a
# hard failure mode (a missing sidecar aborts the install) was added to it.
#
# Here the installer runs end to end against a local HTTP listener holding a
# real zip: source selection, download, checksum verification, extraction.
# Same code path a user reaches; only the host differs.
#
# What is asserted is HOW FAR IT GETS, because the checksum gate sits between
# download and extraction:
#   good sidecar     -> reaches extraction ("Extracting..."), under Windows
#                       PowerShell 5.1 and under PowerShell 7
#   tampered sidecar -> stops at the checksum, never extracts
#   missing sidecar  -> stops at the checksum, never extracts
#
# Every source is probed by the first byte of its asset, this local one too, so the
# probe runs under Windows PowerShell 5.1 here: it refused the Range header and
# every source read as "release not found" (xlings#782). Two more runs hold the
# probe's wording: a version the source does not serve is "not found" with its
# 404, and a source that does not answer is reported with its address and the
# request's own message, never as "not found".
#
# The final `self install` needs a real PE, which a test fixture cannot
# fabricate, so the run is expected to fail THERE and nowhere earlier. That is
# the line the checksum gate has to be on the correct side of.
$ErrorActionPreference = "Stop"

$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$script = Join-Path $root "tools\other\quick_install.ps1"
$version = "9999.0.0.1"

# Parses? A syntax error would otherwise surface as "all sources failed".
$null = [System.Management.Automation.Language.Parser]::ParseFile(
    $script, [ref]$null, [ref]$null)

$arch = if ([System.Environment]::Is64BitOperatingSystem) { "x86_64" } else { "x86" }
if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64" -or $env:PROCESSOR_ARCHITEW6432 -eq "ARM64") {
    $arch = "arm64"
}
if ($arch -ne "x86_64") {
    Write-Host "quick_install: no release target for windows-$arch, skipped"
    exit 0
}

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("xlings-qi-" + [System.Guid]::NewGuid().ToString("N"))
$serve = Join-Path $work "serve"
$stage = Join-Path $work "stage"
$pkg = Join-Path $stage "xlings-$version-openkal-bundle"
$fakeHome = Join-Path $work "fakehome"
New-Item -ItemType Directory -Force -Path (Join-Path $pkg "bin"), $serve, $fakeHome | Out-Null

# Enough of a bundle for the installer's own validity check to pass. Its bin/xlings.exe is
# not a runnable PE, so `self install` is expected to fail -- see the header.
[System.IO.File]::WriteAllBytes((Join-Path $pkg "bin\xlings.exe"), [byte[]]@(0x4D, 0x5A))

$archiveName = "xlings-$version-openkal-bundle.tar.gz"
$archivePath = Join-Path $serve $archiveName
$tarExe = Join-Path $env:SystemRoot "System32\tar.exe"
& $tarExe -czf $archivePath -C $stage "xlings-$version-openkal-bundle"
if ($LASTEXITCODE -ne 0) { throw "tar.exe could not stage the bundle" }
$goodHash = (Get-FileHash -Algorithm SHA256 -Path $archivePath).Hash.ToLowerInvariant()
Set-Content -Path "$archivePath.sha256" -Value "$goodHash  $archiveName" -Encoding ascii

$port = 22000 + (Get-Random -Maximum 20000)
$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add("http://127.0.0.1:$port/")
$listener.Start()

$serveScript = {
    param($listener, $serve)
    while ($listener.IsListening) {
        try { $context = $listener.GetContext() } catch { break }
        try {
            $name = [System.IO.Path]::GetFileName($context.Request.Url.LocalPath)
            $path = Join-Path $serve $name
            if (Test-Path $path) {
                $bytes = [System.IO.File]::ReadAllBytes($path)
                $context.Response.ContentLength64 = $bytes.Length
                $context.Response.OutputStream.Write($bytes, 0, $bytes.Length)
            } else {
                $context.Response.StatusCode = 404
            }
        } catch { }
        $context.Response.Close()
    }
}
$serveJob = Start-ThreadJob -ScriptBlock $serveScript -ArgumentList $listener, $serve

function Invoke-Installer {
    param(
        [string]$Shell = "powershell",
        [string]$Version = $version,
        [string]$BaseUrl = "http://127.0.0.1:$port"
    )
    $env:XLINGS_HOME = Join-Path $work "home"
    $env:USERPROFILE = $fakeHome
    $env:XLINGS_NON_INTERACTIVE = "1"
    $env:NO_COLOR = "1"
    $env:XLINGS_BASE_URL = $BaseUrl
    $output = & $Shell -NoLogo -NonInteractive -ExecutionPolicy Bypass `
        -File $script $Version 2>&1 | Out-String
    return $output
}

function Assert-StoppedAtChecksum {
    param([string]$Output, [string]$What)
    if ($Output -match "Extracting\.\.\.") {
        Write-Host $Output
        throw "$What was accepted -- extraction ran past the checksum gate"
    }
    if ($Output -notmatch "checksum|SHA256") {
        Write-Host $Output
        throw "$What did not produce a checksum diagnostic"
    }
}

try {
    # --- a good archive gets past verification and into extraction ---------
    $output = Invoke-Installer
    if ($output -notmatch "Extracting\.\.\.") {
        Write-Host $output
        throw "a valid archive never reached extraction"
    }
    if ($output -match "checksum mismatch") {
        Write-Host $output
        throw "a matching checksum was reported as a mismatch"
    }
    if ($output -match "$([char]27)\[") {
        throw "NO_COLOR=1 output still carries ANSI escapes"
    }
    $output = Invoke-Installer -Shell pwsh
    if ($output -notmatch "Extracting\.\.\.") {
        Write-Host $output
        throw "under PowerShell 7 a valid archive never reached extraction"
    }

    # --- a version the source does not serve is not found, by its 404 ------
    $output = Invoke-Installer -Version "9999.0.0.2"
    if ($output -notmatch "release '9999\.0\.0\.2' not found" -or $output -notmatch "HTTP 404") {
        Write-Host $output
        throw "a version the source does not serve was not reported as not found with its 404"
    }

    # --- a source that does not answer is not a missing release ------------
    $closed = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $closed.Start(); $closedPort = $closed.LocalEndpoint.Port; $closed.Stop()
    $output = Invoke-Installer -BaseUrl "http://127.0.0.1:$closedPort"
    if ($output -match "not found" -or $output -notmatch "127\.0\.0\.1:$closedPort/xlings-$version") {
        Write-Host $output
        throw "a source that did not answer was reported as a missing release, or without the address it asked"
    }

    # --- a tampered sidecar must stop it -----------------------------------
    $first = if ($goodHash[0] -ne '0') { '0' } else { '1' }
    $flipped = $first + $goodHash.Substring(1)
    Set-Content -Path "$archivePath.sha256" -Value "$flipped  $archiveName" -Encoding ascii
    Assert-StoppedAtChecksum -Output (Invoke-Installer) -What "a checksum mismatch"

    # --- a missing sidecar must stop it, not be skipped --------------------
    Remove-Item -Force "$archivePath.sha256"
    $output = Invoke-Installer
    if ($output -match "Extracting\.\.\.") {
        Write-Host $output
        throw "a missing sidecar was treated as 'nothing to verify'"
    }

    Write-Host "quick_install.ps1: ok (bundle unpacked under 5.1 and 7; a missing release and a silent source told apart; tampered and missing sidecars both rejected)"
} finally {
    $listener.Stop()
    $listener.Close()
    if ($serveJob) { Remove-Job -Job $serveJob -Force -ErrorAction SilentlyContinue }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}

# The last thing this script ran was an installer invocation that was SUPPOSED
# to fail, so $LASTEXITCODE is 1. A `pwsh -command ". script.ps1"` step returns
# that as its own exit code, which turns a passing test into a red job -- the
# log then reads "ok" immediately above "Process completed with exit code 1".
# Every PowerShell test here that exercises a failure path has to land its own
# exit; test_release_candidate_gate.py checks that they all do.
exit 0
