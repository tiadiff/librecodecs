<#
.SYNOPSIS
    Builds LibreCodecs, ready to install, into the folder dist.

.DESCRIPTION
    Needs Git and Visual Studio 2022 or later with "Desktop development with C++". Everything else is
    downloaded into the folder build, in the versions the project is tested with. The first run compiles
    FFmpeg, which takes a while; vcpkg keeps the result for the next ones.

.EXAMPLE
    .\build.ps1
    .\dist\lcctl.exe install

.EXAMPLE
    .\build.ps1 -Test
#>
[CmdletBinding()]
param(
    # Run the tests as well.
    [switch]$Test,

    # Leave out the version for 32-bit programs.
    [switch]$SkipX86
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ($root -match '\s') { throw "FFmpeg cannot be built in a folder with spaces in its path: $root" }

function Assert-Success([string]$step) {
    if ($LASTEXITCODE -ne 0) { throw "$step failed with exit code $LASTEXITCODE." }
}

function New-Folder([string]$path) {
    (New-Item -ItemType Directory -Force (Join-Path $root $path)).FullName
}

function Find-VisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $path = if (Test-Path $vswhere) {
        & $vswhere -latest -products * -version '[17.0,' -property installationPath `
            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 Microsoft.VisualStudio.Component.VC.CMake.Project
    }
    if (-not $path) { throw 'Visual Studio 2022 or later with "Desktop development with C++" is needed.' }
    $path
}

# The dependencies come from one particular state of vcpkg, so that every build uses the same ones.
function Get-Vcpkg {
    $configuration = Get-Content (Join-Path $root 'vcpkg-configuration.json') -Raw | ConvertFrom-Json
    $wanted = $configuration.'default-registry'.baseline
    $folder = Join-Path $root 'build\vcpkg'
    $current = if (Test-Path "$folder\vcpkg.exe") { git -C $folder rev-parse HEAD }
    if ($current -ne $wanted) {
        Write-Host 'Downloading vcpkg'
        git init --quiet $folder
        Assert-Success 'git init'
        git -C $folder fetch --quiet --depth 1 https://github.com/microsoft/vcpkg $wanted
        Assert-Success 'git fetch'
        git -C $folder -c advice.detachedHead=false checkout --quiet --force FETCH_HEAD
        Assert-Success 'git checkout'
        # Its messages would become a part of what this function returns.
        & "$folder\bootstrap-vcpkg.bat" -disableMetrics | Out-Host
        Assert-Success 'The preparation of vcpkg'
    }
    $folder
}

function Build-Architecture([string]$preset, [string]$toolset) {
    Write-Host "Building the $preset version"
    # Only Windows, Git and Visual Studio are in the path: programs of others with the same names, such as the
    # link.exe and cmake.exe of MSYS2, would get in the way.
    $path = @(
        "$visualStudio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
        "$visualStudio\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
        "$env:SystemRoot\System32"
        $env:SystemRoot
        "$env:SystemRoot\System32\Wbem"
        "$env:SystemRoot\System32\WindowsPowerShell\v1.0"
        Split-Path (Get-Command git -CommandType Application | Select-Object -First 1).Source
    )
    $commands = @(
        "set `"PATH=$($path -join ';')`""
        "call `"$visualStudio\VC\Auxiliary\Build\vcvarsall.bat`" $toolset >nul"
        "cmake --preset $preset"
        "cmake --build --preset $preset"
        if ($Test) { "ctest --preset $preset" }
    )
    # A script of its own, so that the variables of the compiler do not stay in this session.
    $script = Join-Path $root "build\build-$preset.cmd"
    Set-Content $script (@('@echo off') + ($commands | ForEach-Object { "$_ || exit /b 1" }))
    & $env:ComSpec /c $script
    Assert-Success "The $preset build"
}

# Where vcpkg keeps what it needs more than once.
$vcpkgFolders = @{
    VCPKG_DOWNLOADS            = 'build\downloads'
    VCPKG_DEFAULT_BINARY_CACHE = 'build\cache'
    X_VCPKG_REGISTRIES_CACHE   = 'build\registries'
}

$visualStudio = Find-VisualStudio
$previousLocation = Get-Location
$previousVariables = @{}
foreach ($name in @('VCPKG_ROOT') + $vcpkgFolders.Keys) {
    $previousVariables[$name] = [Environment]::GetEnvironmentVariable($name)
}
try {
    Set-Location $root
    $env:VCPKG_ROOT = Get-Vcpkg
    # Everything stays in this folder, unless you have a place for it already.
    foreach ($name in $vcpkgFolders.Keys) {
        if (-not $previousVariables[$name]) { Set-Item "Env:$name" (New-Folder $vcpkgFolders[$name]) }
    }
    Build-Architecture 'x64' 'x64'
    if (-not $SkipX86) { Build-Architecture 'x86' 'x64_x86' }

    $dist = Join-Path $root 'dist'
    Remove-Item $dist -Recurse -Force -ErrorAction Ignore
    New-Item -ItemType Directory $dist | Out-Null
    Copy-Item 'build\x64\bin\librecodecs.dll', 'build\x64\bin\lcctl.exe' $dist
    Copy-Item 'tools\install.cmd', 'THIRD-PARTY-NOTICES.txt' $dist
    Copy-Item 'LICENSE' "$dist\LICENSE.txt"
    if (-not $SkipX86) {
        New-Item -ItemType Directory "$dist\x86" | Out-Null
        Copy-Item 'build\x86\bin\librecodecs.dll' "$dist\x86"
    }
    Write-Host "`nReady. To install the codecs:  $dist\lcctl.exe install"
}
finally {
    foreach ($name in $previousVariables.Keys) {
        Set-Item "Env:$name" $previousVariables[$name] # removes it when there was none
    }
    Set-Location $previousLocation
}
