#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
previews=""
if [[ $# == 2 && $1 == --render-previews && -n $2 ]]; then
    previews=$2
elif [[ $# != 0 ]]; then
    echo "Usage: $0 [--render-previews <directory>]" >&2
    exit 2
fi

export MACOSX_DEPLOYMENT_TARGET=13.0
obj=obj/mac
app=dist/QuotaGadget.app
exe="$app/Contents/MacOS/QuotaGadget"
assets="$app/Contents/Resources"
mkdir -p "$obj" "$assets" "$app/Contents/MacOS"
flags=(-std=c++20 -mmacosx-version-min=13.0 -O2 -Wall -Wextra -Werror -fobjc-arc -Isrc)
frameworks=(-framework AppKit -framework CoreGraphics -framework CoreText -framework Foundation
            -framework ImageIO -framework Security -framework ServiceManagement)
shared=(src/core/*.cpp src/providers/*.cpp src/platform/FileSystem.cpp
        src/ui/{Theme,LayoutBuilder,GadgetLayout,SettingsLayout,AppModel,OverlayLayout,WorkerTask}.cpp
        src/mac/{PlatformMac,ProcessMac,HttpMac,AppInstallMac,ProvidersMac,RendererMac,ViewsMac,OverlaysMac,MainMac,TasksMac}.mm)
tests=(tests/{Tests,AppModelTests,ReorderTests,ProviderParserTests,LayoutTests,RadialLayoutTests,CoreTests,OverlayTests,AppUpdaterTests}.cpp
       src/mac/{TestsMac,PlatformTests,ProviderTestsMac,PreviewMac}.mm)

# Build both slices once. The tests link the same native slice as the shipped app.
host=$(uname -m)
for arch in arm64 x86_64; do
    out="$obj/$arch"
    mkdir -p "$out"
    objects=()
    for source in "${shared[@]}"; do
        object="$out/$(basename "${source%.*}").o"
        xcrun clang++ "${flags[@]}" -arch "$arch" -c "$source" -o "$object"
        objects+=("$object")
    done
    if [[ $arch == "$host" ]]; then
        xcrun clang++ "${flags[@]}" -arch "$arch" "${tests[@]}" "${objects[@]}" "${frameworks[@]}" -o "$obj/QuotaGadgetTests"
        "$obj/QuotaGadgetTests"
        if [[ -n "$previews" ]]; then
            mkdir -p "$previews"
            "$obj/QuotaGadgetTests" --render-previews "$previews"
            for theme in dark light; do
                for face in card radial radial-hover compact settings menu reset-menu reset-confirm tooltip-normal tooltip-compact; do
                    test -s "$previews/$theme-$face.png"
                done
            done
        fi
    fi
    xcrun clang++ "${flags[@]}" -arch "$arch" src/mac/main.mm "${objects[@]}" "${frameworks[@]}" -o "$out/QuotaGadget"
done
lipo -create "$obj/arm64/QuotaGadget" "$obj/x86_64/QuotaGadget" -output "$exe"
lipo "$exe" -verify_arch arm64 x86_64
echo "Architectures: $(lipo -archs "$exe")"
cp resources/Assets/*.png "$assets/"
cp resources/mac/Info.plist "$app/Contents/"
iconset="$obj/AppIcon.iconset"
mkdir -p "$iconset"
master="$iconset/icon_512x512@2x.png"
xcrun swift build/AppIcon.swift "$master"
for size in 16 32 128 256 512; do
    sips -z "$size" "$size" "$master" --out "$iconset/icon_${size}x${size}.png" >/dev/null
    if [[ $size != 512 ]]; then
        sips -z "$((size * 2))" "$((size * 2))" "$master" --out "$iconset/icon_${size}x${size}@2x.png" >/dev/null
    fi
done
iconutil -c icns "$iconset" -o "$assets/AppIcon.icns"
codesign --force --deep -s - "$app"
codesign --verify --deep --strict --verbose=2 "$app"
echo "Signed Universal executable: $(stat -f %z "$exe") bytes"
rm -rf "$obj/dmg" && mkdir -p "$obj/dmg"
ditto "$app" "$obj/dmg/QuotaGadget.app"
ln -s /Applications "$obj/dmg/Applications"
rm -f dist/QuotaGadget.dmg && hdiutil create -volname "QuotaGadget" -srcfolder "$obj/dmg" -ov -format UDZO dist/QuotaGadget.dmg >/dev/null
hdiutil imageinfo dist/QuotaGadget.dmg >/dev/null
echo "DMG package: $(stat -f %z dist/QuotaGadget.dmg) bytes"
