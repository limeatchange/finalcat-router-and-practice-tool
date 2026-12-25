# Finalcat Router and practice tool

<img src="Resources/logo.png" width="120" alt="Finalcat logo">

**A practice tool for guitarists.** Finalcat Router is made mainly for guitar players who don't want to open a DAW and load a project just to play guitar.

A small app for macOS and Windows that sends one audio input to one audio output. Plug in a USB guitar amp or modeller, such as a Fractal/Helix/etc., and hear it through another interface, such as your external sound card, without opening a DAW.

[Magyarul](README.hu.md)

<img src="docs/main-en.png" width="380" alt="Main window"> <img src="docs/meter-en.png" width="460" alt="Level meter window">

## Features

- Pick any audio input and any audio output, with a mono channel or a stereo pair on each.
- Reopens with your last settings and starts by itself. If a device is unplugged, it waits and reconnects.
- Optional effect in the signal path, such as Line 6 Helix Native: Audio Unit on macOS, VST3 on Windows.
- Level meter window: BS.1770 Momentary, Short Term and Integrated, LRA, VU, PPM and true peak.
- Metronome: 12 time signatures, 30–300 BPM, tap tempo, subdivisions, 8 click sounds, monophonic or polyphonic.
- Hungarian and English.

## Install on macOS

You need macOS 13 or later, on Apple silicon or Intel.

**[Download Finalcat-Router-1.2.1.pkg](https://github.com/limeatchange/finalcat-router-and-practice-tool/raw/main/download/Finalcat-Router-1.2.1.pkg)**

Open it and follow the steps. The app goes to `/Applications/Finalcat Router`. On first launch macOS asks for microphone access; allow it, because that covers every audio input.

The package is not signed with an Apple Developer ID. If macOS blocks a downloaded copy, open System Settings → Privacy & Security and choose Open Anyway.

To remove it, open `Uninstall Finalcat Router` in the same folder.

## Install on Windows

<img src="docs/windows-main-en.png" width="380" alt="Main window on Windows">

You need 64-bit Windows 10 or later. The installer is about 0.6 MB, needs no administrator rights and no extra runtime.

**[Download Finalcat-Router-1.2.1-Setup.exe](https://github.com/limeatchange/finalcat-router-and-practice-tool/raw/main/download/Finalcat-Router-1.2.1-Setup.exe)**

The installer is not signed. If Windows shows "Windows protected your PC", choose More info → Run anyway.

If no sound arrives, open Settings → Privacy & security → Microphone and let desktop apps use the microphone, because that covers every audio input.

The app uses WASAPI, not ASIO. For the shortest delay choose a small buffer, and try Exclusive mode in Settings; other programs can't use the two devices while it is on. VST3 plug-ins are read from `C:\Program Files\Common Files\VST3`. The 1.2.1 version was tested on Windows Server 2025 with a virtual audio cable, not yet with real interfaces or Helix Native.

To remove it, use Settings → Apps → Installed apps.

## Shortcuts

| macOS | Windows | Action |
| --- | --- | --- |
| ⌃Space | Ctrl+Space | Audio on or off |
| ⌘. | Ctrl+. | Mute |
| ⌘K | Ctrl+K | Metronome on or off |
| ⌘L | Ctrl+L | Level meter |
| ⌘, | Ctrl+, | Settings |

## Build

You only need this if you want to build the installer yourself.

### macOS

In Terminal:

1. Install the Xcode Command Line Tools, if you don't have them:
   ```sh
   xcode-select --install
   ```
2. Get the code and build:
   ```sh
   git clone https://github.com/limeatchange/finalcat-router-and-practice-tool.git
   cd finalcat-router-and-practice-tool
   bash build.sh
   ```
3. Open the installer:
   ```sh
   open dist/Finalcat-Router-1.2.1.pkg
   ```

The script runs the tests and writes the installer to `dist/`. To sign it, set `SIGN_APP` and `SIGN_PKG` to your Developer ID certificate names.

Pushing a tag such as `v1.2.1` to GitHub makes the workflow build the installer and attach it to a draft release.

### Windows

The Windows version is built on Linux, or in WSL on Windows:

```sh
sudo apt install g++-mingw-w64-x86-64 nsis
bash windows/build.sh
```

The script runs the tests and writes the app and its installer to `dist/windows/`.

## How it works

On macOS, two different devices are joined in a private aggregate device, so CoreAudio corrects the drift between their clocks and no extra buffer is needed. One callback reads the input, runs the Audio Unit, adds the metronome and writes the output.

On Windows, one thread serves both WASAPI devices. A resampler between them follows the drift of the two clocks, so the devices may also run at different sample rates.

| Path | Content |
| --- | --- |
| `Sources/Engine` | Audio engine (Objective-C) and signal processing (C) |
| `Sources/App` | The macOS app (SwiftUI) |
| `Sources/Uninstaller` | The uninstaller |
| `Tests` | Meter tests with EBU Tech 3341 and 3342 signals, metronome and channel tests |
| `installer` | macOS installer pages and language choice |
| `windows` | The Windows app (C and C++, Direct2D), its VST3 host and installer |

## License

The code is under the [MIT License](LICENSE). The Finalcat name and logo are not covered by it. `windows/vendor` holds Steinberg's VST3 C interface under [its own licence](windows/vendor/LICENSE-vst3_c_api.txt). Helix is a trademark of Yamaha Guitar Group; Fractal Audio, Focusrite and Scarlett belong to their owners. This project is not affiliated with them.

## Contact

[finalcat.sk](https://finalcat.sk) · [hello@finalcat.sk](mailto:hello@finalcat.sk)
