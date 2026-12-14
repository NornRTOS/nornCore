#!/usr/bin/env python3
"""A raw binary into a UF2 file for the RP2350's (and RP2040's) BOOTSEL loader.
    uf2.py image.bin image.uf2 0x10000000 0xe48bff59
    uf2.py --multi OUT.uf2 FAMILY image.bin@0x10001000 [table.bin@0x10000000 ...]
UF2 (Microsoft, github.com/microsoft/uf2): 512 byte blocks, each with a 32 byte header,
256 bytes of payload at a flash address, padding and a trailing magic. The family id
tells the loader which chip and core the image is for: RP2350 Arm secure 0xe48bff59,
RP2350 RISC-V 0xe48bff5a, RP2040 0xe48bff56, absolute addressing 0xe48bff57. The
--multi form puts several regions in one file (an OTA build's partition table, image and
the blank first sector of the other partition), written in one visit to the drive. No
dependencies.
"""
import struct
import sys
MAGIC0, MAGIC1, MAGIC_END = 0x0A324655, 0x9E5D5157, 0x0AB16F30
FLAG_FAMILY_ID = 0x00002000
PAYLOAD = 256
SECTOR = 4096   # every region is padded to whole flash sectors: the RP2350 ROM may leave the
                # last, partly covered sector of a UF2 unwritten (erratum RP2350-E10), and an
                # image whose tail is missing (main, the fault handlers) is dead on arrival

def blocks(regions):
    chunks = []
    for data, base in regions:
        data += b"\xff" * (-len(data) % SECTOR)
        for i in range(len(data) // PAYLOAD):
            chunks.append((base + i * PAYLOAD, data[i * PAYLOAD:(i + 1) * PAYLOAD]))
    return chunks

def uf2(regions, family):
    chunks = blocks(regions)
    n = len(chunks)
    out = bytearray()
    for i, (addr, chunk) in enumerate(chunks):
        out += struct.pack("<IIIIIIII", MAGIC0, MAGIC1, FLAG_FAMILY_ID, addr, PAYLOAD, i, n, family)
        out += chunk + b"\x00" * (476 - PAYLOAD)
        out += struct.pack("<I", MAGIC_END)
    return bytes(out)

def main():
    args = sys.argv[1:]
    if len(args) >= 4 and args[0] == "--multi":
        dst, family = args[1], int(args[2], 0)
        regions = []
        for spec in args[3:]:
            path, addr = spec.rsplit("@", 1)
            with open(path, "rb") as f:
                regions.append((f.read(), int(addr, 0)))
    elif len(args) == 4:
        src, dst, base, family = args[0], args[1], int(args[2], 0), int(args[3], 0)
        with open(src, "rb") as f:
            regions = [(f.read(), base)]
    else:
        sys.exit(__doc__)
    out = uf2(regions, family)
    with open(dst, "wb") as f:
        f.write(out)
    print("uf2: %s, %d blocks with the padding to %d bytes" % (", ".join("%d bytes at 0x%08x" % (len(d), b) for d, b in regions), len(out) // 512, len(out) // 512 * PAYLOAD))

if __name__ == "__main__":
    main()
