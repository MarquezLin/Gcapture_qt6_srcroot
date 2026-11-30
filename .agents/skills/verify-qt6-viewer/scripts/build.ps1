<#
Builds qt6_viewer into its own build directory (default build\verify-release) so
verification never overwrites the Qt Creator build the developer runs.
Prints the path of the built qt6_viewer.exe as the last line.
#>
param(
    [string]$BuildDir,
    [string]$QtDir = 'C:\Qt\6.10.2\msvc2022_64',
    [string]$GvfgBuildDir,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build\verify-release' }

$cmake = 'C:\Qt\Tools\CMake_64\bin\cmake.exe'
$ninja = 'C:\Qt\Tools\Ninja\ninja.exe'
foreach ($tool in @($cmake, $ninja, (Join-Path $QtDir 'bin\Qt6Core.dll'))) {
    if (-not (Test-Path $tool)) { throw "Missing build tool: $tool" }
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'No Visual Studio / Build Tools with the x64 C++ toolset found.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
# vcvars looks vswhere up on PATH; without it the script still works but writes to stderr.
$env:PATH = (Split-Path $vswhere) + ';' + $env:PATH
cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2]) }
}

# Default to the GVFG SDK build the developer's Qt Creator build links, so the
# verified viewer uses the same gvfg*.dll and headers as the one they run.
if (-not $GvfgBuildDir) {
    $qtcCache = Join-Path $repo 'build\Desktop_Qt_6_10_2_MSVC2022_64bit-Release\CMakeCache.txt'
    if (Test-Path $qtcCache) {
        $line = Select-String -Path $qtcCache -Pattern '^GVFG_STANDALONE_BUILD_DIR:PATH=(.+)$' | Select-Object -First 1
        if ($line) { $GvfgBuildDir = $line.Matches[0].Groups[1].Value }
    }
}

if ($Clean -and (Test-Path $BuildDir)) { Remove-Item -Recurse -Force $BuildDir }

$configure = @('-S', $repo, '-B', $BuildDir, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_PREFIX_PATH=$QtDir",
    "-DCMAKE_MAKE_PROGRAM=$ninja", '-DGVFG_VIEWER_ENABLE_CONSOLE=ON')
if ($GvfgBuildDir) { $configure += "-DGVFG_STANDALONE_BUILD_DIR=$GvfgBuildDir" }

& $cmake @configure
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
& $cmake --build $BuildDir --target qt6_viewer
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }

$used = Select-String -Path (Join-Path $BuildDir 'CMakeCache.txt') -Pattern '^GVFG_STANDALONE_BUILD_DIR:PATH=(.*)$' | Select-Object -First 1
Write-Host "GVFG SDK build used: $($used.Matches[0].Groups[1].Value)"
$exe = Join-Path $BuildDir 'bin\qt6_viewer.exe'
if (-not (Test-Path $exe)) { throw "Build finished but $exe is missing" }
$exe
