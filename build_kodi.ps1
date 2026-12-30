# Builds the Kodi add-on, a music visualization that shows the Earth. The result is
# build\kodi\ps3-earth-v<version>-kodi-windows-x64.zip, for Kodi 21 (64-bit). It has none of Sony's files: the user
# chooses earth.qrc in the settings.
#
# It needs Visual Studio with "Desktop development with C++", CMake and dxc in toolchain\, and in -DevKit the folder
# xbmc/addons/kodi-dev-kit/include of Kodi's source, from https://github.com/xbmc/xbmc.
param([string]$DevKit = (Join-Path $PSScriptRoot 'toolchain\kodi-dev-kit-21.3\include'))
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build\kodi'
$cmake = Get-ChildItem "$PSScriptRoot\toolchain\cmake-*\bin\cmake.exe" | Select-Object -Last 1
$dxc = Get-ChildItem "$PSScriptRoot\toolchain\dxc-*" -Directory | Select-Object -Last 1
if (-not $cmake -or -not $dxc) { throw 'toolchain\ must contain cmake-* and dxc-*' }
$list = Join-Path $PSScriptRoot 'build\windows-x64\files.txt'   # which files setup.ps1 has to make
if (-not (Test-Path $list)) { throw 'Run build.ps1 first' }
if (-not (Test-Path -LiteralPath "$DevKit\kodi\AddonBase.h")) { throw 'Give the include folder of the Kodi development kit with -DevKit' }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$found = if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion }
if (-not $found) { throw 'Install Visual Studio with "Desktop development with C++"' }
$major = [int]($found -split '\.')[0]
$generator = & $cmake.FullName --help | Select-String "(Visual Studio $major \d+)" | ForEach-Object { $_.Matches[0].Value } | Select-Object -First 1
if (-not $generator) { throw "This CMake does not know Visual Studio $major" }

& $cmake.FullName -S "$PSScriptRoot\kodi" -B $build -G $generator -A x64 "-DKODI_DEV_KIT=$($DevKit.Replace('\', '/'))"
if ($LASTEXITCODE) { throw 'configuring failed' }
& $cmake.FullName --build $build --config Release --parallel --target visualization.ps3earth -- /v:m /nologo
if ($LASTEXITCODE) { throw 'build failed' }

$version = (Select-String -Path "$PSScriptRoot\CMakeLists.txt" -Pattern '^project\(PS3Earth VERSION ([\d.]+)').Matches[0].Groups[1].Value
$files = [ordered]@{ 'addon.xml' = "$build\addon.xml"; 'visualization.ps3earth.dll' = "$build\Release\visualization.ps3earth.dll" }
$files['resources/settings.xml'] = "$PSScriptRoot\kodi\resources\settings.xml"
$files['resources/icon.png'] = "$PSScriptRoot\src\icon.png"
$files['resources/language/resource.language.en_gb/strings.po'] = "$PSScriptRoot\kodi\resources\language\resource.language.en_gb\strings.po"
foreach ($file in Get-ChildItem "$PSScriptRoot\src\shaders\*" -Include *.spv, *.layout) { $files["data/shaders/$($file.Name)"] = $file.FullName }
foreach ($name in 'setup.ps1', 'extract_qrc.ps1', 'convert_shaders.ps1', 'compile_shaders.ps1', 'prepare_textures.ps1', 'prepare_camera.ps1') { $files["setup/$name"] = "$PSScriptRoot\$name" }
[IO.File]::WriteAllLines("$build\files.txt", @([IO.File]::ReadAllLines($list) | Where-Object { $_ -and $_ -notlike '*.dxil' }))   # it draws with Vulkan
$files['setup/files.txt'] = "$build\files.txt"
$files['setup/tools/RsxShaderConverter.cs'] = "$PSScriptRoot\tools\RsxShaderConverter.cs"
foreach ($name in 'dxc.exe', 'dxcompiler.dll') { $files["setup/toolchain/$($dxc.Name)/bin/x64/$name"] = "$($dxc.FullName)\bin\x64\$name" }
$files['licenses/LICENSES.txt'] = "$PSScriptRoot\kodi\LICENSES.txt"
$files['licenses/GPL-2.0.txt'] = "$PSScriptRoot\kodi\GPL-2.0.txt"
$files['licenses/PS3-Earth-Visualizer.txt'] = "$PSScriptRoot\LICENSE"
$files['licenses/SDL3.txt'] = "$build\_deps\sdl3-src\LICENSE.txt"
$files['licenses/DirectXShaderCompiler.txt'] = "$($dxc.FullName)\LICENSE-LLVM.txt"

# Make sure that none of Sony's files are in it, under any name.
$sony = @{}
foreach ($file in @(Get-Item "$PSScriptRoot\earth.qrc" -ErrorAction SilentlyContinue) +
    @('extracted', 'shaders', 'textures', 'camera' | ForEach-Object { Get-ChildItem "$PSScriptRoot\$_" -Recurse -File -ErrorAction SilentlyContinue })) {
    if ($file.Length -ge 200) { $sony[(Get-FileHash -LiteralPath $file.FullName).Hash] = $file.Name }
}
foreach ($file in $files.Values) { if ($sony.ContainsKey((Get-FileHash -LiteralPath $file).Hash)) { throw "$file is from Sony and must not be shared" } }

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$package = "$build\ps3-earth-v$version-kodi-windows-x64.zip"
if (Test-Path $package) { Remove-Item $package }
$zip = [IO.Compression.ZipFile]::Open($package, 'Create')
try { foreach ($name in $files.Keys) { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $files[$name], "visualization.ps3earth/$name") } }
finally { $zip.Dispose() }
"Checked: it contains none of the $($sony.Count) files from Sony"
"Built $package"
