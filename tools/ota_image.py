#!/usr/bin/env python3
"""The image file an application feeds to ota_write() (hal/ota.h): a 112 byte header, the
RAM image and the flash image of an OTA build.

    tools/ota_image.py [--key KEY.pem] RAM.bin FLASH.bin OUT.nota     ESP32; key: ota_key.pem
    tools/ota_image.py [--key KEY.pem] --tbyb IMAGE.bin OUT.nota      RP2350: one part, the
                                                                      try-before-you-buy flag set

Header, little endian: "NOTA", version 2, RAM length, flash length, SHA-256 over the RAM
image followed by the flash image, and the ed25519 signature of those 32 digest bytes by
the key (tools/ota_keygen.py). The same two files tools/ota_table.py hashes and signs for
the slot table, so a slot written over the air carries what the selector checks. For the
RP2350 the one part is the flat binary (the flash length 0) and --tbyb sets bit 15 of the
IMAGE_DEF item's flags in it (datasheet 5.9.3.1), so that the ROM boots it on trial."""
import sys, struct, hashlib
from cryptography.hazmat.primitives import serialization


def tbyb(image):
    i = image.find(b"\xd3\xde\xff\xff")
    if i < 0 or i > 4096 - 8 or image[i + 4] != 0x42:
        sys.exit("ota_image: no IMAGE_DEF block in the first 4 KB of the image")
    word = struct.unpack_from("<I", image, i + 4)[0] | 0x80000000
    return image[:i + 4] + struct.pack("<I", word) + image[i + 8:]


def main():
    args = sys.argv[1:]; key_path = "ota_key.pem"; flag = False
    while args and args[0].startswith("--"):
        if args[0] == "--key":
            key_path = args[1]; args = args[2:]
        elif args[0] == "--tbyb":
            flag = True; args = args[1:]
        else:
            print(__doc__); sys.exit(2)
    if len(args) not in (2, 3):
        print(__doc__); sys.exit(2)
    key = serialization.load_pem_private_key(open(key_path, "rb").read(), None)
    ram = open(args[0], "rb").read()
    flash = open(args[1], "rb").read() if len(args) == 3 else b""
    if flag:
        ram = tbyb(ram)
    digest = hashlib.sha256(ram + flash).digest()
    header = b"NOTA" + struct.pack("<III", 2, len(ram), len(flash)) + digest + key.sign(digest)
    assert len(header) == 112
    with open(args[-1], "wb") as f:
        f.write(header + ram + flash)
    print("ota image: %d bytes (RAM %d, flash %d%s), sha256 %s, signed with %s"
          % (len(header) + len(ram) + len(flash), len(ram), len(flash), ", TBYB" if flag else "", digest.hex()[:16], key_path))


if __name__ == "__main__":
    main()
