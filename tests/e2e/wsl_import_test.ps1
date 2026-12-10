# EXPORT-WSL (design part 2 §13): the tarball a Linux build exported (`subos export --tar`, the
# luban-tiny root of the distro job) imports with `wsl --import` on WSL 2, and the imported root is
# the edition: its os-release says luban/tiny and its xlings runs. CI-only (the wsl-import job of
# xlings-ci-linux.yml, on a Windows runner with WSL 2): mtest.toml's program `wsl/wsl_import`.
#
#   LUBAN_TINY_TAR  the exported tarball
$ErrorActionPreference = 'Stop'
$env:WSL_UTF8 = '1'
$tar = $env:LUBAN_TINY_TAR
if (-not $tar -or -not (Test-Path $tar)) { throw "no tarball from the distro job (LUBAN_TINY_TAR)" }
$dir = Join-Path $env:RUNNER_TEMP 'luban-wsl'
New-Item -ItemType Directory -Force $dir | Out-Null
wsl --import luban $dir $tar --version 2
if ($LASTEXITCODE -ne 0) { throw "wsl --import failed" }
# --exec: the command line goes to /bin/sh as argv, not through the distribution's default shell,
# which expanded $ID before the root's os-release was read.
$out = (wsl -d luban --exec /bin/sh -c '. /etc/os-release; echo "os=$ID/$VARIANT_ID"; xlings --version') -join "`n"
$out
if (-not ($out -match "os=luban/tiny")) { throw "not luban tiny: $out" }
if (-not ($out -match "(?m)^xlings ")) { throw "no xlings: $out" }
exit 0
