# Finalcat Router

<img src="Resources/logo.png" width="120" alt="Finalcat logó">

**Gyakorlóeszköz gitárosoknak.** A Finalcat Router elsősorban azoknak a gitárosoknak készült, akik nem akarnak DAW-ot és projektet nyitogatni csak azért, hogy gitározzanak.

Kis macOS és Windows app, amely egy audio bemenet jelét egy audio kimenetre küldi. Bedugsz egy USB-s gitárerősítőt vagy modellezőt, például egy Fractal FM3-at, és egy másik hangkártyán, például egy Scarlett 2i2-n szólal meg, DAW nélkül.

[In English](README.md)

<img src="docs/main-hu.png" width="380" alt="Főablak"> <img src="docs/meter-hu.png" width="460" alt="Jelszintmérő ablak">

## Funkciók

- Bármelyik audio bemenet és kimenet választható, mindkettőn mono csatorna vagy sztereó pár.
- Az utolsó beállításokkal nyílik meg, és magától elindul. Ha egy eszközt kihúzol, megvárja és újracsatlakozik.
- Effekt tehető a jelútba, például a Line 6 Helix Native: macOS-en Audio Unit, Windowson VST3.
- Jelszintmérő ablak: BS.1770 Momentary, Short Term és Integrated, LRA, VU, PPM és true peak.
- Metronóm: 12 ütemfajta, 30–300 BPM, tap tempo, osztások, 8 klikkhang, monofonikus vagy polifonikus klikk.
- Magyar és angol nyelv.

## Telepítés macOS-re

macOS 13 vagy újabb kell hozzá, Apple silicon vagy Intel gépen.

**[A Finalcat-Router-1.2.1.pkg letöltése](https://github.com/limeatchange/finalcat-router-and-practice-tool/raw/main/download/Finalcat-Router-1.2.1.pkg)**

Nyisd meg, és kövesd a lépéseket. Az app ide kerül: `/Applications/Finalcat Router`. Első indításkor a macOS mikrofon-hozzáférést kér; engedélyezd, mert ez minden audio bemenetre vonatkozik.

A csomag nincs Apple Developer ID-val aláírva. Ha a macOS blokkolja a letöltött példányt, a Rendszerbeállítások → Adatvédelem és biztonság oldalon engedélyezheted.

Eltávolítás: `Uninstall Finalcat Router`, ugyanabban a mappában.

## Telepítés Windowsra

<img src="docs/windows-main-hu.png" width="380" alt="Főablak Windowson">

64 bites Windows 10 vagy újabb kell hozzá. A telepítő kb. 0,6 MB, nem kér rendszergazdai jogot, és semmi mást nem kell mellé telepíteni.

**[A Finalcat-Router-1.2.1-Setup.exe letöltése](https://github.com/limeatchange/finalcat-router-and-practice-tool/raw/main/download/Finalcat-Router-1.2.1-Setup.exe)**

A telepítő nincs aláírva. Ha a Windows SmartScreen figyelmeztet, válaszd a További információ → Futtatás mindenképpen lehetőséget.

Ha nem jön hang, a Gépház → Adatvédelem és biztonság → Mikrofon oldalon engedélyezd az asztali appoknak a mikrofont, mert ez minden audio bemenetre vonatkozik.

Az app WASAPI-t használ, nem ASIO-t. A legkisebb késleltetéshez válassz kis puffert, és próbáld ki a Beállításokban a Kizárólagos módot; amíg ez be van kapcsolva, más program nem használhatja a két eszközt. A VST3 pluginokat innen olvassa: `C:\Program Files\Common Files\VST3`. Az 1.2.1-es változat Windows Server 2025-ön, virtuális hangkábellel lett kipróbálva, valódi hangkártyával és Helix Native-val még nem.

Eltávolítás: Gépház → Alkalmazások → Telepített alkalmazások.

## Billentyűk

| macOS | Windows | Művelet |
| --- | --- | --- |
| ⌃Szóköz | Ctrl+Szóköz | Audio be vagy ki |
| ⌘. | Ctrl+. | Némítás |
| ⌘K | Ctrl+K | Metronóm be vagy ki |
| ⌘L | Ctrl+L | Jelszintmérő |
| ⌘, | Ctrl+, | Beállítások |

## Fordítás

Csak akkor kell, ha magad akarod elkészíteni a telepítőt.

### macOS

A Terminálban:

1. Telepítsd az Xcode Command Line Toolst, ha még nincs meg:
   ```sh
   xcode-select --install
   ```
2. Töltsd le a kódot, és fordítsd le:
   ```sh
   git clone https://github.com/limeatchange/finalcat-router-and-practice-tool.git
   cd finalcat-router-and-practice-tool
   bash build.sh
   ```
3. Nyisd meg a telepítőt:
   ```sh
   open dist/Finalcat-Router-1.2.1.pkg
   ```

A telepítő a `dist/` mappába kerül.

### Windows

A windowsos változat Linuxon vagy a Windows WSL-jében fordul, és a `dist/windows/` mappába kerül:

```sh
sudo apt install g++-mingw-w64-x86-64 nsis
bash windows/build.sh
```

A működés leírása az [angol README-ben](README.md#how-it-works) van.

## Licenc

A kód [MIT licencű](LICENSE). A Finalcat név és logó nem tartozik alá.

## Kapcsolat

[finalcat.sk](https://finalcat.sk) · [hello@finalcat.sk](mailto:hello@finalcat.sk)
