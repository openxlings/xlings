# One-line installer for xlings (Windows).
#   powershell -ExecutionPolicy Bypass -c "irm https://raw.githubusercontent.com/openxlings/xlings/main/tools/other/quick_install.ps1 | iex"
#Requires -Version 5

param(
    [string]$Version = $env:XLINGS_VERSION
)

$ErrorActionPreference = "Stop"

# --------------- helpers ---------------

$UseColor = -not $env:NO_COLOR -and -not [Console]::IsOutputRedirected
function Write-InstallLog {
    param([string]$Msg, [ConsoleColor]$Color)
    if ($script:UseColor) { Write-Host "[xlings]: $Msg" -ForegroundColor $Color }
    else { Write-Host "[xlings]: $Msg" }
}
function Log-Info  { param([string]$Msg) Write-InstallLog $Msg Green }
function Log-Warn  { param([string]$Msg) Write-InstallLog $Msg Yellow }
function Log-Error { param([string]$Msg) Write-InstallLog $Msg Red }

$OFFICIAL_REPO = "openxlings/xlings"
$RESOURCE_REPO = "xlings-res/xlings"
$GITHUB_MIRROR = $env:XLINGS_GITHUB_MIRROR
$GITHUB_API = "https://api.github.com"
$GITCODE_API = "https://api.gitcode.com/api/v5"

# --------------- banner ---------------

$banner = @"

 __   __  _      _
 \ \ / / | |    (_)
  \ V /  | |     _  _ __    __ _  ___
   > <   | |    | || '_ \  / _  |/ __|
  / . \  | |____| || | | || (_| |\__ \
 /_/ \_\ |______|_||_| |_| \__, ||___/
                            __/ |
                           |___/

repo:  https://github.com/openxlings/xlings
forum: https://forum.d2learn.org

"@
if ($UseColor) { Write-Host $banner -ForegroundColor Cyan }
else { Write-Host $banner }

# --------------- detect architecture ---------------

$arch = if ([System.Environment]::Is64BitOperatingSystem) { "x86_64" } else { "x86" }
# Windows on ARM64: the release bundle carries a door for it (2026.12.20.1), and the package's
# x86_64 bin\xlings.exe hands every call to that door.
if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64" -or $env:PROCESSOR_ARCHITEW6432 -eq "ARM64") {
    $arch = "aarch64"
}
if ($arch -ne "x86_64" -and $arch -ne "aarch64") {
    throw "Unsupported release target: windows-$arch"
}

# --------------- resolve download URL ---------------

function Invoke-JsonGet {
    param([string]$Url)

    $response = Invoke-WebRequest -Uri $Url -UseBasicParsing -UserAgent "xlings-quick-install" -ErrorAction Stop
    return $response.Content | ConvertFrom-Json
}

function Get-VersionNumber {
    param([string]$Tag)

    if (-not $Tag) { return $null }
    return (($Tag -replace '^refs/tags/', '') -replace '^v', '')
}

function Get-VersionSortKey {
    param([string]$VersionNum)

    try {
        return [version]$VersionNum
    } catch {
        return [version]"0.0"
    }
}

function Get-TagCandidates {
    param(
        [string]$RequestedVersion,
        [bool]$PreferVTag
    )

    $versionNum = Get-VersionNumber $RequestedVersion
    if (-not $versionNum) { return @() }

    if ($PreferVTag) {
        $candidates = @("v$versionNum", $versionNum)
    } else {
        $candidates = @($versionNum, "v$versionNum")
    }

    $uniqueCandidates = $candidates | Select-Object -Unique
    return $uniqueCandidates
}

function Convert-GitCodeAssetUrl {
    param([string]$Url)

    # GitCode release metadata currently reports attach browser_download_url on
    # api.gitcode.com, but direct downloads from that host return 404. The same
    # /releases/download/... path on gitcode.com redirects to file-cdn.gitcode.com.
    if ($Url -like "https://api.gitcode.com/*/releases/download/*") {
        return $Url.Replace("https://api.gitcode.com/", "https://gitcode.com/")
    }

    return $Url
}

