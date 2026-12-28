# PS3 Earth Visualizer

A port of the PlayStation 3 Earth visualizer to Windows and Linux, on x64 and arm64. It uses Sony's own shaders,
converted for Vulkan and Direct3D 12, and Sony's camera paths and settings.

This is an unofficial project and is not connected with Sony. Sony's files are not included: you need your own copy of
`earth.qrc` from a PS3. In an unpacked firmware it is in `dev_flash\vsh\resource\qgl`.

## Use a release

1. Download the Windows zip from the Releases page and unpack it into a folder of your own.
2. Start `ps3-earth-visualizer.exe`. The first time, it asks for `earth.qrc`: choose the file, or drop it on the window.
   Your RPCS3 folder or an unpacked `dev_flash` folder works too. It then prepares the files it needs, which takes a few seconds.

You can also drop any of these on `ps3-earth-visualizer.exe` itself, or copy `earth.qrc` next to it before starting.

### Getting earth.qrc

The PS3 emulator [RPCS3](https://rpcs3.net) can unpack it from Sony's own system update:

1. Download the PS3 system update, `PS3UPDAT.PUP`, from Sony's PlayStation website.
2. In RPCS3, choose **File > Install Firmware** and pick `PS3UPDAT.PUP`.
3. Start `ps3-earth-visualizer.exe`, click **Choose folder** and pick the folder that `rpcs3.exe` is in.

The file is then in `dev_flash\vsh\resource\qgl` in the RPCS3 folder. RPCS3 on Linux normally puts `dev_flash` in
`~/.config/rpcs3`.

The program is not signed, so Windows may say that it protected your PC: click **More info**, then **Run anyway**.

On Linux the files cannot be prepared yet. Do the steps above on a Windows PC, then copy the `data` folder it made over
the one in the Linux package.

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

## Controls

| Key | Does |
|---|---|
| **S** | Play the show (30 shots); **N** skips to the next one |
| **C** | Play the main camera path |
| **O**, or drag with the left button | Free camera; the wheel zooms, and the right button moves the sun |
| **0** to **9** | Sony's fixed views |
| **Space** | Pause |
| **L** | Each shot's own look, or the main look |
| **B** / **E** | Glow / automatic exposure on and off |
| **F** | Fullscreen on and off |
| **Esc** | Leave fullscreen, or quit |

To start with the show in fullscreen, run `ps3-earth-visualizer --show --fullscreen`. With `-d`, the window title also shows the scene
(for example `shot 2a`), the frame rate and other debug information. The other options are listed in `run()` in [src/main.cpp](src/main.cpp).

## Status

Tested on Windows x64 and Linux x64. Linux arm64 has only been run under emulation, and Windows arm64 builds but has not
been run. Some details are guesses, because Sony's program itself is not in `earth.qrc`: comments in the source say which.

## License

The code in this repository is under the [MIT License](LICENSE). That does not cover Sony's files: `earth.qrc` and
everything the scripts make from it, including the `data` folder after setup, remain Sony's.
