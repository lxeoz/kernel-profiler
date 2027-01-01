<#
.SYNOPSIS
Builds Kernel Profiler.

.DESCRIPTION
Needs the C++ tools of Visual Studio, CMake and Ninja. The programs are left in build\Release, or in the folder of the
configuration.

.PARAMETER Config
Release, the default, or Debug.

.PARAMETER BuildDir
Where to build. By default, a folder in build with the name of the configuration.

.PARAMETER Target
Only these programs, such as kprof or kprof-gui. By default, everything.

.PARAMETER Jobs
How many files to compile at once. By default, as many as Ninja chooses.

.PARAMETER Test
Runs the unit tests after building. They are in the tests folder, which is not part of the repository.

.PARAMETER Asan
Checks every access to memory with AddressSanitizer, which is an optional part of Visual Studio. Builds everything but the
window, in build\Asan.

.EXAMPLE
.\build.ps1

.EXAMPLE
.\build.ps1 -Config Debug -Target kprof
#>
param(
    [ValidateSet('Release','Debug')][string]$Config = 'Release',
    [string]$BuildDir = (Join-Path $PSScriptRoot "build\$(if ($Asan) { 'Asan' } else { $Config })"),
    [string[]]$Target = @('all'),
    [int]$Jobs = 0,
    [switch]$Test,
    [switch]$Asan
)
$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
foreach ($tool in 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool is not on the PATH (winget install Kitware.CMake Ninja-build.Ninja)." }
}
if (-not $vs) { throw 'The Visual Studio C++ tools were not found.' }
if ($Test -and -not (Test-Path (Join-Path $PSScriptRoot 'tests\CMakeLists.txt'))) { throw 'There is no tests folder: it is not part of the repository.' }

$cmd = "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && " +
       "cmake -S `"$PSScriptRoot`" -B `"$BuildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$Config $(if ($Asan) { '-DKPROF_ASAN=ON -DKPROF_GUI=OFF' }) && " +
       "cmake --build `"$BuildDir`" --target $(($Target -split ',') -join ' ')"
if ($Jobs) { $cmd += " -j $Jobs" }
if ($Test) { $cmd += " && ctest --test-dir `"$BuildDir`" --output-on-failure -j 4" }
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "The build$(if ($Test) { ' or the tests' }) failed ($LASTEXITCODE)." }