function Get-ReleaseAsset {
    param(
        [object]$Release,
        [string]$AssetName
    )

    foreach ($asset in @($Release.assets)) {
        if ($asset.name -eq $AssetName -and $asset.browser_download_url) {
            return Convert-GitCodeAssetUrl ([string]$asset.browser_download_url)
        }
    }

    return $null
}

function Resolve-ReleaseCandidates {
    # A release source given outright: $env:XLINGS_BASE_URL serving
    # <base>/<asset>.zip and <base>/<asset>.zip.sha256, with $Version pinned so
    # there is nothing left to discover.
    #
    # This is what lets the installer be tested by RUNNING it. Everything after
    # source selection -- download, checksum verification, unpacking, `self
    # install` -- is the same code a user reaches through `irm | iex`; only the
    # host differs. The alternative is a test that greps this file for the
    # strings it expects to contain, which passes whether or not any of it works.
    if ($env:XLINGS_BASE_URL) {
        return @([pscustomobject]@{
            Name       = "Direct"
            Repo       = $null
            ApiBase    = $null
            WebBase    = $env:XLINGS_BASE_URL.TrimEnd([char[]]"/")
            PreferVTag = $false
            Direct     = $true
        })
    }

    $githubWebBase = if ($GITHUB_MIRROR) { $GITHUB_MIRROR.TrimEnd([char[]]"/") } else { "https://github.com" }

    # Probe only the two supported Windows package sources. GitCode is the
    # low-latency resource mirror for users who have trouble reaching GitHub.
    @(
        [pscustomobject]@{
            Name       = "GitHub openxlings/xlings"
            Repo       = $OFFICIAL_REPO
            ApiBase    = $GITHUB_API
            WebBase    = $githubWebBase
            PreferVTag = $true
        },
        [pscustomobject]@{
            Name       = "GitCode xlings-res/xlings"
            Repo       = $RESOURCE_REPO
            ApiBase    = $GITCODE_API
            WebBase    = "https://gitcode.com"
            PreferVTag = $false
        }
    )
}

function Get-ReleaseMetadata {
    param(
        [object]$Source,
        [string]$RequestedVersion
    )

    if ($RequestedVersion) {
        $lastError = $null
        foreach ($tag in (Get-TagCandidates -RequestedVersion $RequestedVersion -PreferVTag $Source.PreferVTag)) {
            try {
                return Invoke-JsonGet "$($Source.ApiBase)/repos/$($Source.Repo)/releases/tags/$tag"
            } catch {
                $lastError = $_.Exception.Message
            }
        }
        throw "release '$RequestedVersion' not found on $($Source.Name): $lastError"
    }

    return Invoke-JsonGet "$($Source.ApiBase)/repos/$($Source.Repo)/releases/latest"
}

function Measure-ReleaseLatency {
    param(
        [object]$Source,
        [string]$RequestedVersion
    )

    $timer = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        $release = Get-ReleaseMetadata -Source $Source -RequestedVersion $RequestedVersion
        $timer.Stop()
        return [pscustomobject]@{
            Release = $release
            ProbeMs = [int]$timer.ElapsedMilliseconds
        }
    } catch {
        $timer.Stop()
        throw $_
    }
}

# The first byte of an asset: whether the source serves it, and how fast it answers.
# Windows PowerShell 5.1 runs on .NET Framework's HttpWebRequest, where Range is a
# restricted header: `Invoke-WebRequest -Headers @{ Range = ... }` throws before any request
# is sent (xlings#782). AddRange sets it on both runtimes.
function Invoke-AssetProbe {
    param([string]$Url)

    $request = [System.Net.HttpWebRequest]::Create($Url)
    $request.UserAgent = "xlings-quick-install"
    $request.Timeout = 30000
    $request.AddRange(0, 0)
    $response = $request.GetResponse()
    $response.Close()
}

# The message of the exception a failed call ends in: PowerShell wraps the one a .NET call
# throws (MethodInvocationException), and only the innermost names what happened.
function Get-InnermostMessage {
    param([System.Exception]$Exception)

    $e = $Exception
    while ($e.InnerException) { $e = $e.InnerException }
    return $e.Message
}

