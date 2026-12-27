#!/usr/bin/env bash
# Builds installer/Output/Dusktune-Setup-<version>.exe with Inno Setup (https://jrsoftware.org/isinfo.php).
# After building the app, in the project root, from the MSYS2 UCRT64 shell: scripts/build_installer.sh [version]
set -euo pipefail

VERSION="${1:-$(sed -n 's|^project(dusktune VERSION \([0-9.]*\).*|\1|p' CMakeLists.txt)}"
EXE="build/dusktune.exe"
DIST="build/installer-dist"
ISCC="${ISCC:-/c/Program Files (x86)/Inno Setup 6/ISCC.exe}"

if [ ! -x "$ISCC" ]; then
    echo "error: Inno Setup compiler not found at $ISCC (install Inno Setup 6, or set ISCC=...)" >&2
    exit 1
fi

# DLLs from an older build must not get into the installer.
rm -rf "$DIST"
scripts/deploy_windows.sh "$EXE" "$DIST"

echo "== Inno Setup"
# Without this, MSYS2 rewrites "/Q" and "/D..." into paths.
MSYS2_ARG_CONV_EXCL='*' "$ISCC" /Q "/DAppVersion=$VERSION" "/DSourceDir=$(cygpath -w "$(realpath "$DIST")")" installer/dusktune.iss

echo "== done: installer/Output/Dusktune-Setup-$VERSION.exe"
