#!/usr/bin/env bash
# Start QEMU halted with a GDB stub on :1234, then attach GDB with symbols.
set -euo pipefail
cd "$(dirname "$0")/.."
bash scripts/run.sh --serial -- -s -S &
QEMU_PID=$!
sleep 1
gdb -q build/vados.elf \
    -ex "target remote :1234" \
    -ex "set disassembly-flavor intel" \
    -ex "break kmain" \
    -ex "continue" || true
kill "$QEMU_PID" 2>/dev/null || true
