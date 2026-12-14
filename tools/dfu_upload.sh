#!/bin/sh
# Write a binary into an STM32's flash through the ROM's DFU loader (dfu-util), getting the
# board there first if it runs an image with the USB console (hal/arm/usb_cdc.c): opening
# its serial port at 1200 baud restarts it into the loader (rtos_port_resetToBootloader).
# A board with any other image needs BOOT0 held while it is plugged in.
#
#   tools/dfu_upload.sh PORT image.bin@0x08000000 [more.bin@0x0800C000 ...]
#
# PORT is the board's console (empty: the board must be in the loader already). The images
# are written in order, each erasing only the sectors it covers; the last one ends with
# ":leave", which jumps through the vector table at the address last set: the image at the
# start of the flash goes last.
#
# PYTHON: an interpreter with pyserial (default: the esp-venv the other tools use).
set -e
port=$1
shift
PYTHON=${PYTHON:-$HOME/dev/tools/esp-venv/bin/python}
DFU_UTIL=${DFU_UTIL:-dfu-util}
DFU_ID=${DFU_ID:-0483:df11}

in_dfu() { lsusb -d "$DFU_ID" > /dev/null 2>&1; }

if ! in_dfu; then
    # Only the port make names (the board's own by-id name): another nornRTOS board on the
    # same machine (a Pico 2 W) must never be sent to its loader by mistake.
    if [ -z "$port" ] || [ ! -e "$port" ]; then
        echo "dfu_upload: no DFU device and no nornRTOS USB console: hold BOOT0 while plugging the board in" >&2
        exit 1
    fi
    echo "dfu_upload: $port at 1200 baud: restarting the board into its DFU loader"
    # The board may leave the bus while the port is still being opened (EIO): that is
    # the restart already under way, not an error.
    "$PYTHON" -c "
import serial, time, sys
try:
    s = serial.Serial(sys.argv[1], 1200); s.dtr = True; time.sleep(0.3); s.close()
except (OSError, serial.SerialException):
    pass" "$port" || true
    i=0
    while ! in_dfu; do
        i=$((i + 1)); [ $i -le 15 ] || { echo "dfu_upload: the DFU device did not appear" >&2; exit 1; }
        sleep 1
    done
fi
n=$#
for part in "$@"; do
    file=${part%@*}
    addr=${part##*@}
    n=$((n - 1))
    leave=""
    [ $n -eq 0 ] && leave=":leave"
    if ! out=$("$DFU_UTIL" -d "$DFU_ID" -a 0 -s "$addr$leave" -D "$file" 2>&1); then
        echo "$out" | tail -4 >&2
        echo "dfu_upload: $file at $addr failed" >&2
        exit 1
    fi
    echo "$out" | grep -v -e '^$' -e 'Copyright' -e 'Free Software' -e 'report bugs' -e 'DFU suffix' | tail -2
done
