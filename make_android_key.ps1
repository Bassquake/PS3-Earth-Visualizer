# Makes your own key for signing the Android apps. Run it once, then build with build_android.ps1 -Release.
#
# Android only installs an update that is signed with the same key as before, so keep a copy of this file and its password
# somewhere safe. Nobody can make the same key again. The file is kept outside the project, so that it is never published.
param(
    [string]$Keystore = "$env:USERPROFILE\AndroidKeys\ps3-earth.jks",
    [string]$Name = 'Bassquake',   # everyone who has the app can see this
    [string]$Java = "$env:ProgramFiles\Android\Android Studio\jbr"
)
$ErrorActionPreference = 'Stop'
$keytool = "$Java\bin\keytool.exe"
if (-not (Test-Path $keytool)) { throw "Java was not found in $Java" }
if (Test-Path $Keystore) { throw "There is a key already: $Keystore. It is not replaced, because updates of the apps need it." }
if ($Name -notmatch '^[\w .-]+$') { throw 'The name can have letters, numbers, spaces, dots and dashes' }
[void](New-Item -ItemType Directory -Force (Split-Path $Keystore))

"Making a key for '$Name'."
'Choose a password of at least 6 characters and type it twice. Nothing appears while you type.'
$ErrorActionPreference = 'Continue'   # keytool writes its questions to the error output
& $keytool -genkeypair -keystore $Keystore -storetype PKCS12 -alias ps3earth -keyalg RSA -keysize 4096 -validity 10950 -dname "CN=$Name"
if ($LASTEXITCODE -or -not (Test-Path $Keystore)) { throw 'No key was made' }
''
"The key is $Keystore"
'Copy that file and its password somewhere safe now, such as a password manager or a USB stick.'
