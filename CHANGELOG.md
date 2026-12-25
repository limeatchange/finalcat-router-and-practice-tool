# Changelog

## 1.2.1

- Changed: the app and uninstaller icons now carry a ROUTER label, so they stand apart from other Finalcat apps.
- Added: website and email address in the About window.
- Added: Windows version (Windows 10 or later, 64-bit) with the same routing, meters and metronome, VST3 effects, and its own installer and uninstaller.

## 1.2.0

- Fixed: the meters could stutter. They are now drawn on their own thread at 60 updates a second, and Momentary and Short Term move 40 times a second instead of 10.
- Added: English. Choose Hungarian or English in the installer, and change it any time in Settings (⌘,).
- Added: metronome (⌘K) with 12 time signatures, 30–300 BPM, tap tempo, subdivisions, 8 click sounds, and monophonic or polyphonic clicks.
- Added: project files for GitHub.

## 1.1.0

- Added: level meter window (⌘L) with BS.1770 loudness, LRA, VU, PPM and true peak.
- Added: About window with the version number.
- Settings, including the plug-in's own state, are saved on quit.

## 1.0.0

- First version: routes any audio input to any audio output, with an optional Audio Unit effect. Installer and uninstaller.
