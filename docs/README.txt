HYPERCAST
Your Android phone on your PC, made for streaming.
(Deutsch weiter unten)

START
1. Run Hypercast-Setup.exe. It installs for your user account only, no admin rights needed.
   You can add a desktop shortcut and let it start with Windows.
   Windows may warn "Windows protected your PC" because the app is not signed:
   click "More info", then "Run anyway".
   (Portable instead: unzip the whole folder and run Hypercast.exe.)
2. Plug in your phone with a USB data cable. The app tells you what to do on the
   phone, including how to turn on USB debugging for your phone brand, and where to
   get a driver if Windows is missing one.

OBS
Extras > "Add Hypercast to the current scene" does it for you (OBS 28 or newer,
Tools > WebSocket Server Settings switched on). By hand: Sources > + > Game Capture >
Capture specific window > [Hypercast.exe]: Hypercast Output, tick "Capture Audio".
The output window may be small, covered or minimised.

MORE
- Replay > Record output: saves exactly what OBS receives, with sound.
- Privacy > Stream delay: viewers see the picture a little later, so the automatic
  shield is always in time. Pop-up notification banners stay off while connected.
- Extras > Virtual webcam: the output picture appears as "OBS Virtual Camera" in Discord,
  Zoom or Teams (needs OBS installed, its own virtual camera off). 1080p, 720p or vertical.
- Extras > Controllers: Xbox and PlayStation controllers, and controllers in X-input
  mode (such as 8BitDo), work on the phone.
- Extras > Without cable: continue over Wi-Fi, or pair without any cable on
  Android 11 and newer (Developer options > Wireless debugging > Pair with code).
- The layers row under the phone name gives the open app its own settings.
- Layout > Position: the phone at the top, middle or bottom, for example to leave room
  for a camera in a vertical stream.
