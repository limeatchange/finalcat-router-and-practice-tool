# Finalcat Router

<img src="Resources/logo.png" width="120" alt="Finalcat logó">

**Gyakorlóeszköz gitárosoknak.** A Finalcat Router elsősorban azoknak a gitárosoknak készült, akik nem akarnak DAW-ot és projektet nyitogatni csak azért, hogy gitározzanak.

Kis macOS app, amely egy audio bemenet jelét egy audio kimenetre küldi. Bedugsz egy USB-s gitárerősítőt vagy modellezőt, például egy Fractal FM3-at, és egy másik hangkártyán, például egy Scarlett 2i2-n szólal meg, DAW nélkül.

[In English](README.md)

<img src="docs/main-hu.png" width="380" alt="Főablak"> <img src="docs/meter-hu.png" width="460" alt="Jelszintmérő ablak">

## Funkciók

- Bármelyik audio bemenet és kimenet választható, mindkettőn mono csatorna vagy sztereó pár.
- Az utolsó beállításokkal nyílik meg, és magától elindul. Ha egy eszközt kihúzol, megvárja és újracsatlakozik.
- Audio Unit effekt tehető a jelútba, például a Line 6 Helix Native. A VST pluginokat nem kezeli.
- Jelszintmérő ablak: BS.1770 Momentary, Short Term és Integrated, LRA, VU, PPM és true peak.
- Metronóm: 12 ütemfajta, 30–300 BPM, tap tempo, osztások, 8 klikkhang, monofonikus vagy polifonikus klikk.
- Magyar és angol nyelv.

## Telepítés

macOS 13 vagy újabb kell hozzá, Apple silicon vagy Intel gépen.

**[A Finalcat-Router-1.2.1.pkg letöltése](https://github.com/limeatchange/finalcat-router-and-practice-tool/raw/main/download/Finalcat-Router-1.2.1.pkg)**

Nyisd meg, és kövesd a lépéseket. Az app ide kerül: `/Applications/Finalcat Router`. Első indításkor a macOS mikrofon-hozzáférést kér; engedélyezd, mert ez minden audio bemenetre vonatkozik.

A csomag nincs Apple Developer ID-val aláírva. Ha a macOS blokkolja a letöltött példányt, a Rendszerbeállítások → Adatvédelem és biztonság oldalon engedélyezheted.

Eltávolítás: `Uninstall Finalcat Router`, ugyanabban a mappában.

## Billentyűk

| Billentyű | Művelet |
| --- | --- |
| ⌃Szóköz | Audio be vagy ki |
| ⌘. | Némítás |
| ⌘K | Metronóm be vagy ki |
| ⌘L | Jelszintmérő |
| ⌘, | Beállítások |

## Fordítás

Csak akkor kell, ha magad akarod elkészíteni a telepítőt. A Terminálban:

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

A telepítő a `dist/` mappába kerül. A működés leírása az [angol README-ben](README.md#how-it-works) van.

## Licenc

A kód [MIT licencű](LICENSE). A Finalcat név és logó nem tartozik alá.

## Kapcsolat

[finalcat.sk](https://finalcat.sk) · [hello@finalcat.sk](mailto:hello@finalcat.sk)
