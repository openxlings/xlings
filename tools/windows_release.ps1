# Build a bootstrap xlings package for Windows x86_64.
#
# Directory layout:
#   xlings-<ver>-windows-x86_64/
#   ├── .xlings.json
#   ├── data/xim-pkgindex/        # bundled index snapshot
#   └── bin/
#       └── xlings.exe
#
# Remaining runtime directories are created lazily by `xlings self init`.
#
# Output:  build/xlings-<ver>-windows-x86_64.zip
# Usage:   pwsh ./tools/windows_release.ps1

$ErrorActionPreference = "Stop"

$SCRIPT_DIR = Split-Path -Parent $MyInvocation.MyCommand.Path
$PROJECT_DIR = (Resolve-Path "$SCRIPT_DIR\..").Path

$VERSION = (Select-String -Path "$PROJECT_DIR\libxlings\src\core\config.cppm" -Pattern 'VERSION = "([^"]*)"' |
  ForEach-Object { $_.Matches[0].Groups[1].Value } | Select-Object -First 1)
if (-not $VERSION) { $VERSION = "0.2.0" }

$ARCH = "x86_64"
$PKG_NAME = "xlings-$VERSION-windows-$ARCH"
$OUT_DIR = "$PROJECT_DIR\build\$PKG_NAME"

function Info($msg)  { Write-Host "[release] $msg" }
function Fail($msg)  { Write-Error "[release] FAIL: $msg"; exit 1 }

Set-Location $PROJECT_DIR

# -- 1. Build C++ ------------------------------------------------
Info "Version: $VERSION  |  Arch: $ARCH"
Info "Building C++ binary..."
$MCPP_BIN = if ($env:MCPP_BIN) { $env:MCPP_BIN } else { "mcpp" }
if (-not (Get-Command $MCPP_BIN -ErrorAction SilentlyContinue)) {
  Fail "mcpp not found; run xlings install first"
}
# Keep the Windows release build aligned with the CI unit build. The optional
# fingerprint mode currently exits non-zero on windows-latest before diagnostics
# are emitted, while the normal incremental build path is the supported path.
$mcppArgs = @("build", "--profile", "dist")
if ($env:MCPP_TARGET) { $mcppArgs += @("--target", $env:MCPP_TARGET) }
& $MCPP_BIN @mcppArgs
if ($LASTEXITCODE -ne 0) { Fail "mcpp build failed" }

# NEWEST by mtime, not first by path: the fingerprint directory name is a
# hash, and a job that ran `mcpp build` (dev) before this script has two
# xlings.exe under target\ -- sorting by path packages whichever hash sorts
# first (the same defect tools/macos_release.sh records). The dist build
# above is the most recent write.
$BIN_FILE = Get-ChildItem "$PROJECT_DIR\target" -Recurse -Filter "xlings.exe" |
  Where-Object { $_.FullName -match "[\\/]+bin[\\/]+xlings\.exe$" } |
  Sort-Object LastWriteTime -Descending |
  Select-Object -First 1
if (-not $BIN_FILE) { Fail "C++ binary not found under target\*\bin\xlings.exe" }
$BIN_SRC = $BIN_FILE.FullName
Info "Packaging $BIN_SRC ($($BIN_FILE.Length) bytes)"

# dist-profile gate, checked on the artifact rather than the build command: a
# dev build (-O0 -g) passes every functional check below -- it just unpacks,
# runs, and dispatches shims an order of magnitude slower. dist links with
# debug=false, so no PDB is produced beside the exe; one there reads as a
# profile fallback to dev.
$pdbPath = [System.IO.Path]::ChangeExtension($BIN_SRC, ".pdb")
if (Test-Path $pdbPath) {
  Fail "release artifact must be dist profile (-O3 + stripped); found $pdbPath — if you see this, the build profile fell back to dev (-O0 -g)"
}
$binSize = (Get-Item $BIN_SRC).Length
if ($binSize -gt 80MB) {
  Fail "binary is $binSize bytes (> 80 MB) — release artifact must be dist profile (-O3 + stripped, expect ~15-30 MB); a dev-profile (-O0 -g) build is ~127 MB. If you see this, the build profile fell back to dev"
}
Info "OK: binary is dist profile (-O3 + stripped)"

