#!/bin/bash
# Builds dist/Finalcat-Router-<version>.pkg. Needs only the Xcode Command Line Tools.
set -euo pipefail
cd "$(dirname "$0")"

VERSION=1.2.1
ID=com.finalcat.router
MIN=13.0
WORK="$(mktemp -d /tmp/finalcat-router.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT
SDK="$(xcrun --sdk macosx --show-sdk-path)"
STAGE="$WORK/root/Finalcat Router"
APP="$STAGE/Finalcat Router.app"
UNINSTALL="$STAGE/Uninstall Finalcat Router.app"

xcrun clang -Wall -Wextra Tests/dsp_test.c Sources/Engine/fc_dsp.c -o "$WORK/dsp_test"
"$WORK/dsp_test"
xcrun clang -O2 -Wall -Wextra Tests/meter_test.c Sources/Engine/fc_meter.c -o "$WORK/meter_test"
"$WORK/meter_test" > "$WORK/meter.log" || { cat "$WORK/meter.log"; exit 1; }
tail -1 "$WORK/meter.log"
xcrun clang -O2 -Wall -Wextra Tests/metro_test.c Sources/Engine/fc_metro.c -o "$WORK/metro_test"
"$WORK/metro_test"

plist() {  # name id executable icon extra
    cat <<XML
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>$1</string>
<key>CFBundleDisplayName</key><string>$1</string>
<key>CFBundleIdentifier</key><string>$2</string>
<key>CFBundleExecutable</key><string>$3</string>
<key>CFBundleIconFile</key><string>$4</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
<key>CFBundleDevelopmentRegion</key><string>en</string>
<key>CFBundleLocalizations</key><array><string>en</string><string>hu</string></array>
<key>CFBundleShortVersionString</key><string>$VERSION</string>
<key>CFBundleVersion</key><string>$VERSION</string>
<key>LSMinimumSystemVersion</key><string>$MIN</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSPrincipalClass</key><string>NSApplication</string>
$5
</dict></plist>
XML
}

mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$UNINSTALL/Contents/MacOS" "$UNINSTALL/Contents/Resources"
for ARCH in arm64 x86_64; do
    T="$ARCH-apple-macos$MIN"
    O="$WORK/$ARCH"
    mkdir -p "$O"
    xcrun clang -c -O2 -Wall -target "$T" -isysroot "$SDK" Sources/Engine/fc_dsp.c -o "$O/fc_dsp.o"
    xcrun clang -c -O2 -Wall -target "$T" -isysroot "$SDK" Sources/Engine/fc_meter.c -o "$O/fc_meter.o"
    xcrun clang -c -O2 -Wall -target "$T" -isysroot "$SDK" Sources/Engine/fc_metro.c -o "$O/fc_metro.o"
    xcrun clang -c -O2 -Wall -fobjc-arc -target "$T" -isysroot "$SDK" Sources/Engine/FCEngine.m -o "$O/FCEngine.o"
    xcrun swiftc -O -swift-version 5 -target "$T" -sdk "$SDK" -module-name FinalcatRouter \
        -import-objc-header Sources/App/Bridging-Header.h Sources/App/*.swift "$O/fc_dsp.o" "$O/fc_meter.o" "$O/fc_metro.o" "$O/FCEngine.o" \
        -framework CoreAudio -framework AudioToolbox -framework AVFoundation -framework AVFAudio \
        -framework CoreAudioKit -framework AppKit -framework SwiftUI -o "$O/router"
    xcrun swiftc -O -swift-version 5 -target "$T" -sdk "$SDK" Sources/Uninstaller/main.swift -o "$O/uninstall"
done
xcrun lipo -create "$WORK"/{arm64,x86_64}/router -output "$APP/Contents/MacOS/Finalcat Router"
xcrun lipo -create "$WORK"/{arm64,x86_64}/uninstall -output "$UNINSTALL/Contents/MacOS/Uninstall"

plist "Finalcat Router" "$ID" "Finalcat Router" AppIcon \
    "<key>NSMicrophoneUsageDescription</key><string>To pass on the sound of the audio input you choose, such as a USB guitar amp.</string>
<key>LSApplicationCategoryType</key><string>public.app-category.music</string>" > "$APP/Contents/Info.plist"
plist "Uninstall Finalcat Router" "$ID.uninstaller" Uninstall AppIcon \
    "<key>NSAppleEventsUsageDescription</key><string>To delete the program.</string>" > "$UNINSTALL/Contents/Info.plist"
cp Resources/logo.png Resources/wordmark.png Resources/AppIcon.icns "$APP/Contents/Resources/"
for L in en hu; do
    mkdir -p "$APP/Contents/Resources/$L.lproj"
    cp "Resources/$L.lproj/InfoPlist.strings" "$APP/Contents/Resources/$L.lproj/"
done
cp Resources/UninstallIcon.icns "$UNINSTALL/Contents/Resources/AppIcon.icns"

# Ad-hoc signature by default; pass SIGN_APP / SIGN_PKG to use Developer ID certificates.
xattr -cr "$STAGE"
for B in "$APP" "$UNINSTALL"; do
    if [ -n "${SIGN_APP:-}" ]; then
        codesign --force --options runtime --timestamp --entitlements installer/router.entitlements -s "$SIGN_APP" "$B"
    else
        codesign --force -s - "$B"
    fi
    codesign --verify --strict "$B"
done

# Without this, Installer would "update" any other copy of the app it finds on the disk instead.
pkgbuild --analyze --root "$WORK/root" "$WORK/components.plist" >/dev/null
for i in 0 1; do /usr/libexec/PlistBuddy -c "Set :$i:BundleIsRelocatable false" "$WORK/components.plist"; done
mkdir -p "$WORK/pkg" "$WORK/res" dist
pkgbuild --root "$WORK/root" --component-plist "$WORK/components.plist" --identifier "$ID.pkg" \
    --version "$VERSION" --install-location /Applications "$WORK/pkg/router.pkg"
# The language choice on the installer's Custom page: each package only records the pick for the app's next launch.
for L in hu en; do
    mkdir -p "$WORK/lang-$L"
    sed "s/@LANGUAGE@/$L/" installer/language-postinstall.sh > "$WORK/lang-$L/postinstall"
    chmod +x "$WORK/lang-$L/postinstall"
    pkgbuild --nopayload --scripts "$WORK/lang-$L" --identifier "$ID.language.$L.pkg" --version "$VERSION" "$WORK/pkg/language-$L.pkg"
done
cp installer/*.html installer/background.png "$WORK/res/"
sed -i '' "s/@VERSION@/$VERSION/g" "$WORK/res/"*.html
sed "s/@VERSION@/$VERSION/g" installer/distribution.xml > "$WORK/distribution.xml"
OUT="dist/Finalcat-Router-$VERSION.pkg"
rm -f "$OUT"
productbuild --distribution "$WORK/distribution.xml" --package-path "$WORK/pkg" --resources "$WORK/res" \
    ${SIGN_PKG:+--sign "$SIGN_PKG"} "$OUT"
echo "Done: $OUT"
