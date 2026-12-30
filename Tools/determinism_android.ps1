#requires -Version 5.1
<#
.SYNOPSIS
Runs the determinism trace harness on an Android device or emulator over adb.

.DESCRIPTION
For each seed this script:
  - generates a bounded deterministic input script (unless -InputScript is supplied),
  - writes the bounded harness arguments file,
  - pushes it to the app's external files directory,
  - launches the debug CortexActivity with -determinism-record and a completion-marker path,
  - waits for the native completion marker (not just process disappearance), then pulls the trace,
  - runs a -determinism-verify pass and fails unless the marker reports 'ok' with no determinism break or fatal crash.

Requires a debuggable APK built with `scripts/build-android.ps1 -Abi <abi> -Task assembleDebug`.
#>
param(
    [Parameter(Mandatory = $true)][string]$Serial,
    [ValidateSet('x86_64', 'arm64-v8a')][string]$Abi = 'x86_64',
    [int[]]$Seeds = @(0),
    [int]$Updates = 1500,
    [string]$Package = 'com.cortexcommand.android',
    [string]$Activity = 'com.cortexcommand.android.CortexActivity',
    [string]$Apk = '',
    [string]$InputScript = '',
    [string]$ExpectedTrace = '',
    [string]$OutDir = '',
    [int]$TimeoutSeconds = 900
)

$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 may convert native command stderr (such as informational adb output) into terminating errors.
# Keep native stderr in the captured output stream and rely on $LASTEXITCODE explicitly below.
$PSNativeCommandUseErrorActionPreference = $false

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $OutDir) {
    $OutDir = Join-Path ([System.IO.Path]::GetTempPath()) "cccp-determinism-android-$($Serial -replace '[^A-Za-z0-9_-]', '_')"
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Invoke-Adb {
    param([string[]]$AdbArgs, [switch]$AllowFailure)
    $previousErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = & adb -s $Serial @AdbArgs 2>&1
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previousErrorActionPreference
    }
    if ($code -ne 0 -and -not $AllowFailure) {
        throw "adb $($AdbArgs -join ' ') failed with exit code $code`n$($output -join "`n")"
    }
    return [pscustomobject]@{ Code = $code; Output = ($output -join "`n") }
}

function New-DeterministicInputScript {
    param([string]$Path, [int]$Seed, [string]$Name, [int]$Ticks)
    $python = Get-Command python -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $python) {
        $python = Get-Command python3 -ErrorAction SilentlyContinue | Select-Object -First 1
    }
    if (-not $python) {
        throw 'Python 3 is required to generate deterministic input scripts (matching desktop determinism_test.py); pass -InputScript instead.'
    }
    $toolsDir = Join-Path $repoRoot 'Tools'
    & $python.Source -c "import sys; from pathlib import Path; sys.path.insert(0, sys.argv[1]); import determinism_test as d; d.generate_input_script(Path(sys.argv[2]), int(sys.argv[3]), sys.argv[4], int(sys.argv[5]))" $toolsDir $Path "$Seed" $Name "$Ticks"
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to generate deterministic input script with Python.'
    }
}

function Push-HarnessArgs {
    param([string[]]$HarnessArgs)
    $argsText = ($HarnessArgs | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '') + '"' } else { $_ }
    }) -join "`n"
    $argsBytes = [System.Text.Encoding]::ASCII.GetBytes($argsText)
    if ($argsBytes.Length -gt 16384) {
        throw 'Harness arguments exceed the 16 KiB limit.'
    }
    $localArgs = Join-Path $OutDir 'harness_args.txt'
    [System.IO.File]::WriteAllBytes($localArgs, $argsBytes)
    $remoteDir = "/sdcard/Android/data/$Package/files"
    [void](Invoke-Adb -AdbArgs @('shell', 'mkdir', '-p', $remoteDir))
    [void](Invoke-Adb -AdbArgs @('push', $localArgs, "$remoteDir/harness_args.txt"))
}

