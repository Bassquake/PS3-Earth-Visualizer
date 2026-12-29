# Builds the Android app, for Android 8.0 and later, with the Android SDK and NDK that Android Studio installs, and the
# CMake and Ninja in toolchain\. It does not use Gradle. The result is build\android\ps3-earth-v<version>-android.apk.
#
# None of Sony's files are in it: the user makes a file with them in the Windows version (in its right-click menu) and chooses it in the app.
#
# Android only installs an update that is signed with the same key as before. Normally this uses the debug key of this PC,
# which is fine for testing. For a release, make a key of your own once with make_android_key.ps1, keep it safe, and add
# -Release. It asks for the password, unless that is in the environment variable EARTH_KEYSTORE_PASSWORD. For another key
# use -Keystore, and EARTH_KEY_PASSWORD if the key in it has a password of its own.
param(
    [string[]]$Abi = @('arm64-v8a', 'armeabi-v7a'),   # x86_64 is for the emulator
    [switch]$Vr,   # the version for VR headsets instead, which is an app of its own, com.bassquake.vr.ps3earth
    [string]$Sdk = "$env:LOCALAPPDATA\Android\Sdk",
    [string]$Java = "$env:ProgramFiles\Android\Android Studio\jbr",
    [switch]$Test,   # an app of its own, with .test after its name, that can be installed next to the released one
    [switch]$Release,   # sign with the key from make_android_key.ps1
    [string]$Keystore,
    [string]$KeyAlias
)
$ErrorActionPreference = 'Stop'
$Abi = @($Abi | ForEach-Object { $_ -split ',' })   # powershell -File passes a list as one text
$MinSdk = 26
$Platform = 35   # what it is built for
$libraries = 'libmain.so', 'libSDL3.so'
if ($Vr) {
    $Abi = @('arm64-v8a')   # there are no others
    $MinSdk = 29
    $Platform = 34
    $libraries += 'libopenxr_loader.so'
}
if ($Release -and -not $Keystore) { $Keystore = "$env:USERPROFILE\AndroidKeys\ps3-earth.jks" }
if ($Keystore -and -not (Test-Path $Keystore)) { throw "There is no key at $Keystore. Make one with make_android_key.ps1." }

function Invoke-Tool([string]$What, [string]$Program, [string[]]$Options) {
    $ErrorActionPreference = 'Continue'   # some of these tools write warnings to the error output
    & $Program @Options
    if ($LASTEXITCODE) { throw "$What failed" }
}
function Find-Newest([string]$Pattern, [string]$What) {
    $found = Get-Item $Pattern -ErrorAction SilentlyContinue |
        Sort-Object { $v = $null; if ([version]::TryParse(($_.Name -replace '^android-(\d+)$', '$1.0' -replace '^android-' -replace '[^\d.].*$'), [ref]$v)) { $v } else { [version]'0.0' } } | Select-Object -Last 1
    if (-not $found) { throw "$What was not found at $Pattern" }
    $found.FullName
}
$tools = Join-Path $PSScriptRoot 'toolchain'
$cmake = (Get-ChildItem "$tools\cmake-*\bin\cmake.exe" | Select-Object -Last 1).FullName
$ninja = (Get-ChildItem "$tools\ninja-*\ninja.exe" | Select-Object -Last 1).FullName
if (-not $cmake -or -not $ninja) { throw 'toolchain\ must contain cmake-* and ninja-*' }
$ndk = Find-Newest "$Sdk\ndk\*" 'The Android NDK'
$buildTools = Find-Newest "$Sdk\build-tools\*" 'The Android build tools'
$androidJar = "$Sdk\platforms\android-$Platform\android.jar"
if ($Vr) { $androidJar = (Find-Newest "$Sdk\platforms\android-*" 'An Android SDK Platform') + '\android.jar' }   # SDL's Java needs 36 or later
if (-not (Test-Path $androidJar)) { throw "Android SDK Platform $Platform is missing. Install it with Android Studio's SDK Manager." }
if (-not (Test-Path "$Java\bin\javac.exe")) { throw "Java was not found in $Java" }