- Layout > Output window: the screen fullscreen opens on, and the mouse pointer over
  the window (a touch circle that also looks right on stream, Windows' arrow, or none).
- The globe at the top switches the language: English, Deutsch, Español,
  Français, Português (Brasil), Türkçe.

SHORTCUTS (work everywhere, change them under ? > Shortcuts)
Ctrl+Shift+F9   hide the screen (privacy)   Ctrl+Shift+F10  save a clip
Ctrl+Shift+F11  instant replay              Ctrl+Shift+F8   screenshot
Ctrl+Shift+F7   record the output         Ctrl+Shift+F6   fullscreen
In the output window: F11 or a double-click beside the phone for fullscreen, Esc ends it.
Clips, recordings and screenshots go to Videos\Hypercast.

NEEDS
Windows 10 or 11 (64-bit), a graphics card with DirectX 11, Android 7 or newer.
Phone sound needs Android 11 or newer. H.265 needs the HEVC Video Extensions from
the Microsoft Store.

GOOD TO KNOW
- USB debugging lets a PC you allowed control the phone. Only allow your own PC,
  and turn it off when you don't need it.
- While connected, the phone's sound plays on the PC instead of the phone.
- Something wrong? ? > Problem report puts a zip on your desktop (logs and settings,
  no passwords). Send it to whoever helps you.
- Uninstall in Windows Settings > Apps. Settings and a log are in %LOCALAPPDATA%\Hypercast.
- Hypercast is open source under the MIT License. It builds on scrcpy (Apache 2.0),
  AMD FSR 1 and Anime4K (MIT); all licences are in the "licenses" folder.


DEUTSCH

START
1. Hypercast-Setup.exe starten. Es installiert nur für dein Benutzerkonto, ohne
   Administratorrechte. Auf Wunsch mit Desktop-Verknüpfung und Start mit Windows.
   Windows warnt evtl. "Der Computer wurde durch Windows geschützt", weil die App
   nicht signiert ist: "Weitere Informationen", dann "Trotzdem ausführen".
   (Ohne Installation: den ganzen Ordner entpacken und Hypercast.exe starten.)
2. Das Handy mit einem USB-Datenkabel anschließen. Die App erklärt, was am Handy
   zu tun ist, auch wie man USB-Debugging für die eigene Handymarke einschaltet und
   wo es einen Treiber gibt, falls Windows einer fehlt.

OBS
Extras > "Hypercast in die aktuelle Szene einfügen" macht es für dich (OBS 28 oder
neuer, Werkzeuge > WebSocket-Servereinstellungen eingeschaltet). Von Hand: Quellen >
+ > Spielaufnahme > Bestimmtes Fenster erfassen > [Hypercast.exe]: Hypercast Output,
"Audio erfassen" ankreuzen. Das Ausgabefenster darf klein, verdeckt oder minimiert sein.

MEHR
- Replay > Ausgabe aufnehmen: speichert genau das, was OBS bekommt, mit Ton.
- Schutz > Stream-Verzögerung: Die Zuschauer sehen das Bild etwas später, so greift
  der automatische Schutz immer rechtzeitig. Benachrichtigungs-Pop-ups bleiben aus,
  solange das Handy verbunden ist.
- Extras > Virtuelle Webcam: Das Ausgabebild erscheint als "OBS Virtual Camera" in Discord,
  Zoom oder Teams (OBS muss installiert sein, seine eigene Kamera aus). 1080p, 720p
  oder hochkant.
- Extras > Controller: Xbox- und PlayStation-Controller sowie Controller im X-Input-
  Modus (etwa von 8BitDo) funktionieren am Handy.
- Extras > Ohne Kabel: auf WLAN wechseln, oder ab Android 11 ganz ohne Kabel
  koppeln (Entwickleroptionen > Kabelloses Debugging > Über Kopplungscode koppeln).
- Die Ebenen-Zeile unter dem Handynamen gibt der offenen App eigene Einstellungen.
- Layout > Ausrichtung: das Handy oben, mittig oder unten, etwa um im Hochkant-Stream
  Platz für eine Kamera zu lassen.
- Layout > Ausgabefenster: auf welchem Bildschirm das Vollbild aufgeht, und der
  Mauszeiger über dem Fenster (Touch-Kreis, der auch im Stream gut aussieht,
  Windows-Pfeil oder unsichtbar).
- Die Weltkugel oben wechselt die Sprache: English, Deutsch, Español, Français,
  Português (Brasil), Türkçe.

TASTEN (funktionieren überall, änderbar unter ? > Tastenkürzel)
Strg+Umschalt+F9   Bild ausblenden          Strg+Umschalt+F10  Clip speichern
Strg+Umschalt+F11  Sofort-Replay            Strg+Umschalt+F8   Screenshot
Strg+Umschalt+F7   Ausgabe aufnehmen        Strg+Umschalt+F6   Vollbild
Im Ausgabefenster: F11 oder Doppelklick neben das Handy für Vollbild, Esc beendet es.
Clips, Aufnahmen und Screenshots landen in Videos\Hypercast.

BRAUCHT
Windows 10 oder 11 (64 Bit), eine Grafikkarte mit DirectX 11, Android 7 oder neuer.
Handyton braucht Android 11 oder neuer. H.265 braucht die HEVC-Videoerweiterungen
aus dem Microsoft Store.

GUT ZU WISSEN
- Mit USB-Debugging kann ein erlaubter PC das Handy steuern. Nur den eigenen PC
  erlauben und es ausschalten, wenn man es nicht braucht.
- Solange verbunden, kommt der Handyton aus dem PC statt aus dem Handy.
- Etwas klappt nicht? ? > Fehlerbericht legt eine Zip-Datei auf den Desktop (Logs und
  Einstellungen, keine Passwörter). Schick sie an die Person, die dir hilft.
- Deinstallieren in den Windows-Einstellungen unter Apps. Einstellungen und ein Log
  liegen in %LOCALAPPDATA%\Hypercast.
- Hypercast ist quelloffen unter der MIT-Lizenz. Es baut auf scrcpy (Apache 2.0),
  AMD FSR 1 und Anime4K (MIT) auf; alle Lizenzen liegen im Ordner "licenses".
