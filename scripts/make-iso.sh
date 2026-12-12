#!/usr/bin/env bash
# Build a hybrid BIOS/UEFI ISO.
# usage: scripts/make-iso.sh KERNEL INITRD LIMINE_CONF OUT.iso [DEFAULT_ENTRY]
# With DEFAULT_ENTRY the boot menu timeout is set to 0 and that entry (1-based)
# boots immediately - used for unattended test images.
set -euo pipefail
kernel="$1"; initrd="$2"; conf="$3"; out="$4"; entry="${5:-}"
LIMINE=boot/limine
root="$(dirname "$out")/iso_root_$(basename "$out" .iso)"
rm -rf "$root"
mkdir -p "$root/boot/limine" "$root/EFI/BOOT"
cp "$kernel" "$initrd" "$root/boot/"
if [ -n "$entry" ]; then
  sed -e "s/^timeout:.*/timeout: 0\ndefault_entry: $entry/" "$conf" > "$root/boot/limine/limine.conf"
else
  cp "$conf" "$root/boot/limine/limine.conf"
fi
cp $LIMINE/limine-bios.sys $LIMINE/limine-bios-cd.bin $LIMINE/limine-uefi-cd.bin "$root/boot/limine/"
cp $LIMINE/BOOTX64.EFI "$root/EFI/BOOT/"
xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
  -no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
  -apm-block-size 2048 --efi-boot boot/limine/limine-uefi-cd.bin \
  -efi-boot-part --efi-boot-image --protective-msdos-label \
  "$root" -o "$out" 2>/dev/null
$LIMINE/limine bios-install "$out" 2>/dev/null
rm -rf "$root"
echo "  ISO     $out${entry:+ (entry $entry, no menu)}"
