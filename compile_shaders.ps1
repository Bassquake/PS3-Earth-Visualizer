# Compiles every .hlsl file under the given folders for SDL_GPU: .spv for Vulkan (Linux, Windows) and .dxil for Direct3D 12.
param([string[]]$Dir = @((Join-Path $PSScriptRoot 'shaders'), (Join-Path $PSScriptRoot 'src\shaders')))
$ErrorActionPreference = 'Stop'
$arch = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'arm64' } else { 'x64' }
$dxc = (Get-ChildItem (Join-Path $PSScriptRoot "toolchain\dxc-*\bin\$arch\dxc.exe") | Select-Object -Last 1).FullName
if (-not $dxc) { throw 'dxc.exe was not found under toolchain' }

$work = {
    param($dxc, $source)
    $base = $source -replace '\.hlsl$', ''
    $stage = if ($base.EndsWith('.vert')) { 'vs_6_0' } else { 'ps_6_0' }
    foreach ($target in 'spv', 'dxil') {
        $options = if ($target -eq 'spv') { @('-spirv', '-fspv-target-env=vulkan1.0', '-fvk-use-dx-position-w') } else { @('-Wno-ignored-attributes') }
        $info = New-Object Diagnostics.ProcessStartInfo $dxc, "-nologo -T $stage -E main $options -Fo `"$base.$target`" `"$source`""
        $info.UseShellExecute = $false; $info.CreateNoWindow = $true; $info.RedirectStandardError = $true
        $process = [Diagnostics.Process]::Start($info)
        $text = $process.StandardError.ReadToEnd()
        $process.WaitForExit()
        [pscustomobject]@{ File = "$base.$target"; Code = $process.ExitCode; Text = $text.Trim() }
    }
}
$workers = [Math]::Max(1, [Math]::Min(8, [Environment]::ProcessorCount - 2))
$pool = [RunspaceFactory]::CreateRunspacePool(1, $workers)
$pool.Open()
$jobs = foreach ($file in Get-ChildItem -LiteralPath $Dir -Recurse -Filter *.hlsl) {
    $shell = [PowerShell]::Create().AddScript($work).AddArgument($dxc).AddArgument($file.FullName)
    $shell.RunspacePool = $pool
    [pscustomobject]@{ Shell = $shell; Handle = $shell.BeginInvoke() }
}
$results = foreach ($job in $jobs) { $job.Shell.EndInvoke($job.Handle); $job.Shell.Dispose() }
$pool.Close()

$failed = @($results | Where-Object { $_.Code -ne 0 })
foreach ($r in $results) { if ($r.Text) { Write-Host "$($r.File)`n$($r.Text)`n" } }
"Compiled $(@($results).Count - $failed.Count) of $(@($results).Count) shader binaries ($($failed.Count) failed)"
if ($failed) { exit 1 }
