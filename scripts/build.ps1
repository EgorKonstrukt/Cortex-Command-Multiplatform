<#
.SYNOPSIS
Unified Cortex Command build entry point for Windows, Android, Linux and macOS.

.DESCRIPTION
Builds requested targets, packages release artifacts into -DistDir and writes a sorted
SHA256SUMS.txt for the produced artifacts.

- Windows: builds RTEA.sln with MSBuild and packages Cortex Command.exe,
  the full Data/ tree, and LICENSE into CortexCommand-Windows.zip.
- Android: delegates to scripts/build-android.ps1. Release builds require the
  CCCP_ANDROID_KEYSTORE_PATH, CCCP_ANDROID_KEYSTORE_PASSWORD, CCCP_ANDROID_KEY_ALIAS,
  and CCCP_ANDROID_KEY_PASSWORD environment variables and fail closed without them.
  Optional CCCP_VERSION_NAME and CCCP_VERSION_CODE environment variables override
  the Android version.
- Linux/macOS: configures and compiles the Meson build in build-linux/build-macos.
- -RunTests runs the headless network self-test (-headless -netselftest --fuzz --manifest
  --modsync --security --resync), a short loopback lockstep smoke (Tools/net_lockstep_test.py), a
  secure (password + encryption) loopback lockstep smoke (Tools/net_lockstep_test.py --secure),
  the lobby/mod-sync smokes, the Phase 10 restart-only rejoin fallback smoke
  (Tools/net_rejoin_test.py --fallback) and the baseline determinism check
  (Tools/determinism_test.py) against the built Windows executable.

.EXAMPLE
pwsh scripts/build.ps1 -Target All -Configuration Final -Task assembleRelease

.EXAMPLE
pwsh scripts/build.ps1 -Target Windows -Configuration Final -RunTests

.EXAMPLE
pwsh scripts/build.ps1 -Target Android -Task assembleDebug -Abi arm64-v8a,x86_64
#>
[CmdletBinding()]
param(
    [ValidateSet('Windows', 'Android', 'All', 'Linux', 'MacOS')]
    [string]$Target = 'Windows',

    [ValidateSet('Final', 'Debug Release', 'Debug Minimal', 'Debug Full', 'Profiling')]
    [string]$Configuration = 'Final',

    [ValidateSet('assembleDebug', 'assembleRelease', 'bundleRelease')]
    [string]$Task = 'assembleDebug',

    [string[]]$Abi = @('arm64-v8a', 'x86_64'),

    [switch]$RunTests,

    [Alias('OutputDir')]
    [string]$DistDir = 'dist'
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$distPath = if ([System.IO.Path]::IsPathRooted($DistDir)) { $DistDir } else { Join-Path $repoRoot $DistDir }
$abiList = @($Abi | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ } | Select-Object -Unique)

function Ensure-ZipTypes {
    if ('System.IO.Compression.ZipArchive' -as [type]) {
        return
    }
    try {
        Add-Type -AssemblyName System.IO.Compression
    } catch {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
    }
}

