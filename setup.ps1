# Makes the files that the program needs from the user's own earth.qrc. Release packages have this script in setup\, and
# the program runs it when it is started for the first time. files.txt, made by CMake, lists what the program needs.
# Prints "STEP ..." lines for the program to show, and "ERROR ..." if it fails.
param(
    [Parameter(Mandatory = $true)][string]$Qrc,
    [Parameter(Mandatory = $true)][string]$Data
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding $false } catch {}
$work = Join-Path $PSScriptRoot 'work'

function Show-Step([string]$Text) { [Console]::Out.WriteLine("STEP $Text"); [Console]::Out.Flush() }
function Clear-Work { if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force } }

$code = 0
try {
    $files = @([IO.File]::ReadAllLines((Join-Path $PSScriptRoot 'files.txt')) | Where-Object { $_ })
    try {
        Clear-Work
        foreach ($folder in $work, $Data) {
            [void][IO.Directory]::CreateDirectory($folder)
            $test = Join-Path $folder 'write-test'
            [IO.File]::WriteAllText($test, '')
            [IO.File]::Delete($test)
        }
    }
    catch { throw "This folder cannot be written to. Move the program to a folder of your own, for example in Documents. ($($_.Exception.Message))" }
    $extracted = Join-Path $work 'extracted'; $shaders = Join-Path $work 'shaders'

    Show-Step '1 of 5: reading earth.qrc'
    try { & (Join-Path $PSScriptRoot 'extract_qrc.ps1') -Path $Qrc -OutDir $extracted }
    catch { throw "earth.qrc cannot be read. It may be damaged, or not the file from the PS3. ($($_.Exception.Message))" }
    if (-not (Test-Path -LiteralPath (Join-Path $extracted 'earth\flashrom'))) { throw 'This is not the Earth visualizer''s file. It must be the earth.qrc from dev_flash\vsh\resource\qgl.' }

    Show-Step '2 of 5: converting the shaders'
    $needed = @{}
    foreach ($file in $files) { if ($file -match '^shaders/(.+)\.(vert|frag)\.') { $needed[$Matches[1] + $(if ($Matches[2] -eq 'vert') { '.vpo' } else { '.fpo' })] = $true } }
    foreach ($file in Get-ChildItem -LiteralPath $extracted -Recurse -File | Where-Object { $_.Extension -in '.vpo', '.fpo' }) {
        if (-not $needed.ContainsKey($file.FullName.Substring($extracted.Length + 1).Replace('\', '/'))) { Remove-Item -LiteralPath $file.FullName }
    }
    $global:LASTEXITCODE = 0
    & (Join-Path $PSScriptRoot 'convert_shaders.ps1') -InDir $extracted -OutDir $shaders
    if ($LASTEXITCODE) { throw 'Some shaders could not be converted.' }

    Show-Step '3 of 5: compiling the shaders'
    & (Join-Path $PSScriptRoot 'compile_shaders.ps1') -Dir $shaders
    if ($LASTEXITCODE) { throw 'Some shaders could not be compiled.' }

    Show-Step '4 of 5: converting the pictures'
    & (Join-Path $PSScriptRoot 'prepare_textures.ps1') -InDir (Join-Path $extracted 'earth\flashrom') -OutDir (Join-Path $work 'textures')

    Show-Step '5 of 5: preparing the camera paths'
    & (Join-Path $PSScriptRoot 'prepare_camera.ps1') -InDir (Join-Path $extracted 'earth') -OutDir (Join-Path $work 'camera')

    foreach ($file in $files) { if (-not (Test-Path -LiteralPath (Join-Path $work $file))) { throw "$file could not be made from this earth.qrc." } }
    # The program takes camera/main.path as the sign that everything is there, so it goes last.
    foreach ($file in @($files | Where-Object { $_ -ne 'camera/main.path' }) + 'camera/main.path') {
        $target = Join-Path $Data $file
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
        [IO.File]::Copy((Join-Path $work $file), $target, $true)
    }
}
catch {
    [Console]::Out.WriteLine('ERROR ' + ($_.Exception.Message -replace '\s+', ' '))
    $code = 1
}
try { Clear-Work } catch {}
exit $code
