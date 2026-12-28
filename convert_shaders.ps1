# Converts every PS3 .vpo/.fpo shader under InDir to GLSL (.vert/.frag), HLSL for SDL_GPU (.hlsl, with a
# .layout file listing its samplers and uniforms) and an assembly listing (.asm).
param(
    [Parameter(Mandatory = $true)][string]$InDir,
    [Parameter(Mandatory = $true)][string]$OutDir
)
$ErrorActionPreference = 'Stop'
Add-Type -Path (Join-Path $PSScriptRoot 'tools\RsxShaderConverter.cs') -ReferencedAssemblies System.Core

$InDir = (Resolve-Path -LiteralPath $InDir).ProviderPath.TrimEnd('\')
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$files = @(Get-ChildItem -LiteralPath $InDir -Recurse -File | Where-Object { $_.Extension -in '.vpo', '.fpo' })
if (-not $files) { throw "No .vpo or .fpo files found under $InDir" }

$ok = 0; $failed = 0; $warnings = 0
foreach ($file in $files) {
    $relative = $file.FullName.Substring($InDir.Length + 1)
    try {
        $shader = [RsxShaderConverter]::Convert([IO.File]::ReadAllBytes($file.FullName), $relative.Replace('\', '/'))
    } catch {
        Write-Host "FAILED  $relative : $($_.Exception.GetBaseException().Message)"
        $failed++
        continue
    }
    $target = Join-Path $OutDir $relative
    [void][IO.Directory]::CreateDirectory((Split-Path $target))
    $extension = if ($shader.IsFragment) { '.frag' } else { '.vert' }
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($target, $extension), $shader.Glsl)
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($target, "$extension.hlsl"), $shader.Hlsl)
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($target, "$extension.layout"), $shader.Layout)
    [IO.File]::WriteAllText("$target.asm", $shader.Asm)
    foreach ($w in $shader.Warnings) { Write-Host "WARNING $relative : $w"; $warnings++ }
    $ok++
}
"Converted $ok of $($files.Count) shaders to $OutDir ($failed failed, $warnings warnings)"
if ($failed) { exit 1 }
