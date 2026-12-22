# The install-script path on Windows (design 2026-12-16 V79, QUICK-INSTALL-BUNDLE): quick_install.ps1
# unpacks the bundle with tar.exe and runs its host door's `self install`; the home works after
# the temporary unpack is gone.
param(
    [Parameter(Mandatory=$true)][string]$Bundle,
    [Parameter(Mandatory=$true)][string]$Sidecar
)
$ErrorActionPreference = "Stop"

$line = (Get-Content -Raw $Sidecar).Trim()
if ($line -notmatch '^(?<hash>[0-9a-fA-F]{64})(?:\s+\*?\S+)?$') { throw "malformed sidecar" }
if ((Get-FileHash -Algorithm SHA256 $Bundle).Hash -ne $Matches.hash) { throw "checksum mismatch" }

$name = Split-Path -Leaf $Bundle
if ($name -notmatch '^xlings-(?<version>.+)-openkal-bundle\.tar\.gz$') { throw "bundle name has no version: $name" }
$version = $Matches.version
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$script = Join-Path $root "tools\other\quick_install.ps1"

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("xlings-cb-" + [System.Guid]::NewGuid().ToString("N"))
$serve = Join-Path $work "serve"
$fakeHome = Join-Path $work "fakehome"
# The installer runs without XLINGS_HOME, as a first user does: it installs into $env:USERPROFILE\.xlings.
$homeDir = Join-Path $fakeHome ".xlings"
New-Item -ItemType Directory -Force -Path $serve, $fakeHome | Out-Null
Copy-Item $Bundle (Join-Path $serve $name)
Copy-Item $Sidecar (Join-Path $serve "$name.sha256")

$port = 24000 + (Get-Random -Maximum 12000)
$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add("http://127.0.0.1:$port/")
$listener.Start()
$serveScript = {
    param($listener, $serve)
    while ($listener.IsListening) {
        try { $context = $listener.GetContext() } catch { break }
        try {
            $asset = [System.IO.Path]::GetFileName($context.Request.Url.LocalPath)
            $path = Join-Path $serve $asset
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

try {
    Remove-Item Env:XLINGS_HOME -ErrorAction SilentlyContinue
    $env:USERPROFILE = $fakeHome
    $env:HOME = $fakeHome
    $env:XLINGS_NON_INTERACTIVE = "1"
    $env:NO_COLOR = "1"
    $env:XLINGS_INSTALL_MIRROR = "GLOBAL"
    $env:XLINGS_BASE_URL = "http://127.0.0.1:$port"
    $output = & powershell -NoLogo -NonInteractive -ExecutionPolicy Bypass -File $script $version 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Host $output
        throw "quick_install.ps1 failed with exit code $LASTEXITCODE"
    }
    if ($output -match "initializing package sub-indexes") {
        Write-Host $output
        throw "the cold install fetched sub-indexes instead of using the bundle snapshot"
    }
    $entry = Join-Path $homeDir "bin\xlings.exe"
    if (-not (Test-Path $entry)) {
        Write-Host $output
        throw "no home entry at $entry"
    }
    $env:XLINGS_HOME = $homeDir
    $versionOut = & $entry --version 2>&1 | Out-String
    Write-Host $versionOut.Trim()
    if ($LASTEXITCODE -ne 0 -or $versionOut -notmatch ('^xlings ' + [regex]::Escape($version))) {
        throw "the installed entry answered: $versionOut"
    }
    & $entry self doctor
    if ($LASTEXITCODE -ne 0) { throw "self doctor reports a defect in the home quick_install made" }
    Remove-Item Env:XLINGS_HOME -ErrorAction SilentlyContinue
    if (Test-Path (Join-Path $homeDir "libexec")) { throw "the bundle's libexec was copied into the home" }
    $arm = $env:PROCESSOR_ARCHITECTURE -eq "ARM64" -or $env:PROCESSOR_ARCHITEW6432 -eq "ARM64"
    $arch = if ($arm) { "aarch64" } else { "x86_64" }
    $image = Join-Path $homeDir "data\xpkgs\xim-x-xlings\$version\lib\$arch\xlings.oke"
    if (-not (Test-Path $image)) { throw "the xlings image is not in the home's store" }
    # The home's entry is the machine's own door (on ARM64 the bundle's x86_64 bin\xlings.exe
    # hands the install to the ARM64 door, which places itself): its PE machine field.
    $bytes = [System.IO.File]::ReadAllBytes($entry)
    $pe = [System.BitConverter]::ToInt32($bytes, 0x3C)
    $machine = [System.BitConverter]::ToUInt16($bytes, $pe + 4)
    $want = if ($arm) { 0xAA64 } else { 0x8664 }
    if ($machine -ne $want) { throw ("the home's entry is a program of machine 0x{0:X4}, not 0x{1:X4}" -f $machine, $want) }
    foreach ($theme in @("mono", "high-contrast", "indigo")) {
        if (-not (Test-Path (Join-Path $homeDir "config\themes\$theme.json"))) { throw "shipped theme $theme.json is missing" }
    }
    if (-not (Test-Path (Join-Path $homeDir "data\xim-pkgindex\pkgs"))) { throw "the bundled index snapshot is missing" }
    Write-Host "candidate-bundle: ok ($name)"
} finally {
    $listener.Stop()
    $listener.Close()
    if ($serveJob) { Remove-Job -Job $serveJob -Force -ErrorAction SilentlyContinue }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
exit 0