function New-ZipFromDirectory {
    param(
        [Parameter(Mandatory = $true)][string]$SourceDir,
        [Parameter(Mandatory = $true)][string]$ZipPath
    )

    Ensure-ZipTypes
    if (Test-Path -LiteralPath $ZipPath) {
        Remove-Item -LiteralPath $ZipPath -Force
    }

    $base = (Resolve-Path -LiteralPath $SourceDir).Path.TrimEnd('\', '/')
    $stream = [System.IO.File]::Open($ZipPath, [System.IO.FileMode]::Create)
    try {
        $archive = [System.IO.Compression.ZipArchive]::new($stream, [System.IO.Compression.ZipArchiveMode]::Create)
        try {
            Get-ChildItem -LiteralPath $base -Recurse -File -Force | Sort-Object FullName | ForEach-Object {
                $relative = $_.FullName.Substring($base.Length + 1).Replace('\', '/')
                $entry = $archive.CreateEntry($relative, [System.IO.Compression.CompressionLevel]::Optimal)
                $entryStream = $entry.Open()
                try {
                    $inputStream = [System.IO.File]::OpenRead($_.FullName)
                    try {
                        $inputStream.CopyTo($entryStream)
                    } finally {
                        $inputStream.Dispose()
                    }
                } finally {
                    $entryStream.Dispose()
                }
            }
        } finally {
            $archive.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

function Find-MSBuild {
    $command = Get-Command msbuild -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) {
        return $command.Source
    }

    $programFiles = [Environment]::GetEnvironmentVariable('ProgramFiles')
    $programFilesX86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')

    if ($programFilesX86) {
        $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
        if (Test-Path -LiteralPath $vswhere) {
            $found = & $vswhere -latest -products '*' -requires 'Microsoft.Component.MSBuild' -find 'MSBuild\**\Bin\MSBuild.exe' 2>$null | Select-Object -First 1
            if ($found -and (Test-Path -LiteralPath $found)) {
                return $found
            }
        }
    }

    $candidates = @()
    foreach ($root in @($programFiles, $programFilesX86)) {
        if (-not $root) {
            continue
        }
        foreach ($version in @('2022', '2019')) {
            foreach ($edition in @('Enterprise', 'Professional', 'Community', 'BuildTools')) {
                $candidates += Join-Path $root "Microsoft Visual Studio\$version\$edition\MSBuild\Current\Bin\MSBuild.exe"
            }
        }
    }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) {
            return $candidate
        }
    }

    throw "MSBuild was not found. Install Visual Studio Build Tools (MSBuild) or run from a Developer PowerShell."
}

function Build-Windows {
    $msbuild = Find-MSBuild
    Write-Host "=== Building Windows ($Configuration) ==="
    Push-Location $repoRoot
    try {
        & $msbuild /m "/p:Configuration=$Configuration" 'RTEA.sln' | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw "MSBuild failed with exit code $LASTEXITCODE."
        }
    } finally {
        Pop-Location
    }

    $exeName = switch ($Configuration) {
        'Final' { 'Cortex Command.exe' }
        'Debug Release' { 'Cortex Command.debug.release.exe' }
        'Debug Minimal' { 'Cortex Command.debug.minimal.exe' }
        'Debug Full' { 'Cortex Command.debug.full.exe' }
        'Profiling' { 'Cortex Command.profiling.exe' }
        default { 'Cortex Command.exe' }
    }

    $exePath = Join-Path $repoRoot $exeName
    if (-not (Test-Path -LiteralPath $exePath)) {
        $binRoot = Join-Path $repoRoot '_Bin'
        if (Test-Path -LiteralPath $binRoot) {
            $found = Get-ChildItem -LiteralPath $binRoot -Recurse -Filter $exeName -File -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($found) {
                $exePath = $found.FullName
            }
        }
    }
    if (-not (Test-Path -LiteralPath $exePath)) {
        throw "Windows build did not produce '$exeName'."
    }

    if (-not (Test-Path -LiteralPath (Join-Path $repoRoot 'Data\Base.rte\Index.ini'))) {
        throw "Data tree was not found (expected Data/Base.rte/Index.ini)."
    }
    if (-not (Test-Path -LiteralPath (Join-Path $repoRoot 'LICENSE'))) {
        throw "LICENSE was not found in the repository root."
    }

    return [pscustomobject]@{
        ExePath = $exePath
    }
}

function New-WindowsPackage {
    param(
        [Parameter(Mandatory = $true)]$WindowsBuild
    )

    New-Item -ItemType Directory -Force -Path $distPath | Out-Null
    $stageRoot = Join-Path $repoRoot 'build-windows/package'
    if (Test-Path -LiteralPath $stageRoot) {
        Remove-Item -LiteralPath $stageRoot -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null

    Copy-Item -LiteralPath $WindowsBuild.ExePath -Destination (Join-Path $stageRoot (Split-Path -Leaf $WindowsBuild.ExePath)) -Force
    Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $stageRoot 'LICENSE') -Force

    $dataRoot = Join-Path $repoRoot 'Data'
    $dataStage = Join-Path $stageRoot 'Data'
    New-Item -ItemType Directory -Force -Path $dataStage | Out-Null
    Get-ChildItem -LiteralPath $dataRoot -Recurse -File -Force | ForEach-Object {
        $relative = $_.FullName.Substring($dataRoot.Length + 1)
        $segments = $relative -split '[\\/]'
        if ($segments -contains 'Userdata' -or $segments -contains 'Screenshots') {
            return
        }
        if ($_.Extension -ieq '.log' -or $_.Name -like 'AbortScreen.*') {
            return
        }
        if ($_.Name -in @('.DS_Store', 'Thumbs.db', 'desktop.ini')) {
            return
        }
        $destination = Join-Path $dataStage $relative
        $destinationDir = Split-Path -Parent $destination
        if (-not (Test-Path -LiteralPath $destinationDir)) {
            New-Item -ItemType Directory -Force -Path $destinationDir | Out-Null
        }
        Copy-Item -LiteralPath $_.FullName -Destination $destination -Force
    }

    $zipPath = Join-Path $distPath 'CortexCommand-Windows.zip'
    New-ZipFromDirectory -SourceDir $stageRoot -ZipPath $zipPath
    Write-Host "Created $zipPath"
    return $zipPath
}

function Build-Android {
    $scriptPath = Join-Path $PSScriptRoot 'build-android.ps1'
    if (-not (Test-Path -LiteralPath $scriptPath)) {
        throw "Android build script was not found at $scriptPath."
    }

    Write-Host "=== Building Android ($($abiList -join ', '), task $Task) ==="
    Push-Location $repoRoot
    try {
        & $scriptPath -Abi $abiList -Task $Task | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw "Android build failed with exit code $LASTEXITCODE."
        }
    } finally {
        Pop-Location
    }

    New-Item -ItemType Directory -Force -Path $distPath | Out-Null
    $outputsRoot = Join-Path $repoRoot 'android/app/build/outputs'
    $isBundle = $Task -eq 'bundleRelease'
    $isDebug = $Task -eq 'assembleDebug'
    $extension = if ($isBundle) { '.aab' } else { '.apk' }
    $variant = if ($isDebug) { 'debug' } else { 'release' }
    $searchRoot = if ($isBundle) { Join-Path $outputsRoot 'bundle' } else { Join-Path $outputsRoot 'apk' }

    $artifact = $null
    if (Test-Path -LiteralPath $searchRoot) {
        $artifact = Get-ChildItem -LiteralPath $searchRoot -Recurse -File -Filter "*$extension" -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match "[\\/]$variant[\\/]" } |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
    }
    if (-not $artifact) {
        throw "Android build did not produce a $extension artifact for variant '$variant' under $searchRoot."
    }

    $artifactName = if ($isBundle) {
        'CortexCommand-Android.aab'
    } elseif ($isDebug) {
        'CortexCommand-Android-debug.apk'
    } else {
        'CortexCommand-Android.apk'
    }
    $destination = Join-Path $distPath $artifactName
    Copy-Item -LiteralPath $artifact.FullName -Destination $destination -Force
    Write-Host "Created $destination"
    return $destination
}

