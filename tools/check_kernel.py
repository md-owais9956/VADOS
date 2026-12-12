#!/usr/bin/env python3
"""Sanity checks on the linked kernel.

1. The final kernel's .text must be at the same address and size as in the
   first-pass link (otherwise the generated symbol table would be wrong).
2. The entry point must lie inside .text and the image must be higher-half.
"""
import struct
import sys


def sections(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 2:
        raise SystemExit(f"{path}: not an ELF64 file")
    e_entry, = struct.unpack_from("<Q", data, 24)
    e_shoff, = struct.unpack_from("<Q", data, 40)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 58)
    shdrs = [struct.unpack_from("<IIQQQQIIQQ", data, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    stroff = shdrs[e_shstrndx][4]
    out = {}
    for sh in shdrs:
        name_off = sh[0]
        end = data.index(b"\0", stroff + name_off)
        name = data[stroff + name_off:end].decode()
        out[name] = (sh[3], sh[5])  # addr, size
    return e_entry, out


def main():
    _, s1 = sections(sys.argv[1])
    entry, s2 = sections(sys.argv[2])
    if s1[".text"] != s2[".text"]:
        raise SystemExit("check_kernel: .text moved between link passes - symbol table invalid")
    addr, size = s2[".text"]
    if not (addr <= entry < addr + size):
        raise SystemExit("check_kernel: entry point outside .text")
    if addr < 0xFFFFFFFF80000000:
        raise SystemExit("check_kernel: kernel is not linked in the higher half")


if __name__ == "__main__":
    main()