function Start-HarnessRun {
    param([string]$Mode, [string]$TraceRemote, [string]$CompletionRemote, [string[]]$CommonArgs)
    $fullArgs = [System.Collections.Generic.List[string]]::new()
    $fullArgs.AddRange([string[]]@('-activity', 'GAScripted', 'Dummy Assault', 'Dummy Assault'))
    $fullArgs.AddRange($CommonArgs)
    $fullArgs.Add("-determinism-$Mode")
    $fullArgs.Add($TraceRemote)
    $fullArgs.Add('-completion-marker')
    $fullArgs.Add($CompletionRemote)
    Push-HarnessArgs -HarnessArgs $fullArgs.ToArray()
    [void](Invoke-Adb -AdbArgs @('logcat', '-c') -AllowFailure)
    [void](Invoke-Adb -AdbArgs @('shell', 'am', 'force-stop', $Package))
    [void](Invoke-Adb -AdbArgs @('shell', 'rm', '-f', $CompletionRemote) -AllowFailure)
    $start = Invoke-Adb -AdbArgs @('shell', 'am', 'start', '-W', '-n', "$Package/$Activity")
    if ($start.Output -match '(?i)\berror\b' -or $start.Output -notmatch 'Status:\s*ok') {
        return [pscustomobject]@{ Ok = $false; Report = "am start did not report success.`n$($start.Output)" }
    }
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    $completed = $false
    $processGoneWithoutMarker = $false
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Seconds 3
        $marker = Invoke-Adb -AdbArgs @('shell', 'test', '-f', $CompletionRemote) -AllowFailure
        if ($marker.Code -eq 0) {
            $completed = $true
            break
        }
        $pidResult = Invoke-Adb -AdbArgs @('shell', 'pidof', $Package) -AllowFailure
        if ($pidResult.Code -ne 0 -or -not $pidResult.Output.Trim()) {
            Start-Sleep -Seconds 2
            $marker = Invoke-Adb -AdbArgs @('shell', 'test', '-f', $CompletionRemote) -AllowFailure
            if ($marker.Code -eq 0) {
                $completed = $true
            } else {
                $processGoneWithoutMarker = $true
            }
            break
        }
    }
    $logcat = Invoke-Adb -AdbArgs @('logcat', '-d') -AllowFailure
    [void](Invoke-Adb -AdbArgs @('shell', 'am', 'force-stop', $Package) -AllowFailure)
    if (-not $completed) {
        if ($processGoneWithoutMarker) {
            return [pscustomobject]@{ Ok = $false; Report = "The app exited before writing the completion marker '$CompletionRemote'.`n$($logcat.Output)" }
        }
        return [pscustomobject]@{ Ok = $false; Report = "Timed out after $TimeoutSeconds seconds waiting for completion marker '$CompletionRemote'.`n$($logcat.Output)" }
    }
    $markerContent = Invoke-Adb -AdbArgs @('shell', 'cat', $CompletionRemote)
    if ($markerContent.Output.Trim() -ne 'ok') {
        return [pscustomobject]@{ Ok = $false; Report = "Harness completion marker reported failure: '$($markerContent.Output.Trim())'.`n$($logcat.Output)" }
    }
    if ($logcat.Output -match 'Determinism break!') {
        return [pscustomobject]@{ Ok = $false; Report = $logcat.Output }
    }
    if ($logcat.Output -match '(?i)FATAL EXCEPTION|Fatal signal') {
        return [pscustomobject]@{ Ok = $false; Report = "The app crashed while running the determinism trace.`n$($logcat.Output)" }
    }
    return [pscustomobject]@{ Ok = $true; Report = $logcat.Output }
}

if ($Apk) {
    if (-not (Test-Path -LiteralPath $Apk)) {
        throw "APK not found: $Apk"
    }
    [void](Invoke-Adb -AdbArgs @('install', '-r', $Apk))
}

if ($InputScript -and -not (Test-Path -LiteralPath $InputScript)) {
    throw "Input script not found: $InputScript"
}