# -- 2. Assemble package -----------------------------------------
Info "Assembling $OUT_DIR ..."
if (Test-Path $OUT_DIR) { Remove-Item -Recurse -Force $OUT_DIR }

$dirs = @(
  "$OUT_DIR\bin"
)
foreach ($d in $dirs) { New-Item -ItemType Directory -Force -Path $d | Out-Null }

Copy-Item $BIN_SRC "$OUT_DIR\bin\"

# Release packages default to GLOBAL. Users can switch mirror locally after
# install, and CI also keeps GLOBAL for github.com endpoints.
$MIRROR = if ($env:XLINGS_RELEASE_MIRROR) { $env:XLINGS_RELEASE_MIRROR } else { "GLOBAL" }
if ($MIRROR -eq "CN") {
  $RES_SERVER_URL = "https://gitcode.com/xlings-res"
  $INDEX_REPO_URL = "https://gitee.com/sunrisepeak/xim-pkgindex.git"
  $REPO_URL = "https://gitee.com/sunrisepeak/xlings.git"
} else {
  $RES_SERVER_URL = "https://github.com/xlings-res"
  $INDEX_REPO_URL = "https://github.com/openxlings/xim-pkgindex.git"
  $REPO_URL = "https://github.com/openxlings/xlings.git"
}

$configSrc = "$PROJECT_DIR\config\xlings.json"
if (Test-Path $configSrc) {
  $base = Get-Content $configSrc -Raw | ConvertFrom-Json
  $base | Add-Member -NotePropertyName "version" -NotePropertyValue $VERSION -Force
  $base | Add-Member -NotePropertyName "mirror" -NotePropertyValue $MIRROR -Force
  $base | Add-Member -NotePropertyName "activeSubos" -NotePropertyValue "default" -Force
  $base | Add-Member -NotePropertyName "subos" -NotePropertyValue @{default=@{dir=""}} -Force
  if (-not $base.xim) { $base | Add-Member -NotePropertyName "xim" -NotePropertyValue @{} -Force }
  $base.xim | Add-Member -NotePropertyName "res-server" -NotePropertyValue $RES_SERVER_URL -Force
  $base.xim | Add-Member -NotePropertyName "index-repo" -NotePropertyValue $INDEX_REPO_URL -Force
  $base | Add-Member -NotePropertyName "repo" -NotePropertyValue $REPO_URL -Force
  $base | ConvertTo-Json -Depth 10 -Compress | Set-Content "$OUT_DIR\.xlings.json" -Encoding UTF8
} else {
  @"
{"activeSubos":"default","subos":{"default":{"dir":""}},"version":"$VERSION","need_update":false,"mirror":"$MIRROR","xim":{"mirrors":{"index-repo":{"GLOBAL":"https://github.com/openxlings/xim-pkgindex.git","CN":"https://gitee.com/sunrisepeak/xim-pkgindex.git"},"res-server":{"GLOBAL":"https://github.com/xlings-res","CN":"https://gitcode.com/xlings-res"}},"res-server":"$RES_SERVER_URL","index-repo":"$INDEX_REPO_URL"},"repo":"$REPO_URL"}
"@ | Set-Content "$OUT_DIR\.xlings.json" -Encoding UTF8
}

& "$PROJECT_DIR\tools\package_xim_index.ps1" -OutDir $OUT_DIR

Info "Package assembled: $OUT_DIR"

# -- 4. Verification ---------------------------------------------
Info "=== Verification ==="

$requiredBins = @("bin\xlings.exe")
foreach ($f in $requiredBins) {
  if (-not (Test-Path "$OUT_DIR\$f")) { Fail "$f is missing" }
}
Info "OK: all binaries present"