function Resolve-SourceCandidate {
    param(
        [object]$Source,
        [string]$RequestedVersion,
        [string]$PackageArch
    )

    if ($Source.Direct -and -not $RequestedVersion) {
        throw "XLINGS_BASE_URL requires an explicit version"
    }

    # A version named needs no release metadata: its asset is at a known path.
    # Asking the API for it spent the API's hourly limit (GitHub 403, GitCode
    # 429 on shared runners); the first byte of the asset finds the tag and
    # measures the source. A source given by XLINGS_BASE_URL is asked the same
    # way, at its one address.
    if ($RequestedVersion) {
        $versionNum = Get-VersionNumber $RequestedVersion
        $bundleName = "xlings-$versionNum-openkal-bundle.tar.gz"
        $legacyName = "xlings-$versionNum-windows-$PackageArch.zip"
        $bases = if ($Source.Direct) {
            @([pscustomobject]@{ Tag = $versionNum; Url = $Source.WebBase })
        } else {
            @(Get-TagCandidates -RequestedVersion $RequestedVersion -PreferVTag $Source.PreferVTag | ForEach-Object {
                [pscustomobject]@{ Tag = $_; Url = "$($Source.WebBase)/$($Source.Repo)/releases/download/$_" }
            })
        }
        # Only an answer of 404 says the release is not there; any other failure is the
        # request's, and is reported with its own message and the address it asked.
        $missing = @()
        $failed = @()
        foreach ($base in $bases) {
            foreach ($assetName in @($bundleName, $legacyName)) {
                $assetUrl = "$($base.Url)/$assetName"
                $timer = [System.Diagnostics.Stopwatch]::StartNew()
                try {
                    Invoke-AssetProbe $assetUrl
                    $timer.Stop()
                    $names = if ($assetName -eq $bundleName) { @($bundleName, $legacyName) } else { @($legacyName) }
                    return [pscustomobject]@{
                        Source       = $Source.Name
                        Tag          = $base.Tag
                        Version      = $versionNum
                        VersionKey   = (Get-VersionSortKey $versionNum)
                        ProbeMs      = [int]$timer.ElapsedMilliseconds
                        BaseUrl      = $base.Url
                        ArchiveNames = $names
                    }
                } catch {
                    $timer.Stop()
                    if ((Get-HttpStatus $_) -eq 404) {
                        $missing += $assetUrl
                    } else {
                        $failed += "$assetUrl ($(Get-InnermostMessage $_.Exception))"
                    }
                }
            }
        }
        if ($failed.Count -gt 0) {
            throw "could not ask $($Source.Name) for release '$RequestedVersion': $($failed -join '; ')"
        }
        throw "release '$RequestedVersion' not found on $($Source.Name) (HTTP 404: $($missing -join ', '))"
    }

    $probe = Measure-ReleaseLatency -Source $Source -RequestedVersion $RequestedVersion
    $release = $probe.Release
    $tag = [string]$release.tag_name
    if (-not $tag) {
        throw "release metadata from $($Source.Name) does not include tag_name"
    }

    $versionNum = Get-VersionNumber $tag
    $bundleName = "xlings-$versionNum-openkal-bundle.tar.gz"
    $legacyName = "xlings-$versionNum-windows-$PackageArch.zip"
    $names = @($bundleName, $legacyName)
    $assetUrl = $null
    $chosen = $null
    foreach ($assetName in $names) {
        $assetUrl = Get-ReleaseAsset -Release $release -AssetName $assetName
        if ($assetUrl) { $chosen = $assetName; break }
    }
    if (-not $assetUrl) {
        throw "asset '$bundleName' not found in $($Source.Name) release '$tag'"
    }

    $baseUrl = $assetUrl -replace '/[^/]+$', ''
    if ($Source.Repo -eq $OFFICIAL_REPO -and $GITHUB_MIRROR) {
        $baseUrl = "$($Source.WebBase)/$($Source.Repo)/releases/download/$tag"
    }
    $ordered = @($chosen) + @($names | Where-Object { $_ -ne $chosen })

    [pscustomobject]@{
        Source       = $Source.Name
        Tag          = $tag
        Version      = $versionNum
        VersionKey   = (Get-VersionSortKey $versionNum)
        ProbeMs      = $probe.ProbeMs
        BaseUrl      = $baseUrl
        ArchiveNames = $ordered
    }
}

