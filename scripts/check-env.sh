#!/usr/bin/env bash
# Verify that every tool needed to build, run and debug VADOS is installed.
set -u
missing=0
check() {
    local tool="$1" pkg="$2"
    if command -v "$tool" >/dev/null 2>&1; then
        printf '  [ OK ] %-20s %s\n' "$tool" "$(command -v "$tool")"
    else
        printf '  [FAIL] %-20s missing (apt package: %s)\n' "$tool" "$pkg"
        missing=1
    fi
}
echo "VADOS build environment check"
check gcc build-essential
check ld binutils
check make make
check nasm nasm
check python3 python3
check xorriso xorriso
check mformat mtools
check mcopy mtools
check mkfs.fat dosfstools
check qemu-system-x86_64 qemu-system-x86
check gdb gdb
check git git
check tar tar
if [ -f /usr/share/ovmf/OVMF.fd ] || [ -f /usr/share/OVMF/OVMF_CODE.fd ] || [ -f /usr/share/OVMF/OVMF_CODE_4M.fd ]; then
    echo "  [ OK ] OVMF firmware        (UEFI boot available)"
else
    echo "  [WARN] OVMF firmware        missing (apt package: ovmf) - only needed for 'make run-uefi'"
fi
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    echo "  [ OK ] /dev/kvm             hardware acceleration available"
else
    echo "  [INFO] /dev/kvm             not accessible - QEMU will use TCG (slower)"
fi
if [ $missing -ne 0 ]; then
    echo
    echo "Install the missing packages, e.g.:"
    echo "  sudo apt install build-essential nasm python3 xorriso mtools dosfstools qemu-system-x86 gdb git ovmf"
    exit 1
fi
echo "Environment ready."
