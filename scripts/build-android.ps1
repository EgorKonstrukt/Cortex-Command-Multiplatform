param(
    [string[]]$Abi = @('x86_64'),
    [ValidateSet('assembleDebug', 'assembleRelease', 'bundleRelease')]
    [string]$Task = 'assembleDebug',
    [string]$SdkDir = '',
    [string]$NdkDir = '',
    [string]$JavaHome = '',
    [string]$VersionName = '',
    [string]$VersionCode = '',
    [switch]$SkipGradle
)

$ErrorActionPreference = 'Stop'
$Abi = @($Abi | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($Abi.Count -eq 0) {
    throw 'At least one Android ABI is required. Supported: x86_64, arm64-v8a.'
}
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$androidDir = Join-Path $repoRoot 'android'
$buildRoot = Join-Path $repoRoot 'build-android'
$exeSuffix = if ($IsWindows -or $env:OS -eq 'Windows_NT') { '.exe' } else { '' }

if ($VersionName) { $env:CCCP_VERSION_NAME = $VersionName }
if ($VersionCode) { $env:CCCP_VERSION_CODE = $VersionCode }

if (-not $SkipGradle -and $Task -ne 'assembleDebug') {
    $missingSigning = @()
    if (-not $env:CCCP_ANDROID_KEYSTORE_PATH) { $missingSigning += 'CCCP_ANDROID_KEYSTORE_PATH' }
    if (-not $env:CCCP_ANDROID_KEYSTORE_PASSWORD) { $missingSigning += 'CCCP_ANDROID_KEYSTORE_PASSWORD' }
    if (-not $env:CCCP_ANDROID_KEY_ALIAS) { $missingSigning += 'CCCP_ANDROID_KEY_ALIAS' }
    if (-not $env:CCCP_ANDROID_KEY_PASSWORD) { $missingSigning += 'CCCP_ANDROID_KEY_PASSWORD' }
    if ($missingSigning.Count -gt 0) {
        throw "Release signing is not configured. Set $($missingSigning -join ', ') before building task '$Task'. The CI workflow maps these from ANDROID_KEYSTORE_* secrets."
    }
    if (-not (Test-Path -LiteralPath $env:CCCP_ANDROID_KEYSTORE_PATH)) {
        throw 'CCCP_ANDROID_KEYSTORE_PATH does not point to a readable keystore file.'
    }
    $env:CCCP_ANDROID_KEYSTORE_PATH = (Resolve-Path -LiteralPath $env:CCCP_ANDROID_KEYSTORE_PATH).Path
}

function Find-Executable([string]$primary, [string]$name, [string[]]$fallbacks = @()) {
    if ($primary -and (Test-Path $primary)) { return $primary }
    foreach ($candidate in $fallbacks) {
        if ($candidate -and (Test-Path $candidate)) { return $candidate }
    }
    $command = Get-Command $name -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    throw "Required tool '$name' was not found. Pass its path or install it."
}

if (-not $SdkDir) {
    if ($env:ANDROID_HOME) { $SdkDir = $env:ANDROID_HOME }
    elseif ($env:ANDROID_SDK_ROOT) { $SdkDir = $env:ANDROID_SDK_ROOT }
    elseif ($env:LOCALAPPDATA -and (Test-Path (Join-Path $env:LOCALAPPDATA 'Android/Sdk'))) { $SdkDir = Join-Path $env:LOCALAPPDATA 'Android/Sdk' }
    elseif ($env:HOME -and (Test-Path (Join-Path $env:HOME 'Android/Sdk'))) { $SdkDir = Join-Path $env:HOME 'Android/Sdk' }
    else { throw 'Android SDK not found. Set ANDROID_HOME or pass -SdkDir.' }
}
if (-not (Test-Path $SdkDir)) { throw "Android SDK directory does not exist: $SdkDir" }

if (-not $NdkDir) {
    # Prefer the pinned NDK installed in the SDK over ambient ANDROID_NDK_HOME/ROOT variables,
    # which hosted CI images may point at a preinstalled older NDK.
    if (Test-Path (Join-Path $SdkDir 'ndk/30.0.16248370')) { $NdkDir = Join-Path $SdkDir 'ndk/30.0.16248370' }
    elseif ($env:ANDROID_NDK_HOME) { $NdkDir = $env:ANDROID_NDK_HOME }
    elseif ($env:ANDROID_NDK_ROOT) { $NdkDir = $env:ANDROID_NDK_ROOT }
    else {
        $ndkRoot = Join-Path $SdkDir 'ndk'
        $latest = Get-ChildItem $ndkRoot -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
        if (-not $latest) { throw 'Android NDK not found. Set ANDROID_NDK_HOME or pass -NdkDir.' }
        $NdkDir = $latest.FullName
    }
}
if (-not (Test-Path $NdkDir)) { throw "Android NDK directory does not exist: $NdkDir" }

if (-not $JavaHome) {
    if ($env:JAVA_HOME -and (Test-Path $env:JAVA_HOME)) { $JavaHome = $env:JAVA_HOME }
    elseif (Test-Path 'C:/Program Files/Eclipse Adoptium/jdk-21.0.12.8-hotspot') { $JavaHome = 'C:/Program Files/Eclipse Adoptium/jdk-21.0.12.8-hotspot' }
    elseif (Test-Path 'C:/Program Files/Android/Android Studio/jbr') { $JavaHome = 'C:/Program Files/Android/Android Studio/jbr' }
}

$cmakeCandidate = Join-Path $SdkDir 'cmake/3.31.6/bin/cmake'
$cmake = Find-Executable ($cmakeCandidate + $exeSuffix) 'cmake' @(($cmakeCandidate))
$ninjaCandidate = Join-Path $SdkDir 'cmake/3.31.6/bin/ninja'
$ninja = Find-Executable ($ninjaCandidate + $exeSuffix) 'ninja' @(($ninjaCandidate))
$meson = Find-Executable '' 'meson'

$prebuiltRoot = Join-Path $NdkDir 'toolchains/llvm/prebuilt'
$prebuilt = Get-ChildItem $prebuiltRoot -Directory | Select-Object -First 1
if (-not $prebuilt) { throw "No LLVM prebuilt toolchain found in $prebuiltRoot" }
$toolchainBin = Join-Path $prebuilt.FullName 'bin'

$abiTable = @{
    'x86_64'    = @{ Triple = 'x86_64-linux-android24'; CpuFamily = 'x86_64'; LibDir = 'x86_64-linux-android' }
    'arm64-v8a' = @{ Triple = 'aarch64-linux-android24'; CpuFamily = 'aarch64'; LibDir = 'aarch64-linux-android' }
}

New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null

# Start each build with a clean jniLibs tree so stale native libraries (for example old
# libfmod*.so files or libraries from an ABI that is not part of this build) are never packaged.
$jniLibsRoot = Join-Path $buildRoot 'jniLibs'
if (Test-Path -LiteralPath $jniLibsRoot) {
    Remove-Item -LiteralPath $jniLibsRoot -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $jniLibsRoot | Out-Null

foreach ($currentAbi in $Abi) {
    if (-not $abiTable.ContainsKey($currentAbi)) { throw "Unsupported ABI '$currentAbi'. Supported: x86_64, arm64-v8a." }
    $config = $abiTable[$currentAbi]
    Write-Host "=== Building Android $currentAbi (target $($config.Triple)) ==="

    # 1. SDL3 shared library via its CMake project.
    $sdlBuild = Join-Path $buildRoot "sdl3-$currentAbi"
    if (-not (Test-Path (Join-Path $sdlBuild 'build.ninja'))) {
        & $cmake -G Ninja -S (Join-Path $repoRoot 'external/sources/SDL3-3.2.10') -B $sdlBuild `
            "-DCMAKE_MAKE_PROGRAM=$ninja" `
            "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $NdkDir 'build/cmake/android.toolchain.cmake')" `
            "-DANDROID_ABI=$currentAbi" '-DANDROID_PLATFORM=android-24' '-DCMAKE_BUILD_TYPE=Release' `
            '-DSDL_SHARED=ON' '-DSDL_STATIC=OFF' '-DSDL_TEST_LIBRARY=OFF' '-DSDL_TESTS=OFF' '-DSDL_EXAMPLES=OFF' '-DSDL_INSTALL=OFF'
        if ($LASTEXITCODE -ne 0) { throw 'SDL3 CMake configure failed.' }
    }
    & $ninja -C $sdlBuild
    if ($LASTEXITCODE -ne 0) { throw 'SDL3 build failed.' }

    # 2. Meson cross file for the game.
    $sdlBuildPosix = ($sdlBuild -replace '\\', '/')
    $toolchainBinPosix = ($toolchainBin -replace '\\', '/')
    $crossFile = Join-Path $buildRoot "cross-$currentAbi.ini"
    @"
[binaries]
c = ['$toolchainBinPosix/clang$exeSuffix', '--target=$($config.Triple)']
cpp = ['$toolchainBinPosix/clang++$exeSuffix', '--target=$($config.Triple)']
ar = '$toolchainBinPosix/llvm-ar$exeSuffix'
strip = '$toolchainBinPosix/llvm-strip$exeSuffix'
ranlib = '$toolchainBinPosix/llvm-ranlib$exeSuffix'

[properties]
needs_exe_wrapper = true
sdl3_dir = '$sdlBuildPosix'

[host_machine]
system = 'android'
cpu_family = '$($config.CpuFamily)'
cpu = '$($config.CpuFamily)'
endian = 'little'
"@ | Set-Content -Path $crossFile -Encoding ascii

    $gameBuild = Join-Path $buildRoot "game-$currentAbi"
    if (-not (Test-Path (Join-Path $gameBuild 'build.ninja'))) {
        & $meson setup $gameBuild $repoRoot '--cross-file' $crossFile '-Dbuildtype=release' '-Dtracy_enable=false' '-Dtracy:tracy_enable=false' '-Dtracy_on_demand=false' '-Dtracy:on_demand=false'
        if ($LASTEXITCODE -ne 0) { throw 'Meson configure failed.' }
    }
    & $meson compile -C $gameBuild
    if ($LASTEXITCODE -ne 0) { throw 'Game build failed.' }

    # 3. Collect native libraries for Gradle (build-android/jniLibs/<abi>).
    $jniAbiDir = Join-Path $buildRoot "jniLibs/$currentAbi"
    New-Item -ItemType Directory -Force -Path $jniAbiDir | Out-Null
    Copy-Item (Join-Path $gameBuild 'libmain.so') $jniAbiDir -Force
    Copy-Item (Join-Path $sdlBuild 'libSDL3.so') $jniAbiDir -Force
    $cxxShared = Join-Path $NdkDir "toolchains/llvm/prebuilt/$($prebuilt.Name)/sysroot/usr/lib/$($config.LibDir)/libc++_shared.so"
    if (Test-Path $cxxShared) { Copy-Item $cxxShared $jniAbiDir -Force }
}

if (-not $SkipGradle) {
    if (-not $JavaHome) {
        $env:JAVA_HOME = ''
    } else {
        # The variable is read by the Gradle wrapper script.
        $env:JAVA_HOME = $JavaHome
    }
    $env:ANDROID_HOME = $SdkDir
    $gradlew = if ($IsWindows -or $env:OS -eq 'Windows_NT') { Join-Path $androidDir 'gradlew.bat' } else { Join-Path $androidDir 'gradlew' }
    Push-Location $androidDir
    try {
        # --no-daemon ensures the Gradle process exits when the build ends instead of
        # leaving a daemon that inherits the stdout pipe and keeps the wrapper alive.
        if ($IsWindows -or $env:OS -eq 'Windows_NT') {
            & $gradlew '--no-daemon' '--console=plain' $Task
        } else {
            & chmod +x $gradlew
            & $gradlew '--no-daemon' '--console=plain' $Task
        }
        if ($LASTEXITCODE -ne 0) { throw "Gradle task $Task failed." }
    } finally {
        Pop-Location
    }
    Get-ChildItem (Join-Path $androidDir 'app/build/outputs') -Recurse -Include '*.apk', '*.aab' | Select-Object FullName, Length
}