function Sort-ReleaseCandidates {
    param(
        [object[]]$Candidates,
        [string]$RequestedVersion
    )

    if (-not $Candidates -or $Candidates.Count -eq 0) { return @() }

    $eligible = @($Candidates)
    if (-not $RequestedVersion) {
        $latest = $eligible | Sort-Object -Property VersionKey -Descending | Select-Object -First 1
        $eligible = @($eligible | Where-Object { $_.VersionKey -eq $latest.VersionKey })
    }

    return @($eligible | Sort-Object -Property ProbeMs)
}

function Test-ZipPackage {
    param([string]$Path)

    if (-not (Test-Path $Path)) { return $false }
    $file = Get-Item $Path
    if ($file.Length -lt 4) { return $false }

    $stream = [System.IO.File]::OpenRead($Path)
    try {
        $first = $stream.ReadByte()
        $second = $stream.ReadByte()
        return ($first -eq 0x50 -and $second -eq 0x4b)
    } finally {
        $stream.Dispose()
    }
}

function Test-GzipPackage {
    param([string]$Path)

    if (-not (Test-Path $Path)) { return $false }
    $file = Get-Item $Path
    if ($file.Length -lt 4) { return $false }
    $stream = [System.IO.File]::OpenRead($Path)
    try {
        $first = $stream.ReadByte()
        $second = $stream.ReadByte()
        return ($first -eq 0x1f -and $second -eq 0x8b)
    } finally {
        $stream.Dispose()
    }
}

# The HTTP status a failed request was answered with; $null where no answer came. A .NET
# call from PowerShell wraps the request's exception, so the chain is walked to the one
# that carries the response.
function Get-HttpStatus {
    param([object]$ErrorRecord)
    for ($e = $ErrorRecord.Exception; $e; $e = $e.InnerException) {
        try {
            if ($e.Response -and $e.Response.StatusCode) { return [int]$e.Response.StatusCode }
        } catch { }
    }
    return $null
}

function Download-ReleasePackage {
    param(
        [object[]]$Sources,
        [string]$RequestedVersion,
        [string]$PackageArch,
        [string]$TempDir
    )

    $lastError = $null
    $candidates = @()

    foreach ($source in $Sources) {
        try {
            Log-Info "Probing $($source.Name) latency..."
            $candidate = Resolve-SourceCandidate -Source $source -RequestedVersion $RequestedVersion -PackageArch $PackageArch
            Log-Info "Available: $($candidate.Source) $($candidate.Tag) ($($candidate.ProbeMs)ms)"
            $candidates += $candidate
        } catch {
            $lastError = $_.Exception.Message
            Log-Warn "$($source.Name) unavailable: $lastError"
        }
    }

    $orderedCandidates = Sort-ReleaseCandidates -Candidates $candidates -RequestedVersion $RequestedVersion
    if (-not $orderedCandidates -or $orderedCandidates.Count -eq 0) {
        throw "all Windows release sources failed. Last error: $lastError"
    }

    if (-not $RequestedVersion) {
        Log-Info "Selected release version: $($orderedCandidates[0].Tag)"
    }

    foreach ($candidate in $orderedCandidates) {
        Log-Info "Version:      $($candidate.Tag)"
        Log-Info "Source:       $($candidate.Source) ($($candidate.ProbeMs)ms)"
        foreach ($name in $candidate.ArchiveNames) {
            $archivePath = Join-Path $TempDir $name
            $url = "$($candidate.BaseUrl)/$name"
            Log-Info "Package:      $name"
            Log-Info "Download URL: $url"
            Log-Info "Downloading..."

            $progressPref = $ProgressPreference
            $ProgressPreference = 'SilentlyContinue'
            try {
                try {
                    Invoke-WebRequest -Uri $url -OutFile $archivePath -UseBasicParsing -UserAgent "xlings-quick-install" -ErrorAction Stop
                } catch {
                    $status = Get-HttpStatus $_
                    if ($status -eq 404) {
                        $ProgressPreference = $progressPref
                        Remove-Item -Force $archivePath -ErrorAction SilentlyContinue
                        Log-Warn "asset $name not found; trying the next asset"
                        continue
                    }
                    throw
                }
                $sidecarPath = "$archivePath.sha256"
                Invoke-WebRequest -Uri "$url.sha256" -OutFile $sidecarPath -UseBasicParsing -UserAgent "xlings-quick-install" -ErrorAction Stop
            } catch {
                $lastError = $_.Exception.Message
                $ProgressPreference = $progressPref
                Remove-Item -Force $archivePath, "$archivePath.sha256" -ErrorAction SilentlyContinue
                Log-Warn "$($candidate.Source) download failed: $lastError"
                break
            } finally {
                $ProgressPreference = $progressPref
            }

            try {
                if ($name -like '*.tar.gz') {
                    if (-not (Test-GzipPackage $archivePath)) { throw "downloaded file is not a gzip archive" }
                } elseif (-not (Test-ZipPackage $archivePath)) {
                    throw "downloaded file is not a zip package"
                }

                $sidecar = (Get-Content -Raw -Path "$archivePath.sha256").Trim()
                if ($sidecar -notmatch '^(?<hash>[0-9a-fA-F]{64})(?:\s+\*?\S+)?$') {
                    throw "checksum sidecar is missing or malformed"
                }
                $actualHash = (Get-FileHash -Algorithm SHA256 -Path $archivePath).Hash
                if ($actualHash -ne $Matches.hash) {
                    throw "SHA256 checksum mismatch for $name"
                }

                return [pscustomobject]@{
                    Candidate   = $candidate
                    ArchivePath = $archivePath
                    ArchiveName = $name
                }
            } catch {
                $lastError = $_.Exception.Message
                Remove-Item -Force $archivePath, "$archivePath.sha256" -ErrorAction SilentlyContinue
                Log-Warn "$($candidate.Source) download failed: $lastError"
                break
            }
        }
    }

    throw "all Windows release sources failed. Last error: $lastError"
}

