#!/usr/bin/env bash
# Boot VADOS headless for N seconds, capture serial log and a screenshot.
# usage: tools/qemu_shot.sh SECONDS OUT_PREFIX [extra qemu args...]
set -u
secs="$1"; out="$2"; shift 2
sock="/tmp/vados-mon-$$.sock"
accel=()
[ -r /dev/kvm ] && [ -w /dev/kvm ] && accel=(-enable-kvm)
qemu-system-x86_64 -machine pc -m 512M -cpu max "${accel[@]}" \
  -cdrom "${VADOS_ISO:-build/vados.iso}" -boot d \
  -drive file=build/disk.img,format=raw,if=ide,index=0 \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -display none -serial file:"$out.serial.log" \
  -monitor unix:"$sock",server,nowait "$@" &
pid=$!
sleep "$secs"
if [ -S "$sock" ]; then
  printf 'screendump %s.ppm\n' "$out" | python3 -c "
import socket,sys,time
s=socket.socket(socket.AF_UNIX); s.connect('$sock'); time.sleep(0.3); s.recv(4096)
s.sendall(sys.stdin.read().encode()); time.sleep(1.0); s.sendall(b'quit\n'); time.sleep(0.3)"
fi
sleep 0.5
kill $pid 2>/dev/null
wait $pid 2>/dev/null
rm -f "$sock"
