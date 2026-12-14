#!/usr/bin/env python3
"""Run an ESP32 or ESP32-S3 image in Espressif's QEMU and print its serial output.

Usage: qemu_run.py [-M esp32|esp32s3] IMAGE.bin [SECONDS] [FILE@OFFSET ...]
Builds a 4 MB flash image with IMAGE where the chip's ROM loader looks (0x1000 on the
ESP32, 0x0 on the ESP32-S3) and every FILE at its OFFSET (the flash code image of a build that runs code from flash), starts
qemu-system-xtensa with the serial port written to a file (stdio is not flushed through a
pipe), follows that file, and stops when a RESULT line appears or after SECONDS (default
30). Exit code 0 if a RESULT line was seen. QEMU_ESP points at the QEMU installation.
QEMU_NIC, when set, adds a network device, e.g. QEMU_NIC=user,model=open_eth."""
import os, subprocess, sys, tempfile, time

machine = "esp32"
if len(sys.argv) > 2 and sys.argv[1] == "-M":
    machine = sys.argv[2]
    del sys.argv[1:3]
image_offset = {"esp32": 0x1000, "esp32s3": 0x0}[machine]
image = sys.argv[1]
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 30.0
qemu = os.path.join(os.environ.get("QEMU_ESP", os.path.expanduser("~/dev/tools/qemu-esp")),
                    "bin", "qemu-system-xtensa")

with tempfile.TemporaryDirectory() as tmp:
    flash = os.path.join(tmp, "flash.bin")
    serial = os.path.join(tmp, "serial.txt")
    data = bytearray(b"\xff" * (4 * 1024 * 1024))
    img = open(image, "rb").read()
    data[image_offset:image_offset + len(img)] = img
    for extra in sys.argv[3:]:
        path, offset = extra.rsplit("@", 1)
        offset = int(offset, 0)
        blob = open(path, "rb").read()
        data[offset:offset + len(blob)] = blob
    open(flash, "wb").write(data)
    open(serial, "wb").close()
    args = [qemu, "-M", machine, "-display", "none", "-monitor", "none",
            "-serial", "file:" + serial,
            "-drive", "file=%s,if=mtd,format=raw" % flash]
    if os.environ.get("QEMU_NIC"):
        args += ["-nic", os.environ["QEMU_NIC"]]
    proc = subprocess.Popen(args,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    seen_result = False
    pos = 0
    t0 = time.time()
    try:
        while time.time() - t0 < seconds and proc.poll() is None:
            with open(serial, "rb") as f:
                f.seek(pos)
                chunk = f.read()
            if chunk:
                pos += len(chunk)
                text = chunk.decode("utf-8", errors="replace")
                sys.stdout.write(text)
                sys.stdout.flush()
                if "RESULT " in text:
                    seen_result = True
                    time.sleep(0.2)
                    break
            else:
                time.sleep(0.05)
    finally:
        proc.kill()
        proc.wait()
sys.exit(0 if seen_result else 1)
