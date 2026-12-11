#!/usr/bin/env bash
# Builds the release from a git tag, on this Mac (no CI):
#   macOS  universal (arm64 + x86_64) CLAP, VST3, AU and the standalone app, signed ad hoc
#   Windows x86_64 CLAP and VST3, cross-compiled with llvm-mingw in Docker and smoke-tested under
#          Wine (needs Docker running; --no-windows skips it)
#   web    the browser demo (needs Emscripten: source ~/emsdk/emsdk_env.sh first), with --web
# wr-render plays a few presets from the universal build as a smoke test. Archives and
# SHA256SUMS.txt land in dist/<tag>/; --upload attaches them to the GitHub release for the tag.
#
# Usage: scripts/build-release.sh v0.1.0 [--web] [--no-windows] [--upload]
set -euo pipefail
cd "$(dirname "$0")/.."
root=$(pwd)
tag=${1:?usage: scripts/build-release.sh <tag> [--web] [--no-windows] [--upload]}
shift
upload=0; web=0; windows=1
while [ $# -gt 0 ]; do
  case "$1" in
    --upload) upload=1 ;;
    --web) web=1 ;;
    --no-windows) windows=0 ;;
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
smoke=("NES Square Lead" "Juno Strings" "Genesis Slap Bass" "NES Chord Arp" "NES Kick")
for p in "${smoke[@]}"; do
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

if [ $windows -eq 1 ]; then
  echo "== Windows x86_64"
  # cross-compiled with llvm-mingw in Docker (the C++ runtime linked in statically: the plugins need
  # only Windows' own DLLs); no standalone app, since clap-wrapper's Windows host needs MSVC
  docker run --rm -v "$work:/work" -w /work mstorsjo/llvm-mingw:latest bash -c \
    "cmake -S src -B windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=/work/src/cmake/mingw-x86_64.cmake > /dev/null \
     && ninja -C windows > /dev/null \
     && x86_64-w64-mingw32-strip 'windows/plugins/CLAP/Wavelength Retro.clap' 'windows/plugins/VST3/Wavelength Retro.vst3' \
     && mkdir -p windows/licenses && m=/opt/llvm-mingw/x86_64-w64-mingw32/share/mingw32 \
     && cp \$m/COPYING.MinGW-w64-runtime.txt windows/licenses/mingw-w64-runtime.txt \
     && cp \$m/COPYING.winpthreads.txt windows/licenses/winpthreads.txt \
     && cp /opt/llvm-mingw/LICENSE.TXT windows/licenses/llvm.txt"
  win="$work/windows"
  for f in "$win/plugins/CLAP/Wavelength Retro.clap" "$win/plugins/VST3/Wavelength Retro.vst3"; do
    [ -s "$f" ] || { echo "missing $f"; exit 1; }
  done

  # smoke under Wine: the factory presets through wr-render.exe, then Wavelength for Windows loads
  # the CLAP and the VST3 themselves and plays a chord through each (the editor, a WebView2, can't
  # run under Wine: it needs a real Windows machine)
  docker image inspect wavelength-wine > /dev/null 2>&1 ||
    docker build -q --platform linux/amd64 -t wavelength-wine -f "$root/../wavelength/scripts/docker/wine.Dockerfile" "$root/../wavelength/scripts/docker" > /dev/null
  ws="$work/winsmoke"; mkdir -p "$ws/clap" "$ws/vst3/Wavelength Retro.vst3/Contents/x86_64-win"
  cp "$win/plugins/CLAP/Wavelength Retro.clap" "$ws/clap/"
  cp "$win/plugins/VST3/Wavelength Retro.vst3" "$ws/vst3/Wavelength Retro.vst3/Contents/x86_64-win/"
  cp "$win/wr-render.exe" "$ws/"
  gh release download --repo austinginder/wavelength --pattern wavelength-windows-x86_64.zip -D "$ws" > /dev/null
  (cd "$ws" && unzip -q -j wavelength-windows-x86_64.zip '*/wavelength.exe')
  python3 - "$ws" "Wavelength Retro" "${smoke[0]}" <<'PY'
