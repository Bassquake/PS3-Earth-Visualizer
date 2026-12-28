# Builds the globe with CMake and the portable tools in toolchain\. The result is build\windows-<arch>\bin.
# -Package also makes a zip of it.
param(
    [ValidateSet('x64', 'arm64')][string]$Arch = 'x64',
    [switch]$Package
)
$ErrorActionPreference = 'Stop'
$tools = Join-Path $PSScriptRoot 'toolchain'
$cmake = Get-ChildItem "$tools\cmake-*\bin\cmake.exe" | Select-Object -Last 1
$ninja = Get-ChildItem "$tools\ninja-*\ninja.exe" | Select-Object -Last 1
if (-not $cmake -or -not $ninja) { throw 'toolchain\ must contain cmake-* and ninja-*' }

$oldPath = $env:PATH
$env:PATH = "$($ninja.DirectoryName);$env:PATH"
Push-Location $PSScriptRoot
try {
    & $cmake.FullName --preset "windows-$Arch"
    if ($LASTEXITCODE) { throw 'configuring failed' }
    & $cmake.FullName --build --preset "windows-$Arch"
    if ($LASTEXITCODE) { throw 'build failed' }
    if ($Package) {
        & (Join-Path $cmake.DirectoryName 'cpack.exe') --preset "windows-$Arch"
        if ($LASTEXITCODE) { throw 'packaging failed' }
    }
}
finally {
    Pop-Location
    $env:PATH = $oldPath
}
"Built $PSScriptRoot\build\windows-$Arch\bin\globe.exe"