# Ask for the password now, not at the end, and only keep it while this runs.
$asked = $false
if ($Keystore) {
    if (-not $env:EARTH_KEYSTORE_PASSWORD) {
        $secret = Read-Host "Password of $Keystore" -AsSecureString
        $env:EARTH_KEYSTORE_PASSWORD = (New-Object Net.NetworkCredential '', $secret).Password
        $asked = $true
    }
    $ErrorActionPreference = 'Continue'
    [void](& "$Java\bin\keytool.exe" -list -keystore $Keystore -storepass:env EARTH_KEYSTORE_PASSWORD 2>$null)
    $ErrorActionPreference = 'Stop'
    if ($LASTEXITCODE) {
        if ($asked) { $env:EARTH_KEYSTORE_PASSWORD = $null }
        throw "The password is wrong, or $Keystore is not a key"
    }
}
try {

$out = Join-Path $PSScriptRoot 'build\android'
$suffix = if ($Vr) { '-vr' } elseif (@($Abi | Where-Object { $_ -notmatch '^arm' })) { '-emulator' } else { '' }
if ($Test) { $suffix += '-test' }
$app = if ($Vr) { "$PSScriptRoot\android\vr" } else { "$PSScriptRoot\android" }   # its manifest and Java
$stage = Join-Path $out "apk$suffix"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
foreach ($folder in 'assets\shaders', 'assets\licenses', 'classes', 'res\drawable-nodpi') { [void](New-Item -ItemType Directory -Force "$stage\$folder") }

# ---- the program and SDL, for each kind of processor ----

foreach ($a in $Abi) {
    $folder = if ($Vr) { "$out\vr-$a" } else { "$out\$a" }
    Invoke-Tool "configuring for $a" $cmake @('-S', $PSScriptRoot, '-B', $folder, '-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$ninja", '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_TOOLCHAIN_FILE=$ndk\build\cmake\android.toolchain.cmake", "-DANDROID_ABI=$a", "-DANDROID_PLATFORM=android-$MinSdk", '-DANDROID_STL=c++_static',
        '-DEARTH_SYSTEM_SDL=OFF', "-DEARTH_VR=$(if ($Vr) { 'ON' } else { 'OFF' })")
    Invoke-Tool "building for $a" $cmake @('--build', $folder)
    [void](New-Item -ItemType Directory -Force "$stage\lib\$a")
    foreach ($name in $libraries) {
        $file = Get-ChildItem $folder -Recurse -Filter $name | Where-Object { $name -notmatch 'openxr' -or $_.FullName -like "*\jni\$a\*" } | Select-Object -First 1
        if (-not $file) { throw "$name was not built for $a" }
        Invoke-Tool 'stripping' "$ndk\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-strip.exe" @('--strip-unneeded', '-o', "$stage\lib\$a\$name", $file.FullName)
    }
}

# ---- files inside the app: only our own ----

foreach ($shader in 'tone.vert', 'tone.frag', 'exposure.frag', 'ui.frag', 'bright.frag', 'merge.frag', 'stars.frag') {
    foreach ($type in 'spv', 'layout') { Copy-Item "$PSScriptRoot\src\shaders\$shader.$type" "$stage\assets\shaders" }
}
$parts = if ($Vr) { "$out\vr-$($Abi[0])\_deps" } else { "$out\$($Abi[0])\_deps" }
$sdl = "$parts\sdl3-src"
if ($Vr) { Copy-Item "$parts\openxr-src\META-INF\LICENSE" "$stage\assets\licenses\OpenXR.txt" }
Copy-Item "$PSScriptRoot\LICENSE" "$stage\assets\licenses\PS3-Earth-Visualizer.txt"
Copy-Item "$sdl\LICENSE.txt" "$stage\assets\licenses\SDL3.txt"
Copy-Item "$PSScriptRoot\android\res\*" "$stage\res" -Recurse -Force
Copy-Item "$PSScriptRoot\src\icon.png" "$stage\res\drawable-nodpi\icon.png"

# ---- Java ----

$oldHome = $env:JAVA_HOME
$env:JAVA_HOME = $Java
try {
    $sources = @(Get-ChildItem "$sdl\android-project\app\src\main\java", "$app\java" -Recurse -Filter *.java | ForEach-Object { $_.FullName })
    Invoke-Tool 'compiling Java' "$Java\bin\javac.exe" (@('-nowarn', '-Xlint:-options', '-encoding', 'UTF-8', '-source', '8', '-target', '8', '-bootclasspath',
        "$androidJar;$buildTools\core-lambda-stubs.jar", '-d', "$stage\classes") + $sources)
    Invoke-Tool 'packing the classes' "$Java\bin\jar.exe" @('--create', '--file', "$stage\classes.jar", '-C', "$stage\classes", '.')
    Invoke-Tool 'converting Java' "$buildTools\d8.bat" @('--release', '--min-api', "$MinSdk", '--lib', $androidJar, '--output', $stage, "$stage\classes.jar")

    # ---- the APK ----

    $version = [regex]::Match([IO.File]::ReadAllText("$PSScriptRoot\CMakeLists.txt"), 'project\(PS3Earth VERSION ([\d.]+)').Groups[1].Value
    if (-not $version) { throw 'CMakeLists.txt has no version' }
    $parts = @($version.Split('.') | ForEach-Object { [int]$_ }) + 0, 0
    $code = $parts[0] * 10000 + $parts[1] * 100 + $parts[2]
    Invoke-Tool 'compiling resources' "$buildTools\aapt2.exe" @('compile', '--dir', "$stage\res", '-o', "$stage\res.zip")
    $rename = if ($Test) { @('--rename-manifest-package', "com.bassquake.$(if ($Vr) { 'vr.' })ps3earth.test") } else { @() }
    Invoke-Tool 'linking resources' "$buildTools\aapt2.exe" (@('link') + $rename + @('-I', $androidJar, '--manifest', "$app\AndroidManifest.xml",
        '--min-sdk-version', "$MinSdk", '--target-sdk-version', "$Platform", '--version-code', "$code", '--version-name', $version, '-o', "$stage\plain.apk", "$stage\res.zip"))

    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::Open("$stage\plain.apk", 'Update')
    try {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, "$stage\classes.dex", 'classes.dex')
        # Not with aapt2, which on Windows puts backslashes in the names, so that Android does not find the files.
        foreach ($file in Get-ChildItem "$stage\assets" -Recurse -File) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $file.FullName, $file.FullName.Substring($stage.Length + 1).Replace('\', '/'))
        }
        foreach ($a in $Abi) {
            foreach ($name in $libraries) { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, "$stage\lib\$a\$name", "lib/$a/$name") }
        }
    }
    finally { $zip.Dispose() }

    # Make sure that nothing else got in, such as Sony's files.
    $zip = [IO.Compression.ZipFile]::OpenRead("$stage\plain.apk")
    try {
        $strange = @($zip.Entries | ForEach-Object { $_.FullName } | Where-Object {
            $_ -notmatch '^(AndroidManifest\.xml|resources\.arsc|classes\.dex|res/.*(icon\.png|ic_launcher\.xml)|lib/[^/]+/lib(main|SDL3|openxr_loader)\.so|assets/licenses/[^/]+\.txt|assets/shaders/(tone|exposure|ui|bright|merge|stars)\.(vert|frag)\.(spv|layout))$' })
    }
    finally { $zip.Dispose() }
    if ($strange) { throw "the APK has files that do not belong in it: $($strange -join ', ')" }

    if ($Keystore) {
        $signing = @('--ks', $Keystore, '--ks-pass', 'env:EARTH_KEYSTORE_PASSWORD')
        if ($env:EARTH_KEY_PASSWORD) { $signing += '--key-pass', 'env:EARTH_KEY_PASSWORD' }
        if ($KeyAlias) { $signing += '--ks-key-alias', $KeyAlias }
    }
    else {
        # The same key, with the same well-known password, that Android Studio makes and uses for testing.
        $debugKey = "$env:USERPROFILE\.android\debug.keystore"
        if (-not (Test-Path $debugKey)) {
            Invoke-Tool 'making the debug key' "$Java\bin\keytool.exe" @('-genkeypair', '-keystore', $debugKey, '-storepass', 'android', '-keypass', 'android',
                '-alias', 'androiddebugkey', '-keyalg', 'RSA', '-keysize', '2048', '-validity', '10950', '-dname', 'CN=Android Debug,O=Android,C=US')
        }
        $signing = @('--ks', $debugKey, '--ks-pass', 'pass:android')
    }
    $apk = "$out\ps3-earth-v$version-android$suffix.apk"
    Invoke-Tool 'aligning' "$buildTools\zipalign.exe" @('-f', '-P', '16', '4', "$stage\plain.apk", $apk)
    Invoke-Tool 'signing' "$buildTools\apksigner.bat" (@('sign') + $signing + $apk)
    Invoke-Tool 'checking the signature' "$buildTools\apksigner.bat" @('verify', $apk)
}
finally { $env:JAVA_HOME = $oldHome }
"Built $apk ($([Math]::Round((Get-Item $apk).Length / 1MB, 1)) MB) for $($Abi -join ' and '). It has none of Sony's files."
if ($Keystore) { "It is signed with your key, $Keystore." }
else { 'It is signed with the debug key of this PC: fine for testing, but use -Release for a release.' }

}
finally { if ($asked) { $env:EARTH_KEYSTORE_PASSWORD = $null } }
