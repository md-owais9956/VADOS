#!/usr/bin/env bash
# Boot the unattended self-test image and report the result.
# QEMU's isa-debug-exit turns the kernel's exit value v into status (v<<1)|1:
#   0x10 -> 33 = all checks passed, 0x11 -> 35 = failures, 7 = kernel panic.
set -u
iso="${1:-build/vados-selftest.iso}"
log="build/selftest.serial.log"
timeout_s="${SELFTEST_TIMEOUT:-240}"
fw=()
if [ "${SELFTEST_FIRMWARE:-bios}" = uefi ]; then
  for f in /usr/share/ovmf/OVMF.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd; do
    if [ -f "$f" ]; then fw=(-bios "$f"); break; fi
  done
  [ ${#fw[@]} -eq 0 ] && { echo "SELFTEST: no OVMF firmware found (install ovmf)"; exit 3; }
fi
accel=()
[ -r /dev/kvm ] && [ -w /dev/kvm ] && accel=(-enable-kvm)
timeout "$timeout_s" qemu-system-x86_64 -machine pc -m 512M -cpu max "${accel[@]}" "${fw[@]}" \
  -cdrom "$iso" -boot d \
  -drive file=build/disk.img,format=raw,if=ide,index=0 \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -display none -serial file:"$log" -no-reboot
status=$?
grep -E "\[(PASS|FAIL|SKIP)\]|SELFTEST SUMMARY|PANIC|IMPERIAL ALERT" "$log" | sed 's/\x1b\[[0-9;]*m//g'
case $status in
  33) echo "SELFTEST: PASSED"; exit 0 ;;
  35) echo "SELFTEST: FAILURES (see $log)"; exit 1 ;;
  124) echo "SELFTEST: TIMED OUT after ${timeout_s}s (see $log)"; exit 2 ;;
  *) echo "SELFTEST: QEMU exited with status $status (see $log)"; exit 3 ;;
esac
