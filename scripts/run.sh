#!/usr/bin/env bash
# Launch VADOS in QEMU.
#   --serial    serial console on this terminal (graphics window as well)
#   --headless  no window; serial console on this terminal
#   --uefi      boot through OVMF instead of the legacy BIOS
#   --no-net    detach the network card
# Extra arguments after `--` are passed to QEMU.
set -euo pipefail
cd "$(dirname "$0")/.."
ISO=build/vados.iso
DISK=build/disk.img
mode=window
uefi=0
net=1
extra=()
while [ $# -gt 0 ]; do
    case "$1" in
        --serial) mode=serial ;;
        --headless) mode=headless ;;
        --uefi) uefi=1 ;;
        --no-net) net=0 ;;
        --) shift; extra=("$@"); break ;;
        *) echo "unknown option $1"; exit 1 ;;
    esac
    shift
done

args=(-machine pc -m 512M -cpu max
      -cdrom "$ISO" -boot d
      -drive "file=$DISK,format=raw,if=ide,index=0"
      -device isa-debug-exit,iobase=0xf4,iosize=0x04
      -audiodev none,id=snd0 -machine pcspk-audiodev=snd0
      -rtc base=localtime)
if [ "$net" = 1 ]; then
    args+=(-netdev user,id=net0 -device rtl8139,netdev=net0)
fi
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    args+=(-enable-kvm)
fi
if [ "$uefi" = 1 ]; then
    for fw in /usr/share/ovmf/OVMF.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd; do
        if [ -f "$fw" ]; then args+=(-bios "$fw"); break; fi
    done
fi
case "$mode" in
    window)   args+=(-serial file:build/serial.log) ;;
    serial)   args+=(-serial stdio) ;;
    headless) args+=(-display none -serial stdio) ;;
esac
exec qemu-system-x86_64 "${args[@]}" "${extra[@]}"
