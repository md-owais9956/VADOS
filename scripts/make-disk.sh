#!/usr/bin/env bash
# Create the 64 MiB FAT32 data disk that VADOS mounts at /disk.
set -euo pipefail
out="${1:-build/disk.img}"
mkdir -p "$(dirname "$out")"
dd if=/dev/zero of="$out" bs=1M count=64 status=none
mkfs.fat -F 32 -n VADOSDATA "$out" >/dev/null
tmp="$(mktemp -d)"
cat > "$tmp/README.TXT" <<'TXT'
IMPERIAL ARCHIVES - PERSISTENT STORAGE

This FAT32 volume is the persistent data disk of VADOS.
Files written under /disk inside VADOS are stored here and survive reboots.
TXT
printf 'Death Star construction schedule: on time.\n' > "$tmp/ORDERS.TXT"
mcopy -i "$out" "$tmp/README.TXT" "$tmp/ORDERS.TXT" ::/
mmd -i "$out" ::/LOGS
rm -rf "$tmp"
echo "  DISK    $out (FAT32, 64 MiB)"