# --------------- download & extract ---------------

$tempDir = Join-Path ([System.IO.Path]::GetTempPath()) "xlings-install-$([System.Guid]::NewGuid().ToString('N').Substring(0,8))"
New-Item -ItemType Directory -Force -Path $tempDir | Out-Null

try {
    if ($Version) {
        Log-Info "Using specified version: $Version"
    } else {
        Log-Info "No version specified; probing release source latency..."
    }

    $download = Download-ReleasePackage -Sources (Resolve-ReleaseCandidates) -RequestedVersion $Version -PackageArch $arch -TempDir $tempDir
    $archivePath = $download.ArchivePath
    $archiveName = $download.ArchiveName
    $selected = $download.Candidate
    Log-Info "Selected source: $($selected.Source)"

    Log-Info "Extracting..."
    if ($archiveName -like '*.tar.gz') {
        $tarExe = Join-Path $env:SystemRoot "System32\tar.exe"
        if (-not (Test-Path $tarExe)) {
            throw "Windows tar.exe is required to unpack $archiveName"
        }
        & $tarExe -xzf $archivePath -C $tempDir
        if ($LASTEXITCODE -ne 0) {
            throw "tar.exe failed to unpack $archiveName"
        }
    } else {
        Expand-Archive -Path $archivePath -DestinationPath $tempDir -Force
    }

    $extractDir = Get-ChildItem -Path $tempDir -Directory -Filter "xlings-*" | Select-Object -First 1
    $xlingsBin = if ($extractDir) { Join-Path $extractDir.FullName "bin\xlings.exe" } else { $null }
    if (-not $extractDir -or -not (Test-Path $xlingsBin)) {
        throw "extracted package is invalid (missing bin\xlings.exe)"
    }

    Log-Info "Running installer..."
    Push-Location $extractDir.FullName
    try {
        & $xlingsBin self install
        if ($LASTEXITCODE -ne 0) {
            throw "xlings self install failed with exit code $LASTEXITCODE"
        }
    } finally {
        Pop-Location
    }
} catch {
    Log-Error "Installation failed: $($_.Exception.Message)"
    throw
} finally {
    Log-Info "Cleaning up temporary files..."
    Remove-Item -Recurse -Force $tempDir -ErrorAction SilentlyContinue
}
