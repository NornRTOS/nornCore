#!/bin/sh
# Copy a UF2 to an RP2350 board's BOOTSEL drive, getting the board there first if it is
# running an image with the USB console (hal/arm/usb_cdc.c): opening its serial port at
# 1200 baud restarts it into the ROM's loader. No picotool, no sudo.
#
#   tools/pico_upload.sh image.uf2 [/dev/ttyACM0]
#
# PYTHON: an interpreter with pyserial (default: the esp-venv the other tools use).
# The drive is mounted by the desktop or, failing that, by udisksctl.
set -e
uf2=$1
port=${2:-}
PYTHON=${PYTHON:-$HOME/dev/tools/esp-venv/bin/python}
LABEL=/dev/disk/by-label/RP2350
MOUNT=${UF2_DIR:-/media/$USER/RP2350}

if [ ! -e "$LABEL" ]; then
    [ -n "$port" ] && [ -e "$port" ] || port=$(ls /dev/serial/by-id/usb-nornRTOS_* /dev/ttyACM* 2>/dev/null | head -1)
    if [ -z "$port" ]; then
        echo "pico_upload: no BOOTSEL drive and no USB serial port: hold BOOTSEL while plugging the board in" >&2
        exit 1
    fi
    echo "pico_upload: $port at 1200 baud: restarting the board into BOOTSEL"
    "$PYTHON" -c "import serial, time, sys; s = serial.Serial(sys.argv[1], 1200); s.dtr = True; time.sleep(0.3); s.close()" "$port"
    i=0
    while [ ! -e "$LABEL" ]; do
        i=$((i + 1)); [ $i -le 15 ] || { echo "pico_upload: the BOOTSEL drive did not appear" >&2; exit 1; }
        sleep 1
    done
fi
i=0
while [ ! -d "$MOUNT" ]; do
    i=$((i + 1))
    [ $i -le 2 ] || udisksctl mount -b "$LABEL" > /dev/null 2>&1 || true
    [ $i -le 6 ] || { echo "pico_upload: $LABEL is there but not mounted at $MOUNT" >&2; exit 1; }
    sleep 1
done
cp "$uf2" "$MOUNT/" && sync
echo "pico_upload: $(basename "$uf2") written, the board restarts"
