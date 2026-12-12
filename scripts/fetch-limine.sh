#!/usr/bin/env bash
# Fetch the Limine bootloader binary release used by VADOS.
#
# git operations on WSL's drvfs (/mnt/<drive>) mounts can stall, so the clone
# happens in the native WSL filesystem cache and only the files VADOS needs are
# copied into boot/limine/.
set -euo pipefail

LIMINE_BRANCH="${LIMINE_BRANCH:-v9.x-binary}"
LIMINE_URL="${LIMINE_URL:-https://codeberg.org/Limine/Limine.git}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CACHE="${XDG_CACHE_HOME:-$HOME/.cache}/vados/limine-${LIMINE_BRANCH}"
DEST="$ROOT/boot/limine"

if [ -f "$DEST/limine-bios.sys" ] && [ -f "$DEST/limine.h" ] && [ -x "$DEST/limine" ]; then
    echo "[OK] Limine already present in boot/limine"
    exit 0
fi

if [ ! -d "$CACHE/.git" ]; then
    echo "[..] Cloning Limine ($LIMINE_BRANCH) into $CACHE"
    rm -rf "$CACHE"
    mkdir -p "$(dirname "$CACHE")"
    git clone -q --depth=1 --branch="$LIMINE_BRANCH" "$LIMINE_URL" "$CACHE"
fi

echo "[..] Building the limine host utility"
make -s -C "$CACHE" CC="${HOST_CC:-cc}" >/dev/null

mkdir -p "$DEST"
for f in limine-bios.sys limine-bios-cd.bin limine-uefi-cd.bin BOOTX64.EFI limine.h LICENSE limine; do
    cp "$CACHE/$f" "$DEST/$f"
done
chmod +x "$DEST/limine"
echo "[OK] Limine ($LIMINE_BRANCH) installed into boot/limine"
