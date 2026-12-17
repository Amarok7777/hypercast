# Hypercast

Android phone mirroring for streamers: low delay, GPU frame generation, AI upscaling, a stage for OBS.
Users get `Hypercast-Setup.exe` (installs for the current user, no admin rights) or the portable zip.

## Build

Needs Visual Studio 2022 with C++ and the Windows SDK. Nothing is downloaded during the build.

```powershell
.\build.ps1            # app into dist\Hypercast, then release\Hypercast-<version>-win64.zip and release\Hypercast-Setup.exe
.\build.ps1 -Debug     # debug build
.\build.ps1 -Compile   # only check that the C++ compiles
.\release.ps1 1.2.0    # publish on GitHub (needs gh auth login and the release key)
```

`version.txt` holds the version, `update-repo.txt` the GitHub repository updates come from.
The first build makes the update signing key: the private half goes to `%USERPROFILE%\.hypercast-release`,
the public half to `src/update_key.h`. Keep the private half safe; without it no update can be published.

## How it works

| Part | File | What it does |
|---|---|---|
| Phone | `src/phone.cpp` | Finds the phone over adb, starts scrcpy's server on it, reads video (H.264), raw sound and the touch panel; Wi-Fi mode; matches the phone's clock to the PC through log markers |
| Decoder | `src/decoder.cpp` | Windows' hardware H.264 decoder in low-latency mode |
| Engine | `src/engine.cpp` | Timing, frame generation, upscaling, instant replay, automatic performance steps |
| Stage | `src/stage.cpp`, `shaders/stage.hlsl` | Canvas, 3D phone, backdrops, filters, glow, touch effects, overlay texts, virtual camera |
| Frame generation | `shaders/motion.hlsl`, `interp.hlsl` | Symmetric block matching on a 5-level brightness pyramid; per-pixel choice between neighbouring motion vectors |
| Upscaling | `shaders/fsr.hlsl`, `shaders/gen/` | AMD FSR 1, and Anime4K translated by `tools/anime4k2hlsl.py` |
| Sound | `src/audio.cpp` | WASAPI with a buffer that adjusts to the phone's clock |
| Clips | `src/replay.cpp` | Keeps the original stream in memory; clips are written without re-encoding |
| Controllers | `src/gamepad.cpp` | XInput controllers become an Xbox 360 HID device on the phone (scrcpy's UHID messages) |
| Network | `src/net.cpp` | obs-websocket client, the token-protected OBS dock server, signed updates from GitHub releases |
| Chat plays | `src/chat.cpp` | Read-only Twitch chat; grid taps and swipes only |
| Panel | `ui/index.html`, `src/main.cpp` | WebView2 control panel (English and German), profiles per app, hotkeys, windows, uninstall |
| Installer | `src/setup/setup.cpp` | Per-user install with Start menu entry and an Apps & features entry |

The output window's swap chain always has the canvas size, so OBS Game Capture records the full canvas
however small the window is.

## Test modes

These also change the saved settings.

```powershell
Hypercast.exe --file clip.h264 --size 2656x1200 --fps 30          # play a raw H.264 file (with access unit delimiters) instead of the phone
Hypercast.exe --bench clip.h264 --size 2656x1200 --report out.txt # frame generation quality: hides every second frame and compares
Hypercast.exe --set frameGen=1 --shot shot.png --shot-after 6 --stats stats.txt --quit-after 10
Hypercast.exe --slow-gpu 4                                        # pretend the graphics card is 4x slower (automatic performance)
Hypercast.exe --panel-js "post('testpad')"                        # run a panel command once the panel has loaded
```

## Measured on the developer's PC (a current desktop graphics card, a mid-range Android 15 phone)

- Delay from phone to screen: the same as plain scrcpy (82 ms vs 83 ms in the same test); Hypercast's own
  estimate from capture on the phone to output is about 65 ms.
- Frame generation on a 60 fps game-like clip with every second frame hidden: 32.4 dB against
  21.3 dB for repeating frames; instant mode 28.5 dB. About 2 ms GPU time per frame at 2656x1200.
- 4K canvas with the best AI upscaler and 240 fps frame generation: 2.3 ms GPU time per frame on that card.
- OBS Game Capture: full 2560x1440 canvas at 60 fps, also while the window is minimised.

## Licences

scrcpy server and adb (Apache 2.0), AMD FSR 1 (MIT), Anime4K (MIT), WebView2 SDK loader. See `dist/Hypercast/licenses`.