if (-not (Test-Path "$OUT_DIR\.xlings.json")) { Fail ".xlings.json missing" }
Info "OK: .xlings.json present"

if (-not (Test-Path "$OUT_DIR\data\xim-pkgindex\pkgs")) { Fail "bundled xim-pkgindex missing" }
if (-not (Test-Path "$OUT_DIR\data\xim-pkgindex\pkgs\p\patchelf.lua")) { Fail "bundled xim-pkgindex missing patchelf" }
Info "OK: bundled xim-pkgindex snapshot present"

$env:XLINGS_HOME = $OUT_DIR
$env:PATH = "$OUT_DIR\bin;$env:PATH"

$helpOut = & "$OUT_DIR\bin\xlings.exe" -h 2>&1 | Out-String
if ($helpOut -notmatch "subos") { Fail "xlings -h missing 'subos' command" }
Info "OK: xlings -h shows subos/self commands"

# Shipped example themes, copied as DATA -- see tools/linux_release.sh for why
# they are no longer C++ string literals written out by `self init`.
$themeSrc = "$PROJECT_DIR\config\themes"
if (-not (Test-Path $themeSrc)) { Fail "config/themes missing from the source tree" }
New-Item -ItemType Directory -Force -Path "$OUT_DIR\config\themes" | Out-Null
Copy-Item "$themeSrc\*.json" "$OUT_DIR\config\themes\" -Force

$initOut = & "$OUT_DIR\bin\xlings.exe" self init 2>&1 | Out-String
if ($LASTEXITCODE -ne 0) { Fail "xlings self init failed" }
if ($initOut -notmatch "the home is ready") { Fail "self init output missing success marker" }
$requiredRuntimeDirs = @(
  "data\xpkgs",
  "data\runtimedir",
  "data\xim-index-repos",
  "data\local-indexrepo",
  "subos\default\bin",
  "subos\default\lib",
  "subos\default\usr",
  "subos\default\generations",
  "config\shell"
)
foreach ($d in $requiredRuntimeDirs) {
  if (-not (Test-Path "$OUT_DIR\$d")) { Fail "directory $d missing after self init" }
}
if (-not (Test-Path "$OUT_DIR\subos\current")) { Fail "subos\current junction missing after self init" }
if (-not (Test-Path "$OUT_DIR\subos\default\bin\xlings.exe")) { Fail "subos/default/bin/xlings.exe missing after self init" }
# Assert the themes are IN the artifact. A plain copy fails by producing fewer
# files, not by erroring, and there was no check here at all before.
foreach ($t in @("mono", "high-contrast", "indigo")) {
  $tp = "$OUT_DIR\config\themes\$t.json"
  if (-not (Test-Path $tp)) { Fail "config/themes/$t.json missing from the package" }
  try { Get-Content $tp -Raw | ConvertFrom-Json | Out-Null }
  catch { Fail "config/themes/$t.json is not valid JSON" }
}
Info "OK: shipped themes present and parseable"

Info "OK: self init materialized bootstrap home"

# -- 4g. No index cache: it records this machine's absolute paths --
# Derived (rebuilt on first use) and naming every recipe by its path HERE;
# shipped, `self install` copied it into users' homes (see linux_release.sh).
Get-ChildItem -Path $OUT_DIR -Recurse -Force -Filter ".xlings-index-cache.json" | Remove-Item -Force
if (Get-ChildItem -Path $OUT_DIR -Recurse -Force -Filter ".xlings-index-cache.json") {
  throw "an index cache is still in the package"
}
Info "OK: no index cache in the package"

