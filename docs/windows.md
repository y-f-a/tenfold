# Windows 11 x64

The Windows port is experimental. To try a build, extract the entire
`tenfold-windows-x64.zip` to a folder you can write to and run `tenfold.exe`.
The application runs locally on Windows. WSL is optional.

## Build

Use the Qt 6.8.3 desktop MinGW 64-bit kit and its MinGW-w64 13.1 compiler.
This matches the Qt version in the Linux and macOS bundles and supports
the GCC intrinsics and floating-point flags in the engines. The kit supplies
qmake, mingw32-make, windeployqt, Qt Core, Gui (including the matching
private QRhi headers), Qml, Quick, Quick Controls 2 and Test. The Windows
APIs are part of the compiler kit. The repository includes the fonts,
baked shaders and both Sampler models.

Start with a checkout in a short Windows path such as `C:\dev\tenfold`.
With the Qt installer, select the kit and compiler above. Alternatively,
from PowerShell with Python installed, use the same packages as CI.

```powershell
python -m pip install aqtinstall==3.3.0
aqt install-qt windows desktop 6.8.3 win64_mingw -O C:/Qt
aqt install-tool windows desktop tools_mingw1310 qt.tools.win64_mingw1310 -O C:/Qt
```

From the checkout, set the two paths for this PowerShell session, adjusting
the install location if needed. Close a previous development build before
relinking its executable.

```powershell
$env:Path = "C:\Qt\6.8.3\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;$env:Path"
.\bin\build-windows.ps1 -Run
.\bin\build-windows.ps1 -Test -Package
```

The first command after setup incrementally builds and launches
`build/windows/app/tenfold.exe`. The second builds the tests, runs the
dev tier and deploys Qt, the QML imports, platform plugins, MinGW runtime,
models and notices into `build/windows/tenfold-windows-x64.zip`.
Use `-Jobs 2` on a machine with limited memory. Allow about 4–6 GiB for
development, including downloads and build products. A 48 kHz stereo
24-bit WAV uses about 16.5 MiB per minute.

For video recording and formats beyond WAV, put ffmpeg with H.264 and AAC
support on PATH. Pasting links into the Sampler also uses yt-dlp. The
program looks for these tools at runtime. After editing visual shaders,
regenerate the checked-in packs with `bin/shaders` using Qt Shader Tools
6.8.3 (`qsb` with HLSL 50 support). The lightweight shader baker lacks
the Direct3D variant.

## Edit in WSL, listen on Windows

One checkout can be opened as `C:\dev\tenfold` from Windows and
`/mnt/c/dev/tenfold` from WSL. Edit in WSL and run the PowerShell build
from the Windows side. With the Qt and MinGW directories on the Windows
PATH, a WSL terminal in that checkout can launch the same build.

```sh
powershell.exe -NoProfile -File "$(wslpath -w "$PWD/bin/build-windows.ps1")" -Run
```

For a checkout in the Linux home directory, keep the build on the Windows
drive. In the configured PowerShell session, this example copies changed
sources from WSL into a dedicated build copy. Substitute the path printed
by `wslpath -w "$PWD"` in the WSL checkout.

```powershell
$source = '\\wsl.localhost\Ubuntu\home\you\tenfold'
function Start-TenfoldBuild {
    robocopy $source C:\dev\tenfold-preview /E /XD .git build /NFL /NDL /NJH /NJS
    if ($LASTEXITCODE -ge 8) { throw 'Source copy failed' }
    & C:\dev\tenfold-preview\bin\build-windows.ps1 -Run
}
Start-TenfoldBuild
```

Save a short song to replay after each change. C++ and embedded QML
edits take effect on relaunch. To compare the same performance between
builds, render one of the scripts in `docs/parts/` to a WAV. Edit the source
checkout. The copy command leaves deleted files in the preview folder,
so start with a fresh preview directory after removing or renaming files.

## What to verify

The Windows workflow builds the dev tier and tries the extracted package
with the SDK directories off PATH. It renders an Arp performance to a
Unicode filename, checks both stereo channels for signal above the dither
and takes a screenshot of the Lead page. Tests cover hybrid contact
reports, interrupted scans and the presence of Direct3D
shaders. Two yt-dlp fixtures require a POSIX shell and skip on Windows.
The Linux pad permission test and machine timing tests have their own
platform and CI skips.

Before calling a Windows build ready, record the Windows build number,
device names, driver versions and observations for each check.

1. **Launch and graphics.** Open the extracted copy on a machine without
   Qt installed. Open the tutorial, change pages and resize across displays.
   Check that the Visual page animates and its separate window works. The
   offscreen screenshot exercises QML with software rendering.
2. **Audio.** Play Drums, Bass, Chords, Lead and Arp, layer loops, then
   play the other instruments over them for several minutes. Check for
   audible glitches and stuck notes. Try headphones and speakers, change
   buffers, and test both 44.1 and 48 kHz Windows formats. The studio
   runs at 48 kHz. Shared-mode WASAPI requests a supported period and
   falls back to the Windows shared engine with format conversion. The
   status bar shows the observed render block duration. The command
   `tenfold.exe latency --json` reports WASAPI's maximum stream latencies
   on the default endpoints. Measuring physical round-trip latency needs
   an external loopback test. Re-select a device in Settings after a
   disconnect or a default-device change.
3. **Trackpad.** Test individual taps, chords, glides, lifting one finger
   at a time, physical clicks, Esc, focus loss and reconnection. Check
   the maximum simultaneous contact count the driver actually supplies.
   The port reads raw Precision Touchpad HID reports on a worker thread.
   A mouse-only driver cannot supply those contacts. Missing pressure uses
   the existing contact-size estimate. Contact angle is unavailable.
   Windows system gestures can still fire.

   Select **Play with the trackpad**. Check that the pointer disappears
   and stays put through fast drumming and glides. The shared pointer
   also stops for a mouse or TrackPoint. Check that clicks and scrolling
   cannot operate the controls and that tapping the crash cymbal plays
   only that sound. Press Esc once. The pointer should return immediately
   and a mouse click should play a drum again. Repeat several times.

   While playing, try Alt+Tab, a native file picker (Ctrl+O), the second
   visual window, disconnecting the pad and closing the app. The pointer
   must be usable in other apps and file pickers, on device loss and
   after exit. Returning focus to Tenfold resumes trackpad play if it
   was active. Check for stuck notes and try a second monitor.
4. **Files and recording.** Drop a WAV onto the Sampler, chop and loop
   it, then Collect & Save to a path with spaces and non-ASCII characters.
   Reopen after moving the source WAV. Try stem separation and restoration.
   The audio engine opens the microphone at startup if permitted. With
   headphones, test Vocal input with microphone access allowed and denied.
   Denying access should leave playback working. Use Ctrl+R twice,
   reopen the WAV under Music/tenfold, and compare it with the performance.
   Check the recorded duration, stereo channels and end of the file.
5. **Connectivity.** Select physical MIDI ports in Settings and test
   note on/off, pitch bend and clock. WinMM uses existing ports and
   creates no virtual tenfold port. Check Link with two machines on
   the same network, including tempo changes and disconnects.
