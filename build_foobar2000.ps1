# Builds the foobar2000 component, a panel that shows the Earth. The result is build\foobar2000\foo_ps3_earth-v<version>.fb2k-component,
# for foobar2000 2.x (64-bit). It has none of Sony's files: the panel asks for the user's own earth.qrc.
#
# It needs Visual Studio with "Desktop development with C++", the foobar2000 SDK unpacked in the folder -Sdk, and the portable
# tools in toolchain\. The first time takes a few minutes, because it also builds SDL and the SDK.
param([string]$Sdk = $env:FOOBAR2000_SDK)
$ErrorActionPreference = 'Stop'
$tools = Join-Path $PSScriptRoot 'toolchain'
$build = Join-Path $PSScriptRoot 'build\foobar2000'
$cmake = Get-ChildItem "$tools\cmake-*\bin\cmake.exe" | Select-Object -Last 1
$dxc = Get-ChildItem "$tools\dxc-*" -Directory | Select-Object -Last 1
if (-not $cmake -or -not $dxc) { throw 'toolchain\ must contain cmake-* and dxc-*' }
if (-not $Sdk -and (Test-Path "$build\CMakeCache.txt")) {   # the one from last time
    $Sdk = (Select-String -Path "$build\CMakeCache.txt" -Pattern '^FOOBAR2000_SDK:PATH=(.+)').Matches[0].Groups[1].Value
}
if (-not $Sdk -or -not (Test-Path -LiteralPath "$Sdk\foobar2000\SDK\foobar2000.h")) { throw 'Give the folder of the unpacked foobar2000 SDK with -Sdk' }
$list = Join-Path $PSScriptRoot 'build\windows-x64\files.txt'   # which files setup.ps1 has to make
if (-not (Test-Path $list)) { throw 'Run build.ps1 first' }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$found = if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion }
if (-not $found) { throw 'Install Visual Studio with "Desktop development with C++"' }
$major = [int]($found -split '\.')[0]
$generator = & $cmake.FullName --help | Select-String "(Visual Studio $major \d+)" | ForEach-Object { $_.Matches[0].Value } | Select-Object -First 1
if (-not $generator) { throw "This CMake does not know Visual Studio $major" }

& $cmake.FullName -S "$PSScriptRoot\foobar2000" -B $build -G $generator -A x64 "-DFOOBAR2000_SDK=$($Sdk.Replace('\', '/'))"
if ($LASTEXITCODE) { throw 'configuring failed' }
& $cmake.FullName --build $build --config Release --parallel --target foo_ps3_earth -- /v:m /nologo
if ($LASTEXITCODE) { throw 'build failed' }

# A component file is a zip. foobar2000 copies what is in x64\ to a folder of its own.
$version = (Select-String -Path "$PSScriptRoot\CMakeLists.txt" -Pattern '^project\(PS3Earth VERSION ([\d.]+)').Matches[0].Groups[1].Value
$files = [ordered]@{ 'foo_ps3_earth.dll' = "$build\Release\foo_ps3_earth.dll" }
foreach ($file in Get-ChildItem "$PSScriptRoot\src\shaders\*" -Include *.spv, *.dxil, *.layout) { $files["shaders/$($file.Name)"] = $file.FullName }
foreach ($name in 'setup.ps1', 'extract_qrc.ps1', 'convert_shaders.ps1', 'compile_shaders.ps1', 'prepare_textures.ps1', 'prepare_camera.ps1') { $files["setup/$name"] = "$PSScriptRoot\$name" }
$files['setup/files.txt'] = $list
$files['setup/tools/RsxShaderConverter.cs'] = "$PSScriptRoot\tools\RsxShaderConverter.cs"
foreach ($name in 'dxc.exe', 'dxcompiler.dll') { $files["setup/toolchain/$($dxc.Name)/bin/x64/$name"] = "$($dxc.FullName)\bin\x64\$name" }
$files['licenses/PS3-Earth-Visualizer.txt'] = "$PSScriptRoot\LICENSE"
$files['licenses/SDL3.txt'] = "$build\_deps\sdl3-src\LICENSE.txt"
$files['licenses/DirectXShaderCompiler.txt'] = "$($dxc.FullName)\LICENSE-LLVM.txt"
$files['licenses/foobar2000-SDK.txt'] = "$Sdk\sdk-license.txt"
$files['licenses/pfc.txt'] = "$Sdk\pfc\pfc-license.txt"

# Make sure that none of Sony's files are in it, under any name.
$sony = @{}
foreach ($file in @(Get-Item "$PSScriptRoot\earth.qrc" -ErrorAction SilentlyContinue) +
    @('extracted', 'shaders', 'textures', 'camera' | ForEach-Object { Get-ChildItem "$PSScriptRoot\$_" -Recurse -File -ErrorAction SilentlyContinue })) {
    if ($file.Length -ge 200) { $sony[(Get-FileHash -LiteralPath $file.FullName).Hash] = $file.Name }
}
foreach ($file in $files.Values) { if ($sony.ContainsKey((Get-FileHash -LiteralPath $file).Hash)) { throw "$file is from Sony and must not be shared" } }

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$package = "$build\foo_ps3_earth-v$version.fb2k-component"
if (Test-Path $package) { Remove-Item $package }
$zip = [IO.Compression.ZipFile]::Open($package, 'Create')
try { foreach ($name in $files.Keys) { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $files[$name], "x64/$name") } }
finally { $zip.Dispose() }
"Checked: it contains none of the $($sony.Count) files from Sony"
"Built $package"
