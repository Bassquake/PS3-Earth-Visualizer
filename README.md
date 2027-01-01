# PS3 Earth Visualizer

![Screenshot of PS3 Earth Visualizer.](https://github.com/Bassquake/PS3-Earth-Visualizer/blob/master/assets/screenshot-windows.jpg)

A port of the PlayStation 3 Earth visualizer to Windows and Linux, on x64 and arm64, to Macs, to Android, as a panel for foobar2000 and as a visualization for Kodi. It uses Sony's own shaders,
converted for Vulkan, Direct3D 12 and Metal, and Sony's camera paths and settings.

This is an unofficial project and is not connected with Sony. 

> [!IMPORTANT]
> Sony's files are not included: you need your own copy of `earth.qrc` from a PS3 and a Windows pc to convert the file (only need to do this once). In an unpacked firmware it is in `dev_flash\vsh\resource\qgl` if you use [RPCS3](https://rpcs3.net/). If you want to run on Linux, Android, Mac or VR then to convert the earth.grc to .dat format, right click while visualization is running on Windows and choose **Save .dat file for Android/Linux/Mac/VR...** and copy that over to the device you want to use.

## Use a release

1. Download from the Releases page and unpack it into a folder of your own (if .zip or .gz).
2. Start `ps3-earth-visualizer.exe` or equivalent. The first time, it asks for `earth.qrc`: choose the file, or drop it on the window.
   Your RPCS3 folder or an unpacked `dev_flash` folder works too if you already have it. It then prepares the files it needs, which takes a few seconds.

You can also drop any of these on `ps3-earth-visualizer.exe` itself, or copy `earth.qrc` next to it before starting. See below for more details on earth.grc.

### Getting earth.qrc

The PS3 emulator [RPCS3](https://rpcs3.net) can unpack it from Sony's own system update:

1. Download the PS3 system update, `PS3UPDAT.PUP`, from Sony's PlayStation website.
2. In RPCS3, choose **File > Install Firmware** and pick `PS3UPDAT.PUP`.
3. Start `ps3-earth-visualizer.exe`, click **Choose folder** and pick the folder that `rpcs3.exe` is in.

The file is then in `dev_flash\vsh\resource\qgl` in the RPCS3 folder. RPCS3 on Linux normally puts `dev_flash` in
`~/.config/rpcs3`.

The program is not signed, so Windows may say that it protected your PC: click **More info**, then **Run anyway**.

### Linux

It needs a Vulkan driver. The files can only be prepared on Windows for now:

1. On a Windows PC, start `ps3-earth-visualizer.exe`, click it with the right mouse button and choose **Save .dat file for Android/Linux/Mac/VR...**.
   The Linux version uses the same file. Please do not share it.
2. Copy that file to the Linux computer, and unpack the Linux package into a folder of your own, for example in your home folder.
3. Start `ps3-earth-visualizer`, click **Choose file** and pick `ps3-earth-android.dat`, or drop it on the window. This is only needed
   once. If you put the file next to the program instead, it finds it by itself.

The files are kept in the `data` folder next to the program. Copying the `data` folder of the Windows version over it still works too.

### Mac

One app for Macs with an Intel or Apple chip, with macOS 11 or later. It is new and experimental.

1. On a Windows PC, start `ps3-earth-visualizer.exe`, click it with the right mouse button and choose **Save .dat file for Android/Linux/Mac/VR...**.
   The Mac app uses the same file. Please do not share it.
2. Copy that file to the Mac, and unpack the Mac zip there. Move **PS3 Earth Visualizer** to **Applications** if you like.
3. Open the app. It is not signed by a registered developer, so macOS stops it the first time. Go to
   **System Settings > Privacy & Security**, scroll down and click **Open Anyway**.
4. Click **Choose file** and pick `ps3-earth-android.dat`, or drop it on the window. This is only needed once.

The files are kept in `Library/Application Support/PS3 Earth Visualizer` in your home folder. The keys are the same as on Windows, and a
click with two fingers, or with **Control** held down, opens the menu.

### Android phones and headsets

The app needs Android 8.0 or later and a graphics chip with Vulkan. On a headset it runs in a flat window;
the separate VR app below shows the Earth in depth all around you.

1. On a Windows PC, start `ps3-earth-visualizer.exe`, click it with the right mouse button and choose **Save .dat file for Android/Linux/Mac/VR...**. It saves `ps3-earth-android.dat`, which has everything
   that was made from your `earth.qrc`. Please do not share that file.
2. Copy that file to the device, for example to its Download folder.
3. Copy the APK to the device and open it there to install it. Android asks you to allow that first. On a headset, install it
   from a PC with `adb install`, which needs developer mode.
4. Start the app, tap **Choose file** and pick `ps3-earth-android.dat`. This is only needed once.

If the device has no file chooser, copy the file to `Android/data/com.bassquake.ps3earth/files` over USB instead, after
starting the app once. It is then found the next time the app starts.

### VR headsets

The VR app, **PS3 Earth VR**, is for headsets with OpenXR and Android 10 or later, such as the Quest 3. It is a separate app and
is still experimental.

1. Save `ps3-earth-android.dat` on a Windows PC as above.
2. Install the VR APK from a PC with `adb install`, which needs developer mode, and start it once.
3. Choose the file in the app, or copy it to `Android/data/com.bassquake.vr.ps3earth/files` over USB. The app finds it there
   within a few seconds.

### foobar2000

The Earth can also be a panel in the music player which will have track details like the original PS3. Built using [foobar2000](https://www.foobar2000.org) 2.x, 64-bit version:

![Screenshot of PS3 Earth Visualizer in FooBar.](https://github.com/Bassquake/PS3-Earth-Visualizer/blob/master/assets/screenshot-foobar-details.jpg)

1. Double-click `foo_ps3_earth-v<version>.fb2k-component`, and click **OK** in foobar2000's window to restart it.
2. Choose **View > Visualizations > PS3 Earth**. To have it in the main window instead, turn on
   **View > Layout > Enable layout editing mode**, right-click a place and add **PS3 Earth**.
3. The first time, click the panel and choose your `earth.qrc`. The files made from it are kept in `ps3-earth-data` in
   foobar2000's profile folder.

**F** or a double-click switches to fullscreen and back. **S** starts the sequence of 30 shots, **N** skips to the
next shot, **C** starts the continuous 3 minute flight, or goes back to the shots, and **P** pauses; the right mouse button
opens a menu with the same.

**D** stops the camera where it is and lets you move it, and lets it go on again: hold the left mouse button and drag to move around the Earth, and turn the wheel to
zoom. **U** makes dragging move the sun instead, or the view again.

The show also goes on to its next shot with each new track; **Next shot when the track changes** in the menu turns that off.

**R**, or **Random** in the menu, plays the shots in a random order: each one comes once before any comes again.

The moon is hidden at first: **M**, or **Show moon** in the menu, shows it wherever it is in the picture.

While music plays, the panel shows the track like the PS3 does: its state, cover, title, artist and album, number, time and
format. **I** hides the time and details on the right, then also the icons, cover and title on the left, and then
shows both again; **Track details** in the menu switches each side by itself. The cover is the one inside the music file, or else a picture beside it such as `cover.jpg` or
`folder.jpg`, or else the one foobar2000 finds.

The PS3's font for this is `SCE-PS3-RD-R-LATIN2.TTF` in `dev_flash\data\font`. If `earth.qrc` is still in its place in an unpacked
firmware when you choose it, the panel finds the font too. Otherwise choose it with **Track details > Use the PS3's font** in the
menu; without it, a font of Windows is used.

### Kodi

The Earth can also be a music visualization in [Kodi](https://kodi.tv) 21 on 64-bit Windows. It needs a graphics driver with Vulkan.

1. In Kodi, choose **Settings > Add-ons > Install from zip file** and pick `ps3-earth-v<version>-kodi-windows-x64.zip`. Kodi
   asks you to allow unknown sources first; you can turn that off again afterwards.
2. In the settings of the add-on, **PS3 Earth**, set **PS3 file (earth.qrc)** to the `earth.qrc` from your own PS3 firmware. See
   [Getting earth.qrc](#getting-earthqrc).
3. Choose **PS3 Earth** in **Settings > Player > Music > Visualization**, play some music and open the full-screen view. The first
   time, the add-on makes the files it needs and shows how far it is. After that it no longer needs `earth.qrc`.

The add-on has these settings:

| Setting | Does |
|---|---|
| **Next shot when the track changes** | The shot fades out as the track ends, and the next one starts with the next track; on at first |
| **Random** | Plays the shots in a random order, each one once before any comes again; off at first |
| **Show moon** | Shows the moon, which is hidden at first |
| **Star brightness** | 2 at first |
| **Highest resolution** | 720p to 2160p; 1080p at first. Choose a lower one if the picture is not smooth |

Kodi's own buttons for the next and previous preset go to the next and previous shot, and its list of presets has the continuous 3 minute flight.

To know when a track ends, the add-on needs **Settings > Services > Control > Allow remote control from applications on this
system**, which is normally on. Without it, the shot fades out quickly once the track has changed.

## Build for Mac

The easiest way needs no Mac: in your copy of this repository on GitHub, open **Actions > Mac app** and click **Run workflow**. The finished
app is on the page of that run, under **Artifacts**. On a Mac with CMake 3.25 or later and Xcode's command line tools:

```bash
cmake --preset macos
cmake --build --preset macos
```

The result is `build/macos/bin/PS3 Earth Visualizer.app`, and `cpack --preset macos` makes a zip of it. This needs none of the files made from
`earth.qrc`, and the app has none of them. It uses [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross), which is downloaded
automatically, to convert the shaders for Metal when it starts.

## Controls
A click with the right mouse button opens a menu with most of these; the ticked ones can be switched off again.

| Key | Does |
|---|---|
| **S** | Start the sequence of 30 shots; **N** skips to the next one, also from the free camera |
| **R** | Play the shots in a random order, each one once before any comes again, or in Sony's order again |
| **C** | Start the continuous 3 minute flight, or go back to the shots |
| **D** | Free camera, from the picture that is on screen, and **D** again to go back. While it is on, dragging with the left button moves the view and with the right button the sun, and the wheel zooms |
| **U** | In the free camera: the left button moves the sun instead, or the view again |
| **0** to **9** | Sony's fixed views |
| **P** | Pause |
| **L** | Each shot's own look, or the main look |
| **M** | Show or hide the moon, which is hidden at first |
| **B** / **E** | Glow / automatic exposure on and off |
| **F** | Switch between fullscreen and a window |
| **Esc** | Leave fullscreen; in a window, quit |
| **I** | Shows/hides track details (FooBar only) |

The program starts in fullscreen; add `--window` to start in a window, and `--free` to start with a view of the whole Earth in the free camera instead of the 30 shots. `--random` starts with the shots in a random order. With `-d`, it starts in a window whose title also shows the scene
(for example `shot 2a`), the frame rate and other debug information. The other options are listed in `run()` in [src/main.cpp](src/main.cpp).

On Android, tap the picture to show or hide the buttons (**30 Shots** and **Flight** do the same as **S** and **C**). Tap **Drag** first to drag the view or the sun and pinch to zoom; tap **Drag** again to go back to where the shot was. **Settings**, which the app remembers, has
**Faster** (720 lines) or **Sharper** (1080 lines, slower), **Moon**, which is hidden at first, and **Random**, which plays the shots in a random order. **Quit** is there too.

In the VR app, point at the panel and pull the trigger to press a button. **A** or **X** goes to the next shot, and **B** or **Y** shows or
hides the panel. After you press **Drag**, the left stick zooms in and out (up and down) and goes around the Earth sideways, and the right stick moves you around the Earth in any direction. **Move sun** makes both sticks move the sun instead. Press **Drag** again to go back to where the shot was.

**Settings** on the panel has these, which the app remembers:

| Setting | Does |
|---|---|
| **Refresh rate** | Any rate that the headset offers; 72 Hz at first |
| **Render scale** | 75% to 150% of the size the headset recommends; more is sharper and slower; 125% at first |
| **Anti-aliasing** | Off, FXAA or FXAA strong: smooths jagged edges, such as Earth's bright rim; off at first |
| **Show** | A **Frame rate** counter at the top of what you see, and the **Moon**; both hidden at first. **Random** plays the shots in a random order |
| **Sticks**, **Quit** | **Sticks** opens a page where each stick's X (left and right) and Y (up and down) can be inverted. **Quit** closes the app |

# Build instructions below
_Ignore if just using my Releases._

## Build on Windows

**1. Get the tools.** Unpack these into a folder called `toolchain` inside the project, keeping the folder names:

| Tool | Folder |
|---|---|
| [CMake](https://cmake.org/download/) 3.25 or later, Windows zip | `toolchain\cmake-<version>\bin\cmake.exe` |
| [Ninja](https://github.com/ninja-build/ninja/releases) | `toolchain\ninja-<version>\ninja.exe` |
| [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases), ucrt zip for your PC | `toolchain\llvm-mingw-<version>\bin` |
| [DirectX Shader Compiler](https://github.com/microsoft/DirectXShaderCompiler/releases) | `toolchain\dxc-<version>\bin\x64\dxc.exe` |

SDL 3 is downloaded and built automatically.

**2. Prepare Sony's files.** Put `earth.qrc` in the project folder, open PowerShell there and run:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\extract_qrc.ps1 earth.qrc extracted
.\convert_shaders.ps1 extracted shaders
.\compile_shaders.ps1
.\prepare_textures.ps1
.\prepare_camera.ps1
```

The first line allows scripts in this PowerShell window only.

**3. Build:**

```powershell
.\build.ps1
```

The program is `build\windows-x64\bin\ps3-earth-visualizer.exe`. Add `-Arch arm64` to build for arm64, and `-Package` to make a
zip to share. The zip leaves out everything made from `earth.qrc`; `build\windows-x64\bin` has it all, so do not share that.

## Build for Android

This is done on Windows, with the same `toolchain` folder. Install Android Studio, and in its SDK Manager **Android SDK Platform
35**, the **NDK**, the **Build-Tools** and the **Platform-Tools**. Then run:

```powershell
.\build_android.ps1
```

The app is `build\android\ps3-earth-v<version>-android.apk`, for arm64-v8a and armeabi-v7a. None of Sony's files are in it.
`-Abi x86_64` builds for the emulator instead, and `-Test` makes an app of its own that can be installed next to the released one. It is signed with this PC's debug key, which is only for testing.

For a release, make a key of your own once with `.\make_android_key.ps1`, then add `-Release` when building. Keep a copy of the key and
its password somewhere safe, because updates must be signed with the same one.

For the VR app, run `.\build_android.ps1 -Vr`. It makes `build\android\ps3-earth-v<version>-android-vr.apk`, for arm64-v8a only, and
needs **Android SDK Platform 36** or later. It uses a preview version of SDL, 3.5.2, and the Khronos OpenXR loader; the other
builds stay on the stable SDL.

## Build for foobar2000

This needs Visual Studio with **Desktop development with C++**, and the [foobar2000 SDK](https://www.foobar2000.org/SDK), unpacked in a
folder of its own. Build the Windows version first, then:

```powershell
.\build_foobar2000.ps1 -Sdk "C:\path\to\foobar2000-SDK"
```

The result is `build\foobar2000\foo_ps3_earth-v<version>.fb2k-component`, which has none of Sony's files. The script remembers the
folder of the SDK. The code is in [foobar2000](foobar2000).

## Build for Kodi

This needs Visual Studio with **Desktop development with C++**, CMake and DXC in `toolchain` and a finished build for Windows x64 as above, and the folder
`xbmc/addons/kodi-dev-kit/include` from [Kodi's source](https://github.com/xbmc/xbmc/tree/21.3-Omega/xbmc/addons/kodi-dev-kit/include), of the version
that you use. Then run:

```powershell
.\build_kodi.ps1 -DevKit "C:\path\to\kodi-dev-kit\include"
```

Without `-DevKit` it looks in `toolchain\kodi-dev-kit-21.3\include`. The result is
`build\kodi\ps3-earth-v<version>-kodi-windows-x64.zip`, which has none of Sony's files. The code is in [kodi](kodi).

## Build on Linux

1. Do steps 1 and 2 above on a Windows PC, then copy the whole project folder to Linux, without `build` and `toolchain`.
2. Install CMake 3.25 or later, a C++17 compiler and SDL's development packages. The list for Ubuntu 24.04 is at the top of
   [CMakeLists.txt](CMakeLists.txt).
3. Build:

```bash
cmake --preset linux
cmake --build --preset linux
```

The program is `build/linux/bin/ps3-earth-visualizer`. It needs a Vulkan driver. `cpack --preset linux` makes a tar.gz,
without the files made from `earth.qrc`.

## Status

Tested on Windows x64 and Linux x64. Linux arm64 has only been run under emulation, and Windows arm64 builds but has not
been run. The Mac version is new and has not been tried by hand on a Mac yet. The Android app has been run on a Galaxy S7 with Android 8, at 30 to 40 frames per second, in the
emulator, and in a window on a Quest 3. The VR app runs at 72 frames per second on a Quest 3 in all 30 shots; it
has not been run on a Pico. The foobar2000 panel has been tested in
foobar2000 2.26.5 on Windows x64, in a window of its own and in fullscreen. The Kodi add-on has been tested in Kodi 21.3 on Windows x64, at 60 frames
per second in 1080p. Some details are guesses, because Sony's program itself is not in `earth.qrc`: comments
in the source say which.

## License

The code in this repository is under the [MIT License](LICENSE). That does not cover Sony's files: `earth.qrc` and
everything the scripts make from it, including the `data` folder after setup, remain Sony's.

The Kodi add-on is built with Kodi's own development kit, so the finished add-on as a whole is under the
[GNU General Public License](kodi/GPL-2.0.txt), version 2 or later.
