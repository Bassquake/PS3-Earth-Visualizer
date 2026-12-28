# Builds the program with CMake and the portable tools in toolchain\. The result is build\windows-<arch>\bin.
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

# src\shaders also keeps compiled shaders, which Linux builds use as they are. Refresh them when their source is newer.
$shaders = Join-Path $PSScriptRoot 'src\shaders'
$old = Get-ChildItem "$shaders\*.hlsl" | Where-Object {
    foreach ($type in 'spv', 'dxil') {
        $binary = Get-Item ($_.FullName -replace 'hlsl$', $type) -ErrorAction SilentlyContinue
        if (-not $binary -or $binary.LastWriteTime -lt $_.LastWriteTime) { $true; break }
    }
}
if ($old -and (Test-Path "$tools\dxc-*")) {
    "Refreshing the compiled shaders in src\shaders. Commit them together with their source."
    $global:LASTEXITCODE = 0
    & (Join-Path $PSScriptRoot 'compile_shaders.ps1') -Dir $shaders
    if ($LASTEXITCODE) { throw 'compiling the shaders failed' }
}
elseif ($old) { Write-Warning 'The compiled shaders in src\shaders are older than their source, and toolchain\ has no dxc-* to refresh them.' }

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
"Built $PSScriptRoot\build\windows-$Arch\bin\ps3-earth-visualizer.exe"
