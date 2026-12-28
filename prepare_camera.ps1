# Copies Sony's camera paths to camera\: main.path, and one file for each preset, which are the shots of the show.
# Adds the direction of the sun, the playback speed and the look (exposure, glow, haze, shine, stars) from that preset's menus.
param(
    [string]$InDir = (Join-Path $PSScriptRoot 'extracted\earth'),
    [string]$OutDir = (Join-Path $PSScriptRoot 'camera')
)
$ErrorActionPreference = 'Stop'
$invariant = [Globalization.CultureInfo]::InvariantCulture
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
[void][IO.Directory]::CreateDirectory($OutDir)

function Get-Setting($File, $Name) {
    $match = [regex]::Match([IO.File]::ReadAllText($File), '(?m)^' + [regex]::Escape($Name) + ':(?:float|int):(\S+)')
    if (-not $match.Success) { throw "$Name is not in $File" }
    [double]::Parse($match.Groups[1].Value, $invariant)
}

# Name in the path file = menu and setting. These are all the look settings that differ between the presets, except
# DITHER, GAMMA in INTERACT.mnu, which does not seem to change the picture, and EXPOSURE in HDR.mnu, which automatic exposure replaces.
$look = [ordered]@{
    white_level = 'HDR', 'WHITE LEVEL'; glare_level = 'HDR', 'GLARE LEVEL'; glare_threshold = 'HDR', 'GLARE THRESH'
    glare_power = 'HDR', 'GLARE SUM POW'; glare_size = 'HDR', 'TEX SIZE'
    glare_red = 'HDR', 'GAUSSIAN RAD R'; glare_green = 'HDR', 'GAUSSIAN RAD G'; glare_blue = 'HDR', 'GAUSSIAN RAD B'
    min_exposure = 'SimpleAutoExp', 'MIN EXPOSURE'; max_exposure = 'SimpleAutoExp', 'MAX EXPOSURE'
    ground_brightness = 'ATM', 'ATTN EARTH'; haze_sky = 'ATM', 'ATTN ATM.'
    land_albedo = 'EARTH', 'LAND ALBEDO'; land_power = 'EARTH', 'LAND POW'; sea_albedo = 'EARTH', 'SEA ALBEDO'; sea_power = 'EARTH', 'SEA POW'
    stars_factor = 'EARTH', 'STARS FACTOR'; stars_power = 'EARTH', 'STARS POWSCALE'; stars_whiteness = 'EARTH', 'STARS WHITENESS'
    sunrise_u = 'SUN', 'ASAHI U'; sunrise_v = 'SUN', 'ASAHI V'; sunrise_start = 'SUN', 'ASAHI START'; sunrise_end = 'SUN', 'ASAHI END'
    # CLOUDS.mnu is the same in every preset, but this one differs, and videos from a PS3 match it.
    cloud_brightness = 'CLOUDS_4M', 'BRIGHTNESS'; cloud_blend = 'CLOUDS_4M', 'BLEND'
    cloud_parallax = 'CLOUDS_4M', 'PARALLAX'; cloud_parallax_near = 'CLOUDS_4M', 'PARALLAX NE'; cloud_parallax_bias = 'CLOUDS_4M', 'PARALLAX BIAS'
    cloud_shadow = 'CLOUDS_4M', 'SHADOW BIAS'; cloud_shadow_near = 'CLOUDS_4M', 'SHADOW BIAS NE'
}

function Save-Path($Menus, $From, $To, $SunY, $SunZ, $Speed, $Follow) {
    # This turns the angles in INTERACT.mnu (90, 81.2526) into the sun direction in views.txt.
    $y = $SunY * [Math]::PI / 180; $z = $SunZ * [Math]::PI / 180
    $sun = ([Math]::Sin($y) * [Math]::Sin($z)), [Math]::Cos($y), ([Math]::Sin($y) * [Math]::Cos($z))
    $text = [IO.File]::ReadAllText($From).Replace("`r", '').TrimEnd("`n")
    $text += "`nsun=" + (($sun | ForEach-Object { $_.ToString('F6', $invariant) }) -join ' ') + "`nanim_speed=" + $Speed.ToString($invariant) + "`n"
    if ($null -ne $Follow) { $text += "sun_follows=" + $Follow.ToString($invariant) + "`n" }
    foreach ($name in $look.Keys) { $text += "look $name " + (Get-Setting "$Menus\$($look[$name][0]).mnu" $look[$name][1]).ToString($invariant) + "`n" }
    [IO.File]::WriteAllText((Join-Path $OutDir $To), $text)
}

# The main path has the sun of views.txt. ANIM SPEED is 0.1 there, which would take over half an hour, so 1 is used.
Save-Path $InDir "$InDir\camera\camera.path" 'main.path' 90 81.2526 1
$count = 0
foreach ($number in 0..9) {
    foreach ($letter in '', 'a', 'b') {
        $preset = "$InDir\presets\$number$letter\earth"
        # SUN METHOD 2 is taken to mean that the sun goes round with the camera, at this angle to it.
        $follow = if ((Get-Setting "$preset\SUN.mnu" 'SUN METHOD') -eq 2) { Get-Setting "$preset\SUN.mnu" 'SUN FOLLOWS ANG' }
        Save-Path $preset "$preset\camera.path" "$number$letter.path" (Get-Setting "$preset\SUN.mnu" 'SUN ANG Y') (Get-Setting "$preset\SUN.mnu" 'SUN ANG Z') (Get-Setting "$preset\EARTH.mnu" 'ANIM SPEED') $follow
        $count++
    }
}
"Wrote the main path and $count shots to $OutDir"
