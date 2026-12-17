# Hypercast

Hypercast shows an Android phone on a Windows PC with as little delay as possible and prepares the picture
for a stream. It places the phone in a finished layout, fills in missing frames, sharpens low resolutions
and hands the result to OBS as a single window. The connection to the phone is based on
[scrcpy](https://github.com/Genymobile/scrcpy); Hypercast adds what streamers need around it.

![Hypercast's output: a phone in a 3D frame in front of the synthwave backdrop](docs/stage.jpg)

## Download

Download **Hypercast-Setup.exe** from the [latest release](https://github.com/Amarok7777/hypercast/releases/latest).
It installs for your Windows account only and needs no administrator rights. A portable zip is available on the
same page.

| | Requirements |
|---|---|
| PC | Windows 10 or 11, 64-bit, a graphics card with DirectX 11 |
| Phone | Android 7 or newer with USB debugging; Android 11 or newer for the phone's sound |
| OBS | Version 28 or newer for the automatic setup; older versions work with a Game Capture added by hand |

Hypercast is not code-signed, so on first start Windows may show "Windows protected your PC". Choose
*More info*, then *Run anyway*. Updates are handled differently: each one is signed with the project's own key,
and Hypercast checks that signature before it installs anything.

## Getting started

1. Run the installer. Hypercast starts and shows a short welcome page.
2. Connect the phone with a USB cable that carries data. If something is still missing on the phone, such as
   USB debugging, the panel shows the steps for your phone's brand.
3. Allow USB debugging for this computer when the phone asks.
4. In Hypercast's *Extras* tab, choose *Add Hypercast to the current scene*. This uses the OBS WebSocket server
   (*Tools › WebSocket Server Settings* in OBS). To set it up by hand instead, add a *Game Capture* source for the
   window *Hypercast Output* and tick *Capture Audio*.

**Ctrl+Shift+F9** hides the picture immediately, for example before you type a password.

## Features

<img src="docs/panel.png" alt="The Hypercast control panel with the Layout tab open" width="340" align="right">

**Picture.** Decoding runs on the graphics card, in H.264 or H.265. Frame generation raises a 30 fps game to up to
240 fps, either with interpolated frames (the smoothest result, half a phone frame of extra delay) or with
predicted frames (no extra delay). FSR 1 and three AI upscaling levels sharpen phones that send a lower
resolution. If the graphics card falls behind, Hypercast lowers these settings by itself and raises them again
once there is room.

**Layout.** Landscape and vertical canvas sizes, the phone at the top, middle or bottom, a phone frame (also as a
3D phone) and a backdrop: blurred, aurora, synthwave, black, a colour of your choice or transparent. Glow,
filters such as CRT, VHS or thermal, and touch effects that show viewers where you tap, with your fingers on the
phone or with the mouse in the output window.

**Output window and fullscreen.** The window can stay small, covered or minimised; OBS still receives the full
canvas. Fullscreen opens borderless on the screen you choose, with the button in the panel, Ctrl+Shift+F6, F11
or a double-click beside the phone. Over the window the mouse pointer becomes a touch circle, which also looks
right on stream.

**Replays and recordings.** The instant replay shows the last seconds again in slow motion, with the sound at its
original pitch, and OBS can switch to a replay scene meanwhile. Clips of the last seconds are saved in the phone's
original quality without re-encoding, on request also automatically at sudden loud moments. *Record output*
saves the finished picture with sound.

**Privacy.** Hypercast can hide the picture as soon as the keyboard, the lock screen or the notification shade
opens, and a short stream delay makes sure this happens before viewers see anything. While the phone is
connected, pop-up notifications can be turned off and Do Not Disturb turned on; the phone's own settings are
restored afterwards.

**OBS.** Hypercast adds its source to the current scene, switches scenes during a replay, and its control panel
can run as a dock inside OBS.

**More.** A virtual webcam for Discord, Zoom or Teams (needs OBS installed). Xbox, PlayStation and X-input
controllers such as 8BitDo, passed on to the phone. Wi-Fi mode, and pairing without any cable on Android 11 and
newer. Twitch *chat plays* with a tap grid, roles and a pause for moderators. Separate settings per app,
shortcuts you can change, and the interface in English, German, Spanish, French, Brazilian Portuguese and
Turkish.

<br clear="right">

## Troubleshooting

**The phone is not found.** Try another cable or USB port; many cables only charge. Make sure USB debugging is on
and that you allowed this PC on the phone. If the panel reports a missing driver, its *Get the driver* button
opens the right download page.

**OBS shows nothing.** The Game Capture source has to capture the window *[Hypercast.exe]: Hypercast Output*.
*Extras › Add Hypercast to the current scene* sets this up correctly.

**No sound.** The phone's sound needs Android 11 or newer, and *Capture Audio* must be ticked in the Game Capture
source.

**H.265 can't be selected.** Install the HEVC Video Extensions from the Microsoft Store.

**Something else.** *? › Problem report* puts a zip file with the logs and settings on your desktop. Passwords
are left out and nothing is uploaded; attach the file to an issue or send it to whoever is helping you.

## Privacy and security

- USB debugging allows a computer you have approved to control the phone. Only approve your own PC, and turn
  USB debugging off when you don't need it.
- Hypercast goes online only to look for updates on GitHub, which you can turn off, and to read Twitch chat
  while *chat plays* is running.
- The OBS dock is served to this PC only and protected by a random key. The OBS password is stored encrypted
  with Windows' own data protection.

## Kurzanleitung auf Deutsch

1. **Hypercast-Setup.exe** aus dem [neuesten Release](https://github.com/Amarok7777/hypercast/releases/latest)
   herunterladen und starten. Es installiert nur für dein Benutzerkonto und braucht keine Administratorrechte.
   Warnt Windows, weil die App nicht signiert ist: *Weitere Informationen*, dann *Trotzdem ausführen*.
2. Das Handy mit einem USB-Datenkabel anschließen. Fehlt am Handy noch etwas, etwa USB-Debugging, zeigt das
   Bedienfeld die Schritte für deine Handymarke.
3. In Hypercast unter *Extras* auf *Hypercast in die aktuelle Szene einfügen* klicken. Dafür muss in OBS der
   WebSocket-Server eingeschaltet sein (*Werkzeuge › WebSocket-Servereinstellungen*).
4. **Strg+Umschalt+F9** blendet das Bild sofort aus, zum Beispiel bevor du ein Passwort eingibst.

Die ausführliche Anleitung liegt der App als `README.txt` bei und steht auch hier: [docs/README.txt](docs/README.txt).

## Building from source

You need Visual Studio 2022 with the C++ desktop workload and the Windows SDK. All dependencies are in this
repository; the build downloads nothing.

```powershell
.\build.ps1              # builds dist\Hypercast, then the portable zip and the installer in release\
.\build.ps1 -Debug       # debug build without optimisation
.\build.ps1 -Compile     # only checks that the C++ compiles
.\release.ps1 <version>  # publishes a GitHub release (needs gh auth login and the release key)
```

`version.txt` holds the version number, `update-repo.txt` the repository that installed copies check for updates.
The first build creates the update signing key: the private half is stored in `%USERPROFILE%\.hypercast-release`,
the public half in `src/update_key.h`. Keep a backup of the private half. Without it, existing installations can
no longer receive updates.

## How it works

Hypercast starts scrcpy's server on the phone through adb and receives the video, the raw sound and the touch
input over USB or Wi-Fi. Everything after that runs on the PC, most of it on the graphics card.

| Part | Files | What it does |
|---|---|---|
| Phone | `src/phone.cpp` | Finds phones over adb, starts the server, reads video, sound and the touch panel; app names, Wi-Fi and pairing, missing-driver detection; aligns the phone's clock with the PC's to measure the real delay |
| Decoder | `src/decoder.cpp` | Windows' H.264 and H.265 decoders in low-latency mode, on the graphics card or, if that is not possible, on the processor |
| Engine | `src/engine.cpp` | Frame timing, stream delay, frame generation, upscaling, instant replay, automatic performance steps |
| Output picture | `src/stage.cpp`, `shaders/stage.hlsl` | Canvas, phone frames, backdrops, filters, glow, touch effects, overlays, virtual camera |
| Frame generation | `shaders/motion.hlsl`, `shaders/interp.hlsl` | Symmetric block matching on a five-level brightness pyramid, with a per-pixel choice between neighbouring motion vectors |
| Upscaling | `shaders/fsr.hlsl`, `shaders/gen/` | AMD FSR 1, and Anime4K converted to HLSL by `tools/anime4k2hlsl.py` |
| Sound | `src/audio.cpp` | WASAPI output with a buffer that follows the phone's clock; pitch-preserving slow motion (WSOLA); loudness detection for automatic clips |
| Clips and recordings | `src/replay.cpp`, `src/recorder.cpp` | Keeps the original stream in memory (up to 400 MB) and writes clips without re-encoding; recordings are encoded on the graphics card |
| Controllers | `src/gamepad.cpp` | XInput controllers, DualShock 4 and DualSense appear on the phone as an Xbox 360 controller, through scrcpy's UHID messages |
| Network | `src/net.cpp` | obs-websocket client, the OBS dock server, signed updates from GitHub releases |
| Chat plays | `src/chat.cpp` | Read-only Twitch chat with badges; taps on a grid and swipes only |
| Panel | `ui/index.html`, `ui/lang/*.js`, `src/main.cpp` | WebView2 control panel, windows, shortcuts, tray icon and notifications, profiles, problem reports and crash dumps |
| Installer | `src/setup/setup.cpp` | Per-user installation with Start menu entry, optional desktop shortcut and autostart, and an entry in *Apps & features* |

The output window's swap chain always has the size of the canvas, so OBS captures the full resolution no matter
how large the window is on screen.

## Test options

Command-line switches used during development. They also change the saved settings.

```powershell
Hypercast.exe --file clip.h264 --size 1080x2340 --fps 30          # plays a raw H.264 file (with access unit delimiters) instead of a phone
Hypercast.exe --bench clip.h264 --size 2656x1200 --report out.txt # frame generation quality: hides every second frame and compares
Hypercast.exe --set frameGen=1 --shot shot.png --shot-after 6 --stats stats.txt --quit-after 10
Hypercast.exe --slow-gpu 4                                        # pretends the graphics card is four times slower
Hypercast.exe --soft-decode                                       # decodes on the processor
Hypercast.exe --panel-js "post('testpad')"                        # runs a panel command once the panel has loaded
Hypercast.exe --minimized                                         # starts minimised, as autostart does
```

The screenshots on this page were made with `--file` and a generated fractal video, not with a real phone.

## Measurements

Measured on the developer's PC with a current desktop graphics card and a mid-range Android 15 phone.

| What | Result |
|---|---|
| Delay from the phone's screen to the PC's screen | 82 ms; plain scrcpy measured 83 ms in the same test |
| Frame generation on a 60 fps game-like clip, every second frame hidden | 32.4 dB interpolated, 28.5 dB predicted, 21.3 dB when frames are repeated |
| Graphics card time at 2656×1200 with frame generation | about 2 ms per frame |
| 4K canvas, best AI level, 240 fps | 2.3 ms per frame |
| H.265 decoding | 0.4 ms per frame on the graphics card, 4.4 ms on the processor |

## Licence and credits

Hypercast is open source under the [MIT License](LICENSE). It builds on the work of others, whose licences
apply to their parts:

- [scrcpy](https://github.com/Genymobile/scrcpy) by Genymobile, for the server on the phone, and adb from the
  Android SDK Platform Tools, both under the Apache License 2.0 (`third_party/scrcpy/LICENSE.txt`)
- AMD FidelityFX Super Resolution 1, MIT License (`third_party/fsr1/ffx_fsr1.h`)
- [Anime4K](https://github.com/bloc97/Anime4K) by bloc97, MIT License (`third_party/anime4k/LICENSE`)
- The Microsoft WebView2 SDK (`third_party/webview2/LICENSE.txt`)

The installed app includes all of these licences, and Hypercast's own, in its `licenses` folder.