import json, sys
ws, name, preset = sys.argv[1:]
notes = [{"beat": b, "dur": 0.9, "key": k, "vel": 0.8} for b, k in enumerate(["C3", "E3", "G3", "C4"])]
for fmt in ("clap", "vst3"):
    track = {"name": fmt, "plugin": f"{fmt}:{name}", "notes": notes}
    if fmt == "clap":
        track["preset"] = preset  # VST3 hosts see no factory programs (clap-wrapper), so default sound
    json.dump({"sampleRate": 48000, "tempo": 120, "tail": 2, "tracks": [track]}, open(f"{ws}/{fmt}.json", "w"))
PY
  presets=$(printf '"%s" ' "${smoke[@]}")
  docker run --rm --platform linux/amd64 -v "$ws:/work" -w /work -e WINEDEBUG=-all \
    -e 'WAVELENGTH_CLAP_PATH=Z:\work\clap' -e 'WAVELENGTH_VST3_PATH=Z:\work\vst3' wavelength-wine bash -c \
    "set -e; for p in $presets; do wine64 wr-render.exe --preset \"\$p\" --out 'C:\\smoke' > render.log 2>&1 || { cat render.log; exit 1; }; done
     for f in clap vst3; do wine64 wavelength.exe render \$f.json --out \"C:\\\\out-\$f\" --json > \$f.out 2> \$f.err || { cat \$f.out \$f.err; exit 1; }; done" ||
    { echo "Windows smoke test failed"; exit 1; }
  for f in clap vst3; do
    python3 -c "import json, sys; d = json.load(open(sys.argv[1])); l = d['tracks'][0]['lufs']; print(f'  {sys.argv[2]}: {l} LUFS'); sys.exit(0 if d.get('ok') and l > -40 else 1)" "$ws/$f.out" "$f" ||
      { echo "Windows $f smoke test failed"; exit 1; }
  done
  echo "  smoke ok"

  name="wavelength-retro-windows"
  pkg="$work/pkg-windows/Wavelength Retro"
  mkdir -p "$pkg/Wavelength Retro.vst3/Contents/x86_64-win"
  cp "$win/plugins/CLAP/Wavelength Retro.clap" "$pkg/"
  cp "$win/plugins/VST3/Wavelength Retro.vst3" "$pkg/Wavelength Retro.vst3/Contents/x86_64-win/"
  cp "$work/src/license" "$pkg/license.txt"
  cp "$work/src/third_party.md" "$work/src/changelog.md" "$pkg/"
  mkdir -p "$pkg/licenses"
  cp "$lic/clap.txt" "$lic/clap-wrapper.txt" "$lic/vst3sdk.txt" "$lic/choc.txt" "$win/licenses/"*.txt "$pkg/licenses/"
  # choc embeds Microsoft's WebView2Loader.dll in the editor; its licence travels with it
  awk '/^Microsoft WebView2Loader.dll redistributable/{on=1} on && /^\)"\)/{exit} on' \
    "$work/macos/_deps/choc-src/choc/gui/choc_WebView.h" > "$pkg/licenses/WebView2Loader.txt"
  [ -s "$pkg/licenses/WebView2Loader.txt" ] || { echo "no WebView2Loader licence found in choc"; exit 1; }
  cat > "$pkg/Install.txt" <<TXT
Wavelength Retro $version for Windows (64-bit, Windows 10 or later)

1. Copy the plugins to the shared plug-in folders:
     Wavelength Retro.clap   ->  C:\\Program Files\\Common Files\\CLAP
     Wavelength Retro.vst3   ->  C:\\Program Files\\Common Files\\VST3
   (the .vst3 is a folder: copy the whole folder)

2. Rescan plugins in your DAW.

The editor runs in Microsoft Edge WebView2, which comes with Windows 11 and current Windows 10.
If the editor stays blank, install the WebView2 Runtime from
https://developer.microsoft.com/microsoft-edge/webview2/

Windows builds are new: the sound is tested, the editor not yet on real hardware. If anything
misbehaves, please open an issue: https://github.com/austinginder/wavelength-retro/issues

https://wavelength.run/retro/
TXT
  sed -i '' 's/$/\r/' "$pkg/Install.txt"
  rm -f "$dist/$name.zip"
  (cd "$work/pkg-windows" && zip -qr "$dist/$name.zip" "Wavelength Retro")
  echo "packaged $name.zip"
fi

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
