PS3 Earth Visualizer v@PROJECT_VERSION@
===========================

An unofficial port of the PlayStation 3 Earth visualizer. It is not connected with Sony, and Sony's files are not
included: you need the file earth.qrc from your own PS3 firmware. See "Getting earth.qrc" below.


Windows
-------
1. Unpack the whole zip into a folder of your own, not into Program Files.
2. Start ps3-earth-visualizer.exe.
   If Windows says it protected your PC, that is because the program is not signed: click More info, then Run anyway.

The first time, it asks for earth.qrc. Choose the file, or drop it on the window. You can also choose or drop your
RPCS3 folder or an unpacked dev_flash folder, and it finds the file in there. Dropping any of these on
ps3-earth-visualizer.exe itself works too, and so does copying earth.qrc next to it before starting.

It then makes the files it needs and puts them in the data folder. After that it starts straight away, and earth.qrc
is not needed any more.

Getting earth.qrc
-----------------
The PS3 emulator RPCS3 can unpack it from Sony's own system update:
1. Download the PS3 system update, PS3UPDAT.PUP, from Sony's PlayStation website.
2. Get RPCS3 from https://rpcs3.net and start it.
3. In RPCS3, choose File, Install Firmware, and pick PS3UPDAT.PUP.
4. Start ps3-earth-visualizer.exe, click Choose folder and pick the folder that rpcs3.exe is in.

The file is then in dev_flash\vsh\resource\qgl in the RPCS3 folder. RPCS3 on Linux normally puts dev_flash in
~/.config/rpcs3.

Linux
-----
The program needs a Vulkan driver. The files can only be prepared on Windows for now:
1. On a Windows PC, start the Windows version, click it with the right mouse button and choose
   Save .dat file for Android/Linux/Mac/VR.
   The Linux version uses the same file. Copy it to the Linux computer.
2. Unpack this package into a folder of your own, for example in your home folder, and start ps3-earth-visualizer.
3. Click Choose file and pick the .dat file, or drop it on the window. This is only needed once. If you put the file next
   to the program instead, it finds it by itself.

Mac
---
1. On a Windows PC, start the Windows version, click it with the right mouse button and choose
   Save .dat file for Android/Linux/Mac/VR.
   The Mac app uses the same file. Copy it to the Mac.
2. Open PS3 Earth Visualizer. macOS stops it the first time, because it is not signed by a registered developer: go to
   System Settings, Privacy & Security, scroll down and click Open Anyway.
3. Click Choose file and pick the .dat file, or drop it on the window. This is only needed once.

A click with two fingers, or with Control held down, opens the menu.

Please do not share the .dat file. On Windows and Linux, please do not share the data folder after this: it then contains Sony's files.


Keys
----
A click with the right mouse button opens a menu with most of these. It can also save the .dat file that the
Linux, Mac and Android versions ask for, which has Sony's files in it, so do not share it.

S           play the show (30 shots); N skips to the next one
R           play the shots in a random order, each one once before any comes again, or in Sony's order again
C           play the continuous 3 minute flight, or go back to the shots
D           free camera, and D again to go back; while it is on, dragging with the left button moves the view
            and with the right button the sun, and the wheel zooms
0 to 9      Sony's fixed views
U           in the free camera: the left button moves the sun instead
M           show or hide the moon
P           pause
L           each shot's own look, or the main look
B, E        glow, automatic exposure on and off
F           switch between fullscreen and a window
Esc         leave fullscreen; in a window, quit

It starts in fullscreen. Start it with --window for a window, with --free for the free camera instead of the shots, with --random
for the shots in a random order, or with -d for a window with debug information in its title.


Source code: https://github.com/Bassquake/PS3_Earth_Visualiser
The licenses of this program and of the parts it uses are in the licenses folder. The shader compiler in the setup
folder of the Windows version is Microsoft's DirectX Shader Compiler, https://github.com/microsoft/DirectXShaderCompiler
