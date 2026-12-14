#!/usr/bin/env python3
"""The RP2350 partition table of an OTA build (hal/arm/ota.c; datasheet 5.9.4): one block
for the first flash sector, two bootable partitions as an A/B pair over the chip except the
first sector and hal/flash.h's area at the end, the unpartitioned rest open to absolute UF2s.
    tools/pt_rp2350.py OUT.bin [--flash-kb 4096] [--store-kb 8]
A UF2 of it for the BOOTSEL drive: tools/uf2.py OUT.bin OUT.uf2 0x10000000 0xe48bff57."""
import struct, sys

PERMS = 0xFC000000              # S, NS and NSBOOT read and write
ACCEPTS_ABSOLUTE = 0x00008000   # unpartitioned space takes the absolute family (this table itself)
ACCEPTS_ARM_S = 0x00020000      # the partitions take rp2350-arm-s images
NOT_BOOTABLE_RISCV = 0x00000400
LINK_A_PARTITION = 0x1 << 1     # a B partition; LINK_VALUE (bits 6..3) is its A

def table(flash_kb, store_kb):
    sectors = flash_kb // 4
    first = 1                                   # sector 0: this table
    last = sectors - store_kb // 4 - 1          # the store keeps the top
    half = (last - first + 1) // 2
    a = (first, first + half - 1)
    b = (first + half, last)
    def loc(p): return PERMS | p[0] | (p[1] << 13)
    items = struct.pack("<I", 0x0a | (6 << 8) | ((0x80 | 2) << 24))        # PT item (type 0x0a; the datasheet's "0x44" is ENTRY_POINT's): 6 words, singleton, 2 partitions
    items += struct.pack("<I", PERMS | ACCEPTS_ABSOLUTE)                  # unpartitioned space
    items += struct.pack("<II", loc(a), PERMS | ACCEPTS_ARM_S | NOT_BOOTABLE_RISCV)
    items += struct.pack("<II", loc(b), PERMS | ACCEPTS_ARM_S | NOT_BOOTABLE_RISCV | LINK_A_PARTITION | (0 << 3))
    words = len(items) // 4
    block = struct.pack("<I", 0xffffded3) + items + struct.pack("<I", 0xff | (words << 8)) + struct.pack("<I", 0) + struct.pack("<I", 0xab123579)
    return block, a, b

def main():
    args = sys.argv[1:]
    flash_kb, store_kb = 4096, 8
    out = None
    while args:
        x = args.pop(0)
        if x == "--flash-kb": flash_kb = int(args.pop(0))
        elif x == "--store-kb": store_kb = int(args.pop(0))
        else: out = x
    if out is None:
        sys.exit(__doc__)
    block, a, b = table(flash_kb, store_kb)
    with open(out, "wb") as f:
        f.write(block)
    print("partition table: %d bytes; A sectors %d..%d (0x%06x..0x%06x), B %d..%d (0x%06x..0x%06x), store from 0x%06x"
          % (len(block), a[0], a[1], a[0] * 4096, (a[1] + 1) * 4096 - 1, b[0], b[1], b[0] * 4096, (b[1] + 1) * 4096 - 1, (flash_kb - store_kb) * 1024))

if __name__ == "__main__":
    main()
