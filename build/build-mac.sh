#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
previews=""
lint_only=false
if [[ $# == 1 && $1 == --lint-only ]]; then
    lint_only=true
elif [[ $# == 2 && $1 == --render-previews && -n $2 ]]; then
    previews=$2
elif [[ $# != 0 ]]; then
    echo "Usage: $0 [--lint-only | --render-previews <directory>]" >&2
    exit 2
fi

# Both checks skip dotfiles and their subtrees. Keep the extensions in sync with Get-LintSourceFiles.
native_sources=(-name '*.[hH]' -o -name '*.[cC][pP][pP]' -o -name '*.[mM][mM]')
# The C locale keeps identifier boundaries ASCII. Git Bash needs binary input to preserve CRLF.
LC_ALL=C find src tests -name '.*' -prune -o -type f \
    \( "${native_sources[@]}" -o -name '*.[pP][sS]1' -o -name '*.[sS][hH]' \) -exec awk -v BINMODE=3 '
    function fail(reason) {
        print FILENAME ":" FNR ": " reason
        failed = 1
    }
    /\r/ { fail("expected LF line endings") }
    /[ \t]+$/ { fail("trailing whitespace") }
    FILENAME ~ /^src\// && /(^|[^[:alnum:]_])(TODO|FIXME|HACK|XXX)([^[:alnum:]_]|$)/ {
        fail("unfinished marker")
    }
    END { if (failed) exit 1 }
' {} + >&2
echo 'Source hygiene lint passed'

# Keep these source checks in sync with Assert-SourceArchitecture in build-cpp.ps1.
LC_ALL=C find src -name '.*' -prune -o -type f \( "${native_sources[@]}" \) -exec awk '
    BEGIN { rank["core"]=0; rank["platform"]=1; rank["providers"]=2; rank["ui"]=3; rank["app"]=rank["mac"]=4 }
    function fail(message) {
        print FILENAME ":" FNR ": " message
        failed = 1
    }
    # BSD awk requires escaped slash delimiters even inside bracket expressions.
    function header_path(path, parts, count, i, header) {
        gsub(/\\/, "/", path)
        count = split(tolower(path), parts, "/")
        for (i = 1; i <= count; ++i) {
            if (parts[i] == "..") sub(/[^\/]+\/$/, "", header)
            else if (parts[i] != "" && parts[i] != ".") header = header parts[i] "/"
        }
        sub(/\/$/, "", header)
        sub(/^src\//, "", header)
        return header
    }
    FNR == 1 {
        split(FILENAME, path, "/")
        layer = path[2]
        sub(/^\357\273\277/, "")
    }
    {
        sub(/\/\/.*/, "")
        if (sub(/^[[:space:]]*#[[:space:]]*(include|import)[[:space:]]*["<]/, "") && sub(/[">].*$/, "")) {
            header = header_path($0)
            split(header, path, "/")
            target = path[1]
            if (layer in rank && target in rank && header ~ /\// &&
                (rank[target] > rank[layer] || (rank[target] == 4 && target != layer)))
                fail("forbidden layer dependency (" layer " -> " target "): " $0)
            if (layer == "core" && header ~ /(^|\/)(windowsx?|winhttp|d2d1[^\/]*|dwrite[^\/]*|d3d11|dxgi[^\/]*|dcomp|dwmapi|wincodec|wrl\/[^\/]+|shellapi|bcrypt|objbase)\.h$/)
                fail("forbidden Win32/DirectX header in core: " $0)
            if (layer in rank && rank[layer] < 4 && header ~ /^(appkit|cocoa|foundation|coregraphics|coretext|imageio|security|servicemanagement|quartzcore|coreservices)(\.framework)?(\/|$)/)
                fail("forbidden macOS framework header in shared code: " $0)
        } else if ($0 ~ /(^|[^[:alnum:]_])virtual([^[:alnum:]_]|$)/) {
            fail("forbidden virtual declaration")
        }
    }
    END { if (failed) exit 1 }
' {} + >&2
echo 'Source architecture lint passed'
if $lint_only; then exit 0; fi

export MACOSX_DEPLOYMENT_TARGET=13.0
obj=obj/mac
app=dist/QuotaGadget.app
exe="$app/Contents/MacOS/QuotaGadget"
assets="$app/Contents/Resources"
flags=(-std=c++20 -mmacosx-version-min=13.0 -O2 -Wall -Wextra -Werror -fobjc-arc -Isrc)
frameworks=(-framework AppKit -framework CoreGraphics -framework CoreText -framework Foundation
            -framework ImageIO -framework Security -framework ServiceManagement)
shared=(src/core/*.cpp src/providers/*.cpp src/platform/FileSystem.cpp
        src/ui/{GadgetLayout,SettingsLayout,AppModel,Layout,Workers}.cpp
        src/mac/{PlatformMac,ProcessMac,HttpMac,AppInstallMac,RendererMac,ViewsMac,OverlaysMac,MainMac}.mm)
tests=(tests/{Tests,AppModelTests,ReorderTests,ProviderTests,LayoutTests,RadialLayoutTests,CoreTests,OverlayTests,AppUpdaterTests}.cpp
       tests/mac/*.mm)

# The shared sources are compiled into a single, flat object directory per slice.
# Compare case-insensitively for the default macOS filesystem.
duplicates=$(printf '%s\n' "${shared[@]##*/}" | LC_ALL=C awk '{ sub(/\.[^.]+$/, ""); print tolower($0) }' | LC_ALL=C sort | uniq -d)
if [[ -n "$duplicates" ]]; then
    printf 'C++ source basenames must be unique in the shared object directory:\n%s\n' "$duplicates" >&2
    exit 1
fi
mkdir -p "$obj" "$assets" "$app/Contents/MacOS"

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
                for face in card radial radial-hover compact menubar settings menu reset-menu reset-confirm; do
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