function Build-Meson {
    param([Parameter(Mandatory = $true)][string]$Platform)

    $mesonCommand = Get-Command meson -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $mesonCommand) {
        throw "meson was not found on PATH. Install Meson >= 1.6.0."
    }

    $buildDir = Join-Path $repoRoot "build-$($Platform.ToLowerInvariant())"
    $buildType = if ($Configuration -eq 'Final') { 'release' } else { 'debug' }

    Write-Host "=== Building $Platform via Meson ($buildType) ==="
    if (-not (Test-Path -LiteralPath (Join-Path $buildDir 'build.ninja'))) {
        & $mesonCommand.Source setup $buildDir $repoRoot "--buildtype=$buildType"
        if ($LASTEXITCODE -ne 0) {
            throw "meson setup failed for $Platform with exit code $LASTEXITCODE."
        }
    }
    & $mesonCommand.Source compile -C $buildDir
    if ($LASTEXITCODE -ne 0) {
        throw "meson compile failed for $Platform with exit code $LASTEXITCODE."
    }
}

function Invoke-NetSelfTest {
    param(
        [Parameter(Mandatory = $true)][string]$ExePath
    )

    Write-Host "=== Running network self-test ==="
    $stdoutPath = Join-Path ([System.IO.Path]::GetTempPath()) ("cccp-netselftest-" + [guid]::NewGuid().ToString("N") + ".stdout.txt")
    $stderrPath = Join-Path ([System.IO.Path]::GetTempPath()) ("cccp-netselftest-" + [guid]::NewGuid().ToString("N") + ".stderr.txt")
    try {
        $process = Start-Process -FilePath $ExePath -ArgumentList @('-headless', '-netselftest', '--fuzz', '--manifest', '--modsync', '--security', '--resync') -PassThru -NoNewWindow -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath
        if (-not $process.WaitForExit(600000)) {
            try {
                $process.Kill($true)
            } catch {
                try {
                    $process.Kill()
                } catch {
                }
            }
            throw "Network self-test timed out after 600 seconds."
        }
        if (Test-Path -LiteralPath $stdoutPath) {
            Get-Content -LiteralPath $stdoutPath | Write-Host
        }
        if (Test-Path -LiteralPath $stderrPath) {
            Get-Content -LiteralPath $stderrPath | Write-Host
        }
        if ($process.ExitCode -ne 0) {
            throw "Network self-test failed with exit code $($process.ExitCode)."
        }
    } finally {
        Remove-Item -LiteralPath $stdoutPath, $stderrPath -Force -ErrorAction SilentlyContinue
    }
}

