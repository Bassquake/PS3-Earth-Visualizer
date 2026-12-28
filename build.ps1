# Builds the program with CMake and the portable tools in toolchain\. The result is build\windows-<arch>\bin.
# -Package also makes a zip to share: without the files made from earth.qrc, which setup.ps1 makes on the user's PC.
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

        # Make sure that none of Sony's files are in it, under any name.
        $folder = Join-Path $PSScriptRoot "build\windows-$Arch"
        $sony = @{}
        $names = @([IO.File]::ReadAllLines("$folder\files.txt") | Where-Object { $_ })
        $sources = @($names | ForEach-Object { Get-Item -LiteralPath "$folder\bin\data\$_" }) + @(Get-Item "$PSScriptRoot\earth.qrc" -ErrorAction SilentlyContinue) +
            @(Get-ChildItem "$PSScriptRoot\extracted" -Recurse -File -ErrorAction SilentlyContinue)
        foreach ($file in $sources) { if ($file.Length -ge 200) { $sony[(Get-FileHash -LiteralPath $file.FullName).Hash] = $file.Name } }
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $made = Get-ChildItem "$folder\ps3-earth-v*-windows-$Arch.zip" | Sort-Object LastWriteTime | Select-Object -Last 1
        $zip = [IO.Compression.ZipFile]::OpenRead($made.FullName)
        try {
            $found = @(foreach ($entry in $zip.Entries) {
                $stream = $entry.Open()
                $hash = (Get-FileHash -InputStream $stream).Hash
                $stream.Dispose()
                if ($sony.ContainsKey($hash) -or ($entry.FullName -replace '^data/', '') -in $names) { $entry.FullName }
            })
        }
        finally { $zip.Dispose() }
        if ($found) { throw "$($made.Name) must not be shared, it contains files from Sony: $($found -join ', ')" }
        "Checked $($made.Name): it contains none of the $($sony.Count) files from Sony"
    }
}
finally {
    Pop-Location
    $env:PATH = $oldPath
}
"Built $PSScriptRoot\build\windows-$Arch\bin\ps3-earth-visualizer.exe"