$failed = [System.Collections.Generic.List[string]]::new()
$traceLocalDir = Join-Path $OutDir "traces-$Abi"
New-Item -ItemType Directory -Force -Path $traceLocalDir | Out-Null
$remoteDir = "/sdcard/Android/data/$Package/files"

foreach ($seed in $Seeds) {
    # Must match the desktop determinism_test.py scenario name format for the default scripted scenario.
    $name = "Dummy Assault on Dummy Assault, seed $seed"
    $fileStem = ($name -replace '[^A-Za-z0-9]+', '_')
    $localTrace = Join-Path $traceLocalDir "$fileStem.trace"
    $remoteTrace = "$remoteDir/$fileStem.trace"
    $scriptLocal = $InputScript
    if (-not $scriptLocal) {
        $scriptLocal = Join-Path $traceLocalDir "$fileStem.inputscript"
        New-DeterministicInputScript -Path $scriptLocal -Seed $seed -Name $name -Ticks $Updates
    }
    $remoteScript = "$remoteDir/$fileStem.inputscript"
    $remoteCompletion = "$remoteDir/$fileStem.done"
    [void](Invoke-Adb -AdbArgs @('shell', 'mkdir', '-p', $remoteDir))
    [void](Invoke-Adb -AdbArgs @('push', $scriptLocal, $remoteScript))
    $commonArgs = @('-seed', "$seed", '-sim-updates', "$Updates", '-input-script', $remoteScript)

    Remove-Item -LiteralPath $localTrace -Force -ErrorAction SilentlyContinue
    [void](Invoke-Adb -AdbArgs @('shell', 'rm', '-f', $remoteTrace) -AllowFailure)
    Write-Host "Android $Abi seed ${seed}: recording..."
    $record = Start-HarnessRun -Mode 'record' -TraceRemote $remoteTrace -CompletionRemote $remoteCompletion -CommonArgs $commonArgs
    if (-not $record.Ok) {
        Write-Host "Android $Abi seed ${seed}: FAILED during recording`n$($record.Report)"
        $failed.Add("$Abi seed $seed")
        continue
    }
    [void](Invoke-Adb -AdbArgs @('pull', $remoteTrace, $localTrace))
    if (-not (Test-Path -LiteralPath $localTrace) -or (Get-Item -LiteralPath $localTrace).Length -eq 0) {
        Write-Host "Android $Abi seed ${seed}: FAILED, no trace produced"
        $failed.Add("$Abi seed $seed")
        continue
    }
    if ($ExpectedTrace) {
        $expectedPath = $ExpectedTrace -replace '\{seed\}', "$seed"
        if (-not (Test-Path -LiteralPath $expectedPath)) {
            Write-Host "Android $Abi seed ${seed}: FAILED, expected trace '$expectedPath' not found"
            $failed.Add("$Abi seed $seed")
            continue
        }
        $expectedHash = (Get-FileHash -LiteralPath $expectedPath -Algorithm SHA256).Hash
        $actualHash = (Get-FileHash -LiteralPath $localTrace -Algorithm SHA256).Hash
        if ($expectedHash -ne $actualHash) {
            Write-Host "Android $Abi seed ${seed}: FAILED, trace differs from $expectedPath"
            $failed.Add("$Abi seed $seed")
            continue
        }
    }

    Write-Host "Android $Abi seed ${seed}: verifying..."
    $verify = Start-HarnessRun -Mode 'verify' -TraceRemote $remoteTrace -CompletionRemote $remoteCompletion -CommonArgs $commonArgs
    if (-not $verify.Ok) {
        Write-Host "Android $Abi seed ${seed}: FAILED`n$($verify.Report)"
        $failed.Add("$Abi seed $seed")
        continue
    }
    Write-Host "Android $Abi seed ${seed}: passed"
}

if ($failed.Count -gt 0) {
    [Console]::Error.WriteLine("Android determinism failed for: $($failed -join ', ')")
    exit 1
}
Write-Host "Android determinism passed for ABI $Abi, seeds $($Seeds -join ',')."
exit 0