function Invoke-BaselineTests {
    param(
        $WindowsBuild
    )

    $exePath = $null
    if ($WindowsBuild -and $WindowsBuild.ExePath -and (Test-Path -LiteralPath $WindowsBuild.ExePath)) {
        $exePath = $WindowsBuild.ExePath
    } else {
        $fallbackExe = Join-Path $repoRoot 'Cortex Command.exe'
        if (Test-Path -LiteralPath $fallbackExe) {
            $exePath = $fallbackExe
        } else {
            $binRoot = Join-Path $repoRoot '_Bin'
            if (Test-Path -LiteralPath $binRoot) {
                $found = Get-ChildItem -LiteralPath $binRoot -Recurse -Filter 'Cortex Command.exe' -File -ErrorAction SilentlyContinue | Select-Object -First 1
                if ($found) {
                    $exePath = $found.FullName
                }
            }
        }
    }
    if (-not $exePath) {
        throw "Cannot run tests: built executable not found at '$repoRoot\Cortex Command.exe' or under '$repoRoot\_Bin'. Build -Target Windows first (or include Windows in -Target)."
    }

    Write-Host "Baseline test executable: $exePath"

    $settingsDir = Join-Path $repoRoot 'Userdata'
    $settingsPath = Join-Path $settingsDir 'Settings.ini'
    $settingsMissing = $true
    if (Test-Path -LiteralPath $settingsPath) {
        $settingsItem = Get-Item -LiteralPath $settingsPath -ErrorAction SilentlyContinue
        if ($settingsItem -and $settingsItem.Length -gt 0) {
            $settingsMissing = [string]::IsNullOrWhiteSpace([System.IO.File]::ReadAllText($settingsPath))
        }
    }
    if ($settingsMissing) {
        New-Item -ItemType Directory -Force -Path $settingsDir | Out-Null
        [System.IO.File]::WriteAllText($settingsPath, "SettingsMan`n", [System.Text.UTF8Encoding]::new($false))
        Write-Host "Created minimal $settingsPath for the determinism test"
    }

    Invoke-NetSelfTest -ExePath $exePath

    $pythonArgs = @()
    $python = Get-Command python -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $python) {
        $python = Get-Command python3 -ErrorAction SilentlyContinue | Select-Object -First 1
    }
    if (-not $python) {
        $python = Get-Command py -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($python) {
            $pythonArgs = @('-3')
        }
    }
    if (-not $python) {
        throw "Python 3 was not found on PATH; it is required for the determinism test."
    }

    $netLockstepScript = Join-Path $repoRoot 'Tools/net_lockstep_test.py'
    if (-not (Test-Path -LiteralPath $netLockstepScript)) {
        throw "Network lockstep test script was not found at $netLockstepScript."
    }

    Write-Host "=== Running loopback lockstep smoke ==="
    Push-Location $repoRoot
    try {
        & $python.Source @pythonArgs $netLockstepScript '--exe' $exePath '--clients' '2' '--slots' '16' '--ticks' '120' '--seed' '0' '--timeout' '120'
        if ($LASTEXITCODE -ne 0) {
            throw "Network lockstep smoke test failed with exit code $LASTEXITCODE."
        }
    } finally {
        Pop-Location
    }

    Write-Host "=== Running secure loopback lockstep smoke (password + encryption) ==="
    Push-Location $repoRoot
    try {
        & $python.Source @pythonArgs $netLockstepScript '--exe' $exePath '--clients' '2' '--slots' '16' '--ticks' '120' '--seed' '0' '--timeout' '120' '--secure'
        if ($LASTEXITCODE -ne 0) {
            throw "Secure network lockstep smoke test failed with exit code $LASTEXITCODE."
        }
    } finally {
        Pop-Location
    }

    $dedicatedReplayLog = Join-Path ([System.IO.Path]::GetTempPath()) ("cccp-net-replay-" + [guid]::NewGuid().ToString("N") + ".bin")
    try {
        Write-Host "=== Running dedicated host + input log replay smoke ==="
        Push-Location $repoRoot
        try {
            & $python.Source @pythonArgs $netLockstepScript '--exe' $exePath '--clients' '2' '--slots' '16' '--ticks' '120' '--seed' '0' '--timeout' '180' '--dedicated-host' '--record-replay' $dedicatedReplayLog
            if ($LASTEXITCODE -ne 0) {
                throw "Dedicated host/replay smoke test failed with exit code $LASTEXITCODE."
            }
        } finally {
            Pop-Location
        }
    } finally {
        Remove-Item -LiteralPath $dedicatedReplayLog -Force -ErrorAction SilentlyContinue
    }

    $netLobbyScript = Join-Path $repoRoot 'Tools/net_lobby_test.py'
    if (Test-Path -LiteralPath $netLobbyScript) {
        Write-Host "=== Running Phase 6 headless lobby smoke ==="
        Push-Location $repoRoot
        try {
            & $python.Source @pythonArgs $netLobbyScript '--exe' $exePath '--timeout' '240'
            if ($LASTEXITCODE -ne 0) {
                throw "Phase 6 lobby smoke test failed with exit code $LASTEXITCODE."
            }
        } finally {
            Pop-Location
        }
    }

    $netModSyncScript = Join-Path $repoRoot 'Tools/net_modsync_test.py'
    if (Test-Path -LiteralPath $netModSyncScript) {
        Write-Host "=== Running Phase 8 manifest/verified mod sync smoke ==="
        Push-Location $repoRoot
        try {
            & $python.Source @pythonArgs $netModSyncScript '--exe' $exePath '--timeout' '300'
            if ($LASTEXITCODE -ne 0) {
                throw "Phase 8 mod sync smoke test failed with exit code $LASTEXITCODE."
            }
        } finally {
            Pop-Location
        }
    }

    $netRejoinScript = Join-Path $repoRoot 'Tools/net_rejoin_test.py'
    if (Test-Path -LiteralPath $netRejoinScript) {
        Write-Host "=== Running Phase 10 restart-only rejoin fallback smoke ==="
        Push-Location $repoRoot
        try {
            & $python.Source @pythonArgs $netRejoinScript '--exe' $exePath '--fallback' '--ticks' '600' '--timeout' '360'
            if ($LASTEXITCODE -ne 0) {
                throw "Phase 10 rejoin fallback smoke test failed with exit code $LASTEXITCODE."
            }
        } finally {
            Pop-Location
        }
    }

    $netFuzzScript = Join-Path $repoRoot 'Tools/net_fuzz.py'
    if (Test-Path -LiteralPath $netFuzzScript) {
        Write-Host "=== Running short Phase 7 network fuzz smoke ==="
        Push-Location $repoRoot
        try {
            & $python.Source @pythonArgs $netFuzzScript '--exe' $exePath '--seconds' '5' '--timeout' '90'
            if ($LASTEXITCODE -ne 0) {
                throw "Phase 7 network fuzz smoke failed with exit code $LASTEXITCODE."
            }
        } finally {
            Pop-Location
        }
    }

    $testScript = Join-Path $repoRoot 'Tools/determinism_test.py'
    if (-not (Test-Path -LiteralPath $testScript)) {
        throw "Determinism test script was not found at $testScript."
    }

    Write-Host "=== Running determinism suite ==="
    Push-Location $repoRoot
    try {
        & $python.Source @pythonArgs $testScript '--exe' $exePath '--updates' '1000' '--seeds' '0' '--jobs' '2' '--scripted-inputs'
        if ($LASTEXITCODE -ne 0) {
            throw "Determinism test failed with exit code $LASTEXITCODE."
        }
    } finally {
        Pop-Location
    }
}