# -- 4h. Single-file entry: the carried image, snapshot and entry --
#
# The archive's bin\xlings.exe is the native entry with this architecture's ok image, the initial
# home files and the contentless entry in its carried section (design 2026-12-14 E9, N3). It
# bootstraps a cold home on first run and needs no external runner.
Info "Building single-file entry (carried ok image, snapshot and entry)..."
$sfPy = if (Get-Command python -ErrorAction SilentlyContinue) { "python" } else { "python3" }
$sfArgs = @(
  "$PROJECT_DIR\tools\ci\build_single_file.py",
  "--project-dir", $PROJECT_DIR,
  "--template", $OUT_DIR,
  "--out", "$OUT_DIR\bin\xlings.exe",
  "--arch", $ARCH,
  "--version", $VERSION
)
if ($env:MCPP_TARGET) { $sfArgs += @("--target", $env:MCPP_TARGET) }
& $sfPy @sfArgs
if ($LASTEXITCODE -ne 0) { Fail "single-file build failed" }
if (-not (Test-Path "$OUT_DIR\bin\xlings.exe")) { Fail "single-file entry missing after build" }
Info "OK: single-file entry built (carried image + snapshot + contentless entry)"

if (-not $env:SKIP_RUN_VERIFY) {
  Info "Verify: single-file first run on a cold home..."
  $sfHome = "$PROJECT_DIR\build\.single_file_verify"
  if (Test-Path $sfHome) { Remove-Item -Recurse -Force $sfHome }
  New-Item -ItemType Directory -Force -Path $sfHome, "$sfHome-home" | Out-Null
  $oldHome = $env:XLINGS_HOME; $oldPg = $env:XLINGS_DATA; $oldSb = $env:XLINGS_SUBOS
  $env:XLINGS_HOME = $sfHome
  Remove-Item Env:XLINGS_DATA -ErrorAction SilentlyContinue
  Remove-Item Env:XLINGS_SUBOS -ErrorAction SilentlyContinue
  $sfOut = & "$OUT_DIR\bin\xlings.exe" --version 2>&1 | Out-String
  $sfRc = $LASTEXITCODE
  if ($sfRc -ne 0) { Fail "single-file first run failed: $sfOut" }
  if ($sfOut -notmatch "xlings $VERSION") { Fail "single-file first run answered differently: $sfOut" }
  if (Test-Path "$sfHome\.xlings-bootstrap") { Fail "single-file staging directory left behind" }
  if (-not (Test-Path "$sfHome\data\xpkgs\xim-x-xlings\$VERSION\lib\x86_64\xlings.oke")) {
    Fail "single-file first run did not install the carried image"
  }
  $docOut = & "$sfHome\bin\xlings.exe" self doctor 2>&1 | Out-String
  if ($LASTEXITCODE -ne 0) { Fail "single-file home failed self doctor: $docOut" }
  $env:XLINGS_HOME = $oldHome
  if ($oldPg) { $env:XLINGS_DATA = $oldPg }
  if ($oldSb) { $env:XLINGS_SUBOS = $oldSb }
  # A newly written executable can still be held briefly (antivirus, the
  # installer's last handle); cleanup is not the verification.
  for ($attempt = 0; $attempt -lt 10; $attempt++) {
    try {
      if (Test-Path $sfHome) { Remove-Item -Recurse -Force $sfHome -ErrorAction Stop }
      if (Test-Path "$sfHome-home") { Remove-Item -Recurse -Force "$sfHome-home" -ErrorAction Stop }
      break
    } catch {
      Start-Sleep -Milliseconds 300
    }
  }
  Info "OK: single-file first run bootstrapped a cold home"
}

# -- 5. Create archive -------------------------------------------
Info ""
Info "All checks passed. Creating release archive..."

$ARCHIVE = "$PROJECT_DIR\build\$PKG_NAME.zip"
if (Test-Path $ARCHIVE) { Remove-Item $ARCHIVE }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory(
  $OUT_DIR,
  $ARCHIVE,
  [System.IO.Compression.CompressionLevel]::Optimal,
  $true
)

Info ""
Info "Done."
Info "  Package:  $OUT_DIR"
Info "  Archive:  $ARCHIVE"
Info ""
Info "  Unpack & install:"
Info "    Expand-Archive $PKG_NAME.zip -DestinationPath ."
Info "    cd $PKG_NAME"
Info "    .\bin\xlings.exe self install"
