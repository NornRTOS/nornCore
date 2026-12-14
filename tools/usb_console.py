#!/usr/bin/env python3
"""Read a board's USB console until its RESULT line or a timeout, across the restarts a
test run makes (the port disappears with the board and comes back a second later):
    usb_console.py PORT_GLOB SECONDS [APP]
PORT_GLOB is a device path or a glob (/dev/serial/by-id/usb-nornRTOS_*); with APP the read
ends at that application's RESULT line. DTR is raised at once: nornRTOS's USB console
holds its backlog until the host is there (hal/arm/usb_cdc.c), so nothing is missed. The
output goes to stdout when the read ends. For boards without a USB-UART bridge (the Pico 2
W); monitor.py is for the bridge boards, which it resets through DTR/RTS."""
import glob, sys, time
import serial

pattern = sys.argv[1]
seconds = float(sys.argv[2])
app = sys.argv[3] if len(sys.argv) > 3 else None
marker = ("RESULT %s " % app).encode() if app else b"RESULT "
t0 = time.time(); out = b""; port = None
while time.time() - t0 < seconds:
    if port is None:
        found = glob.glob(pattern)
        if not found:
            time.sleep(0.1); continue
        try:
            port = serial.Serial(found[0], 115200, timeout=0.2)
            port.dtr = True
        except (serial.SerialException, OSError):
            port = None; time.sleep(0.2); continue
    try:
        out += port.read(port.in_waiting or 1)     # what is there, at once: a read that waits for more loses its part when the port goes
    except (serial.SerialException, OSError):
        try: port.close()
        except Exception: pass
        port = None; out += b"\n[port lost]\n"; time.sleep(0.3); continue
    i = out.rfind(marker)
    if i >= 0 and b"\n" in out[i:]:
        break
sys.stdout.write(out.decode("utf-8", "replace"))