function Write-Checksums {
    param(
        [Parameter(Mandatory = $true)][string[]]$Artifacts
    )

    $entries = $Artifacts |
        ForEach-Object {
            if (-not (Test-Path -LiteralPath $_)) {
                throw "Expected artifact was not produced: $_"
            }
            [pscustomobject]@{
                Name = Split-Path -Leaf $_
                Path = $_
            }
        } |
        Sort-Object Name -Unique

    $lines = foreach ($entry in $entries) {
        $hash = (Get-FileHash -LiteralPath $entry.Path -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $($entry.Name)"
    }

    $sumsPath = Join-Path $distPath 'SHA256SUMS.txt'
    $content = ($lines -join "`n") + "`n"
    [System.IO.File]::WriteAllText($sumsPath, $content, [System.Text.UTF8Encoding]::new($false))
    Write-Host "Created $sumsPath"
    return $sumsPath
}

try {
    $doWindows = $Target -in @('Windows', 'All')
    $doAndroid = $Target -in @('Android', 'All')
    $doLinux = $Target -eq 'Linux'
    $doMacOS = $Target -eq 'MacOS'

    if ($RunTests -and -not $doWindows -and -not (Test-Path -LiteralPath (Join-Path $repoRoot 'Cortex Command.exe'))) {
        throw "RunTests requires a Windows build. Use -Target Windows or -Target All, or build Windows first."
    }

    $artifacts = [System.Collections.Generic.List[string]]::new()
    if ($doWindows) {
        $windowsBuild = Build-Windows
        if ($RunTests) {
            Invoke-BaselineTests -WindowsBuild $windowsBuild
        }
        $artifacts.Add((New-WindowsPackage -WindowsBuild $windowsBuild))
    } elseif ($RunTests) {
        Invoke-BaselineTests
    }

    if ($doAndroid) {
        if ($abiList.Count -eq 0) {
            throw 'At least one Android ABI is required. Supported: x86_64, arm64-v8a.'
        }
        $artifacts.Add((Build-Android))
    }
    if ($doLinux) {
        Build-Meson -Platform 'Linux'
    }
    if ($doMacOS) {
        Build-Meson -Platform 'MacOS'
    }

    if ($artifacts.Count -gt 0) {
        $sumsPath = Write-Checksums -Artifacts $artifacts.ToArray()
        Write-Host "Artifacts:"
        foreach ($artifact in $artifacts) {
            Write-Host "  $artifact"
        }
        Write-Host "Checksums: $sumsPath"
    }
} catch {
    [Console]::Error.WriteLine("ERROR: $($_.Exception.Message)")
    exit 1
}
