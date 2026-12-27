#!/usr/bin/env bash
# Builds a Dusktune folder that runs without MSYS2 or Qt. After building, from the MSYS2 UCRT64 shell:
# scripts/deploy_windows.sh [path/to/dusktune.exe] [dist-folder], by default build/dusktune.exe and dist
# UCRT=/path/to/msys64/ucrt64 runs it from another shell that has ldd, such as Git Bash.
set -euo pipefail

EXE="${1:-build/dusktune.exe}"
DIST="${2:-dist}"
UCRT="${UCRT:-/ucrt64}"
UCRT_BIN="$UCRT/bin"
QT_PLUGINS="$UCRT/share/qt6/plugins"

if [ ! -f "$EXE" ]; then
    echo "error: $EXE not found -- build first, or pass the .exe path" >&2
    exit 1
fi

mkdir -p "$DIST"
cp "$EXE" "$DIST/"
EXE_NAME="$(basename "$EXE")"

echo "== windeployqt6"
windeployqt6 --release "$DIST/$EXE_NAME"

# Video wallpapers need this plugin. windeployqt6 copies no plugin's own DLLs; the loop below does.
echo "== QtMultimedia FFmpeg backend"
mkdir -p "$DIST/multimedia"
cp "$QT_PLUGINS/multimedia/ffmpegmediaplugin.dll" "$DIST/multimedia/"

# ldd finds Windows' older onnxruntime.dll in System32 first, so the loop below would never copy ours.
echo "== ONNX Runtime"
cp "$UCRT_BIN/onnxruntime.dll" "$DIST/"

# windeployqt6 only copies the plugin for Windows' own TLS. Qt loads this one and OpenSSL by name,
# so ldd on the .exe doesn't show them.
echo "== Sync: OpenSSL, QR codes"
mkdir -p "$DIST/tls"
cp "$QT_PLUGINS/tls/qopensslbackend.dll" "$DIST/tls/"
cp "$UCRT_BIN/libssl-3-x64.dll" "$UCRT_BIN/libcrypto-3-x64.dll" "$DIST/"
cp "$UCRT_BIN/libZXing.dll" "$UCRT_BIN/libzint.dll" "$DIST/"
# The camera scanner needs nothing more: the FFmpeg backend opens cameras through Windows.

# Read from beside the .exe by Download from link.
echo "== Artist names"
mkdir -p "$DIST/data"
cp "$(dirname "$0")/../resources/data/artists.names" "$DIST/data/"

# windeployqt6 doesn't always write it.
echo "== qt.conf"
printf '[Paths]\nPlugins = .\n' > "$DIST/qt.conf"

# From inside $DIST, ldd finds what is already copied, so only DLLs still missing resolve to /ucrt64/bin.
# Copied DLLs can have dependencies of their own, so it repeats until none are left.
cd "$DIST"

# If ldd can't read the .exe at all, "none missing" below would be a false all-clear.
if ! ldd "$EXE_NAME" 2>/dev/null | grep -q '=>'; then
    echo "error: ldd produced no dependency list for $EXE_NAME -- run this from the MSYS2 UCRT64 shell" >&2
    exit 1
fi

list_missing() {
    # ldd can fail on an odd file and grep finds nothing on the last pass;
    # neither may stop the script under pipefail.
    { find . \( -iname '*.dll' -o -iname '*.exe' \) -print0 \
        | xargs -0 -n1 ldd 2>/dev/null || true; } \
        | { grep -o "$UCRT_BIN/[^ ]*" || true; } \
        | sed 's|.*/||' \
        | sort -u
}

echo "== copying transitive DLL dependencies from $UCRT_BIN"
pass=0
while :; do
    missing="$(list_missing)"
    if [ -z "$missing" ]; then
        break
    fi

    pass=$((pass + 1))
    copied=0
    while read -r dll; do
        if [ ! -e "$dll" ]; then
            cp "$UCRT_BIN/$dll" .
            copied=$((copied + 1))
        fi
    done <<< "$missing"
    echo "   pass $pass: copied $copied DLL(s)"

    if [ "$copied" -eq 0 ]; then
        # Everything listed is already here, so more copying won't fix it.
        echo "error: these still resolve to $UCRT_BIN:" >&2
        echo "$missing" >&2
        exit 1
    fi
done

echo "== done: $(pwd) has no remaining $UCRT_BIN dependencies"
echo "   Test it on a machine without MSYS2 before shipping; Qt warnings are"
echo "   logged to %APPDATA%\\Dusktune\\warnings.log."
