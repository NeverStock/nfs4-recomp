#!/bin/bash
# Run on Apple Silicon: bash macos/build.sh
set -euo pipefail
cd "$(dirname "$0")/.."
root="$PWD"
if [[ "$(uname -sm)" != "Darwin arm64" ]]; then
    echo "Build with an arm64 shell on an Apple Silicon Mac." >&2
    exit 1
fi
export MACOSX_DEPLOYMENT_TARGET=14.0
runtime=external/RecompOne/RecompOne.Recompiler
out="$root/build/osx-arm64"
app="$out/Need for Speed 4꞉ High Stakes.app"
mkdir -p "$out"
stage=$(mktemp -d "$out/.stage.XXXXXX")
trap 'rm -rf "$stage"' EXIT
bundle="$stage/Need for Speed 4꞉ High Stakes.app"
bin="$bundle/Contents/MacOS"
res="$bundle/Contents/Resources"
mkdir -p "$bin" "$res"
if [[ $# -eq 1 && "${1:-}" == --use-published ]]; then
    # The cross-build kit contains the self-contained arm64 publication.
    cp -R "$root/published/." "$bin/"
    chmod +x "$bin/nfs4"
    lipo -verify_arch arm64 "$bin/nfs4"
    xcrun clang++ -std=c++17 -arch arm64 -fobjc-arc -framework Metal -framework Foundation \
        macos/check_display.mm -o "$stage/check-display"
    "$stage/check-display" macos/Nfs4.metal
elif [[ $# -eq 0 || ( $# -eq 1 && "${1:-}" == --use-generated ) ]]; then
    python3 -I macos/prepare_runtime.py
    if [[ $# -eq 1 ]]; then
        test -f generated/DesktopSimulation.cs || { echo "Missing patched generated sources" >&2; exit 1; }
    else
        shopt -s nullglob nocaseglob
        cue=("$root"/disc/*.cue)
        [[ ${#cue[@]} == 1 ]] || { echo "Place one US SLUS-00826 CUE and its BIN in disc/." >&2; exit 1; }
        dotnet run --project tools/disc-checks -c Release -- "${cue[0]}"
        dotnet build "$runtime/RecompOne.Recompiler.csproj" -c Release
        ( cd config && dotnet "$root/$runtime/bin/Release/net10.0/recompone.dll" nfs4.json -disc "${cue[0]}" )
        python3 -I tools/apply_patches.py
    fi
    python3 -I macos/check_lan_bundle.py
    python3 -I tools/check_surface_equivalence.py --adapters-only
    dotnet publish nfs4.csproj -c Release -r osx-arm64 --self-contained true \
        -p:Nfs4Metal=true -p:PublishSingleFile=true -p:EnableSingleFileAnalyzer=false -p:DebugType=none -o "$bin"
    python3 -I tools/check_surface_equivalence.py "$root/bin/Release/net10.0/osx-arm64/nfs4.dll" --cxx clang++
else
    echo "Usage: bash macos/build.sh [--use-generated | --use-published]" >&2
    exit 2
fi

flags=(-std=c++17 -arch arm64 -O2 -dynamiclib -fvisibility=hidden)
# Match the separate multiply and add in the managed graphics rules on arm64.
xcrun clang++ "${flags[@]}" -ffp-contract=off -fno-exceptions -fno-rtti -DNFS4_DESKTOP_MESH -Ivita \
    pc/race_renderer.cpp vita/scene_geometry.cpp vita/scene_meshes.cpp vita/lan.cpp \
    -Wl,-install_name,@rpath/libnfs4-renderer.dylib -o "$bin/libnfs4-renderer.dylib"
python3 -I macos/check_lan_bundle.py --exports "$bin/libnfs4-renderer.dylib"
xcrun clang++ "${flags[@]}" -fobjc-arc macos/MetalRenderer.mm \
    -framework AppKit -framework QuartzCore -framework Metal -framework MetalFX \
    -Wl,-install_name,@rpath/libnfs4-metal.dylib -o "$bin/libnfs4-metal.dylib"
cp macos/Nfs4.metal "$res/"
for folder in mods packs; do
    if [[ -d "$bin/$folder" ]]; then mv "$bin/$folder" "$res/"; fi
done
for lib in "$bin"/*.dylib; do
    lipo -verify_arch arm64 "$lib"
    codesign --force --sign - --timestamp=none "$lib"
done
cp macos/Info.plist "$bundle/Contents/"
version=$(tr -d '\r\n' < VERSION)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid VERSION" >&2; exit 1; }
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $version" "$bundle/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleVersion $version" "$bundle/Contents/Info.plist"
cp VERSION "$res/"
cp macos/Nfs4.icns "$res/"
cp -R assets/branding "$res/Artwork"
cp LICENSE "$res/LICENSE"
cp external/RecompOne/LICENSE "$res/RecompOne-LICENSE"
codesign --force --sign - --timestamp=none "$bundle"
codesign --verify --strict --deep "$bundle"
# Only replace a successful build. Disc data and saves never live in the bundle.
if [[ -e "$app" ]]; then mv "$app" "$stage/previous.app"; fi
if ! mv "$bundle" "$app"; then
    if [[ -d "$stage/previous.app" ]]; then mv "$stage/previous.app" "$app"; fi
    exit 1
fi
echo "Built $app"
