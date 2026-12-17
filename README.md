# Hypercast

Your Android phone on your PC, made for streaming with OBS: low delay, smooth frame generation,
AI upscaling and a stage around the phone.

![The stage: a 3D phone in front of the synthwave backdrop](docs/stage.jpg)

**[Download the latest version](https://github.com/Amarok7777/hypercast/releases/latest)**: `Hypercast-Setup.exe`
(installs for your user account, no administrator rights) or the portable zip.
Windows 10 or 11 (64-bit), a graphics card with DirectX 11, Android 7 or newer; phone sound needs Android 11.

The app is not signed. Windows may say "Windows protected your PC": click *More info*, then *Run anyway*.
Updates are signed with the project's own key and checked before they install.

## Quick start

1. Run `Hypercast-Setup.exe`.
2. Plug the phone in with a USB data cable. Hypercast shows what is still missing on the phone,
   for example how to turn on USB debugging for your brand.
3. In OBS: *Extras › Add Hypercast to the current scene* (OBS 28 or newer, WebSocket server on).
   By hand: Game Capture of the window *Hypercast Output*, with *Capture Audio* ticked.
4. Before you open anything private: **Ctrl+Shift+F9** hides the picture at once.

<img src="docs/panel.png" alt="The control panel, Stage tab" width="360" align="right">

## What it does

- **Picture**: hardware decoding (H.264 or H.265), frame generation up to 240 fps, FSR 1 and AI upscaling,
  colour controls; turns itself down when the graphics card can't keep up.
- **Stage**: canvas sizes for landscape and vertical streams, a 3D phone, backdrops that take the screen's
  colours, glow, retro filters, touch effects.
- **Replay and clips**: instant slow-motion replay (the sound keeps its pitch), clips of the last seconds
  without re-encoding, automatic clips at sudden loud moments, recordings of the whole stage.
- **Privacy**: hides the picture when the keyboard, lock screen or notifications open; an optional viewer
  delay so the shield is always in time; no pop-up banners while connected.
- **OBS**: adds itself to the scene, switches scenes during a replay, the panel works as an OBS dock.
- **Extras**: virtual webcam for Discord, Zoom or Teams; Xbox and PlayStation controllers on the phone;
  Wi-Fi and cable-free pairing; Twitch *chat plays* with roles and moderator pause; own settings per app;
  shortcuts you can change; English, Deutsch, Español, Français, Português (Brasil), Türkçe.

If something goes wrong, *? › Problem report* puts a zip with the logs on the desktop (no passwords, nothing is uploaded).

## Kurzanleitung auf Deutsch

1. `Hypercast-Setup.exe` aus den [Releases](https://github.com/Amarok7777/hypercast/releases/latest) starten.
   Warnt Windows, weil die App nicht signiert ist: *Weitere Informationen*, dann *Trotzdem ausführen*.
2. Handy per USB-Datenkabel anschließen. Hypercast zeigt, was am Handy noch fehlt.
3. In OBS: *Extras › Hypercast in die aktuelle Szene einfügen*.
4. **Strg+Umschalt+F9** blendet das Bild sofort aus.

Mehr steht in [docs/README.txt](docs/README.txt), derselben Anleitung, die neben der App liegt.

<br clear="right">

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
the public half to `src/update_key.h`. Keep a copy of the private half somewhere safe; without it no update can be published.

## How it works

| Part | File | What it does |
|---|---|---|
| Phone | `src/phone.cpp` | Finds phones over adb (several at once, chosen in the panel), starts scrcpy's server, reads video, raw sound and the touch panel; app names; Wi-Fi and pairing; notices a missing ADB driver; matches the phone's clock to the PC through log markers |
| Decoder | `src/decoder.cpp` | Windows' H.264 and H.265 decoders in low-latency mode, on the graphics card, or on the processor when that is not possible |
| Engine | `src/engine.cpp` | Timing, viewer delay, frame generation, upscaling, instant replay, automatic performance steps |
| Stage | `src/stage.cpp`, `shaders/stage.hlsl` | Canvas, 3D phone, backdrops, filters, glow, touch effects, overlay texts, virtual camera (1080p, 720p, vertical; at least 30 fps) |
| Frame generation | `shaders/motion.hlsl`, `interp.hlsl` | Symmetric block matching on a 5-level brightness pyramid; per-pixel choice between neighbouring motion vectors |
| Upscaling | `shaders/fsr.hlsl`, `shaders/gen/` | AMD FSR 1, and Anime4K translated by `tools/anime4k2hlsl.py` |
| Sound | `src/audio.cpp` | WASAPI with a buffer that adjusts to the phone's clock; slow motion keeps the pitch (WSOLA); detects sudden loud moments |
| Clips | `src/replay.cpp`, `src/recorder.cpp` | Keeps the original stream in memory (at most 400 MB); clips are written without re-encoding; stage recordings are encoded on the graphics card |
| Controllers | `src/gamepad.cpp` | XInput controllers, DualShock 4 and DualSense become an Xbox 360 HID device on the phone (scrcpy's UHID messages) |
| Network | `src/net.cpp` | obs-websocket client, the token-protected OBS dock server, signed updates from GitHub releases |
| Chat plays | `src/chat.cpp` | Read-only Twitch chat with badges; grid taps and swipes only; who may play, a pause per viewer, `!pause` and `!resume` for moderators |
| Panel | `ui/index.html`, `ui/lang/*.js`, `src/main.cpp` | WebView2 control panel in six languages, welcome page, profiles per app, own shortcuts, tray icon and Windows notifications, window places, problem reports and crash dumps |
| Installer | `src/setup/setup.cpp` | Per-user install with Start menu entry, optional desktop shortcut and autostart, an Apps & features entry |

The output window's swap chain always has the canvas size, so OBS Game Capture records the full canvas
however small the window is.

## Test modes

These also change the saved settings.

```powershell
Hypercast.exe --file clip.h264 --size 1080x2340 --fps 30          # play a raw H.264 file (with access unit delimiters) instead of the phone
Hypercast.exe --bench clip.h264 --size 2656x1200 --report out.txt # frame generation quality: hides every second frame and compares
Hypercast.exe --set frameGen=1 --shot shot.png --shot-after 6 --stats stats.txt --quit-after 10
Hypercast.exe --slow-gpu 4                                        # pretend the graphics card is 4x slower (automatic performance)
Hypercast.exe --soft-decode                                       # decode on the processor
Hypercast.exe --panel-js "post('testpad')"                        # run a panel command once the panel has loaded
Hypercast.exe --minimized                                         # how autostart opens it
```

The screenshots above come from `--file` with a generated fractal clip, not from a real phone.

## Measured on the developer's PC (a current desktop graphics card, a mid-range Android 15 phone)

- Delay from phone to screen: the same as plain scrcpy (82 ms vs 83 ms in the same test); Hypercast's own
  estimate from capture on the phone to output is about 65 ms.
- Frame generation on a 60 fps game-like clip with every second frame hidden: 32.4 dB against
  21.3 dB for repeating frames; instant mode 28.5 dB. About 2 ms GPU time per frame at 2656x1200.
- 4K canvas with the best AI upscaler and 240 fps frame generation: 2.3 ms GPU time per frame on that card.
- H.265 decoding: 0.4 ms per frame on the graphics card, 4.4 ms on the processor.
- OBS Game Capture: full 2560x1440 canvas at 60 fps, also while the window is minimised.

## Licences

scrcpy server and adb (Apache 2.0), AMD FSR 1 (MIT), Anime4K (MIT), WebView2 SDK loader. See `dist/Hypercast/licenses`.
