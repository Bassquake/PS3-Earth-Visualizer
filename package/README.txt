PS3 Earth Visualizer v@PROJECT_VERSION@
===========================

An unofficial port of the PlayStation 3 Earth visualizer. It is not connected with Sony, and Sony's files are not
included: you need the file earth.qrc from your own PS3 firmware. In an unpacked firmware it is here:

    dev_flash\vsh\resource\qgl\earth.qrc


Windows
-------
1. Unpack the whole zip into a folder of your own, not into Program Files.
2. Copy earth.qrc into that folder, next to ps3-earth-visualizer.exe.
3. Start ps3-earth-visualizer.exe.
   If Windows says it protected your PC, that is because the program is not signed: click More info, then Run anyway.

The first time, it makes the files it needs from earth.qrc and puts them in the data folder. After that it starts
straight away, and earth.qrc is not needed any more.

Linux
-----
The files can only be prepared on Windows for now. Start the Windows version there once, as above, then copy its data
folder over the one here. It is the same for every processor. The program needs a Vulkan driver.

Please do not share the data folder after this: it then contains Sony's files.


Keys
----
S           play the show (30 shots); N skips to the next one
C           play the main camera path
O, or drag  free camera; the wheel zooms, and the right button moves the sun
0 to 9      Sony's fixed views
Space       pause
L           each shot's own look, or the main look
B, E        glow, automatic exposure on and off
F           fullscreen on and off
Esc         leave fullscreen, or quit

Start it with --show --fullscreen to go straight to the show, or with -d for debug information in the window title.


Source code: https://github.com/Bassquake/PS3_Earth_Visualiser
The licenses of this program and of the parts it uses are in the licenses folder. The shader compiler in the setup
folder of the Windows version is Microsoft's DirectX Shader Compiler, https://github.com/microsoft/DirectXShaderCompiler
