#!/usr/bin/env bash
# Builds the release from a git tag, on this Mac (no CI):
#   macOS  universal (arm64 + x86_64) CLAP, VST3, AU and the standalone app, signed ad hoc
#   web    the browser demo (needs Emscripten: source ~/emsdk/emsdk_env.sh first), with --web
# wr-render plays a few presets from the universal build as a smoke test. Archives and
# SHA256SUMS.txt land in dist/<tag>/; --upload attaches them to the GitHub release for the tag.
#
# Usage: scripts/build-release.sh v0.1.0 [--web] [--upload]
set -euo pipefail
cd "$(dirname "$0")/.."
root=$(pwd)
tag=${1:?usage: scripts/build-release.sh <tag> [--web] [--upload]}
shift
upload=0; web=0
while [ $# -gt 0 ]; do
  case "$1" in
    --upload) upload=1 ;;
    --web) web=1 ;;
    *) echo "unknown option $1"; exit 1 ;;
  esac
  shift
done
git rev-parse -q --verify "refs/tags/$tag" > /dev/null || { echo "no tag $tag"; exit 1; }
version=${tag#v}
dist="$root/dist/$tag"
work="$root/dist/.work-$tag"
rm -rf "$work"; mkdir -p "$dist" "$work"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/src" && git archive "$tag" | tar x -C "$work/src"
grep -q "VERSION $version " "$work/src/CMakeLists.txt" || { echo "CMakeLists.txt is not at $version"; exit 1; }

echo "== macOS universal"
cmake -S "$work/src" -B "$work/macos" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" > /dev/null
ninja -C "$work/macos" > /dev/null
plugins="$work/macos/plugins"
for b in "Wavelength Retro.clap" "Wavelength Retro.vst3" "Wavelength Retro.component" "Wavelength Retro.app"; do
  bin=$(find "$plugins/$b/Contents/MacOS" -type f | head -1)
  archs=$(lipo -archs "$bin")
  [ "$archs" = "x86_64 arm64" ] || [ "$archs" = "arm64 x86_64" ] || { echo "$b is not universal: $archs"; exit 1; }
  [ "$(plutil -extract CFBundleShortVersionString raw "$plugins/$b/Contents/Info.plist")" = "$version" ] || { echo "$b is not version $version"; exit 1; }
  codesign --force --deep --sign - "$plugins/$b"
done
echo "  universal, $version, signed"

# smoke: a chip lead, a pad, an FM bass, a chip arp and a drum through the CLAP interface (wr-render fails on NaNs,
# clipping or silence)
mkdir -p "$work/smoke"
for p in "NES Square Lead" "Juno Strings" "Genesis Slap Bass" "NES Chord Arp" "NES Kick"; do
  "$work/macos/wr-render" --preset "$p" --out "$work/smoke" > "$work/smoke/log" || { cat "$work/smoke/log"; echo "smoke test failed"; exit 1; }
done
echo "  smoke ok"

# licences of everything linked into the binaries (MIT, ISC, Apache 2.0 ask for their texts)
lic="$work/licenses"; mkdir -p "$lic"
cp "$work/macos/_deps/clap-src/LICENSE" "$lic/clap.txt"
cp "$work/macos/_deps/clap_wrapper-src/LICENSE" "$lic/clap-wrapper.txt"
cp "$work/macos/_deps/vst3sdk-src/LICENSE.txt" "$lic/vst3sdk.txt"
cp "$work/macos/_deps/choc-src/LICENSE.md" "$lic/choc.txt"
cp "$work/macos/cpm/AudioUnitSDK/LICENSE.txt" "$lic/AudioUnitSDK.txt"
cp "$work/macos/cpm/rtaudio/LICENSE" "$lic/rtaudio.txt"
cp "$work/macos/cpm/rtmidi/LICENSE" "$lic/rtmidi.txt"

# wavelength-retro-macos.zip: no version in the name, so releases/latest/download links stay stable
name="wavelength-retro-macos"
pkg="$work/pkg/Wavelength Retro"
mkdir -p "$pkg"
cp -R "$plugins/"*.clap "$plugins/"*.vst3 "$plugins/"*.component "$plugins/"*.app "$pkg/"
cp "$work/src/license" "$pkg/license.txt"
cp "$work/src/third_party.md" "$work/src/changelog.md" "$pkg/"
cp -R "$lic" "$pkg/licenses"
cat > "$pkg/Install.txt" <<EOF
Wavelength Retro $version for macOS (Apple silicon and Intel, macOS 11 or later)

1. Copy the plugins to your plug-in folders:
     Wavelength Retro.clap       ->  ~/Library/Audio/Plug-Ins/CLAP
     Wavelength Retro.vst3       ->  ~/Library/Audio/Plug-Ins/VST3
     Wavelength Retro.component  ->  ~/Library/Audio/Plug-Ins/Components
   and Wavelength Retro.app anywhere you like (Applications).

2. These builds are not notarized by Apple yet, so macOS quarantines them after a download.
   Clear that once in Terminal:
     xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/*/Wavelength\ Retro.*
     xattr -dr com.apple.quarantine /Applications/Wavelength\ Retro.app

3. Rescan plugins in your DAW. Logic and GarageBand pick up the Audio Unit after a restart.

https://wavelength.run/retro/
EOF
rm -f "$dist/$name.zip"
(cd "$work/pkg" && ditto -c -k --sequesterRsrc --keepParent "Wavelength Retro" "$dist/$name.zip")
echo "packaged $name.zip"

if [ $web -eq 1 ]; then
  echo "== web"
  command -v emcmake > /dev/null || { echo "emcmake not found: source ~/emsdk/emsdk_env.sh"; exit 1; }
  emcmake cmake -S "$work/src" -B "$work/web" -G Ninja -DCMAKE_BUILD_TYPE=Release > /dev/null
  ninja -C "$work/web" > /dev/null
  rm -f "$dist/wavelength-retro-web.zip"
  (cd "$work/web" && cp -R demo wavelength-retro-web && zip -qr "$dist/wavelength-retro-web.zip" wavelength-retro-web)
  echo "packaged wavelength-retro-web.zip"
fi

(cd "$dist" && shasum -a 256 *.zip > SHA256SUMS.txt)
cat "$dist/SHA256SUMS.txt"

if [ $upload -eq 1 ]; then
  gh release upload "$tag" "$dist/"*.zip "$dist/SHA256SUMS.txt" --clobber
  echo "uploaded to $tag"
fi
