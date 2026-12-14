#!/bin/bash
# Size and timing snapshot of the kernel, taken before and after every change that may
# touch the hot path, the stacks or the code size:
#
#   tools/measure.sh LABEL
#
# builds tc01 for every board and records the image size and the size of the kernel+port
# objects alone (every function compiled, before the linker drops the unused ones), then runs tc10 (cycles per API call, per switch and ISR to task), tc11
# (stack need per task) and tc12 (stack and ISR entry latency against call depth) on the
# Mega (AVR_PORT, default /dev/ttyACM0), the ESP32 (ESP_PORT, default /dev/ttyUSB0) and
# the ESP32 in QEMU. Raw logs go to build/measure/LABEL/, the summary to
# nornInternal/nornCore/measurements/LABEL.md (the internal documentation repository,
# expected next to nornRTOS; NORN_INTERNAL=<path> says where else). A port that is absent
# is skipped; ESP_PORT= disables the board.
#   MON_SECS=30     seconds to watch a board per application
#   REUSE=1         rebuild the summary from the logs already in build/measure/LABEL/
#   EXTRA_CFLAGS="-DRTOS_CFG_X=1"   measure a configuration option switched on (the builds
#                   then land in build/<app>-<board>-extra, as the Makefile does)
set -u
cd "$(dirname "$0")/.."
LABEL=${1:?usage: tools/measure.sh LABEL}
OUT=build/measure/$LABEL
NORN_INTERNAL=${NORN_INTERNAL:-$(cd ../.. && pwd)/../nornInternal}
SUM=$NORN_INTERNAL/nornCore/measurements/$LABEL.md
AVR_PORT=${AVR_PORT-/dev/ttyACM0}
ESP_PORT=${ESP_PORT-/dev/ttyUSB0}
ESP_PYTHON=${ESP_PYTHON:-$HOME/dev/tools/esp-venv/bin/python}
QEMU_ESP=${QEMU_ESP:-$HOME/dev/tools/qemu-esp}
MON_SECS=${MON_SECS:-30}
EXTRA_CFLAGS=${EXTRA_CFLAGS-}
SUFFIX=${EXTRA_CFLAGS:+-extra}
export EXTRA_CFLAGS
test -d "$NORN_INTERNAL" || { echo "nornInternal not found at $NORN_INTERNAL; set NORN_INTERNAL=<path>"; exit 1; }
mkdir -p "$OUT" "$NORN_INTERNAL/nornCore/measurements"
# Every EXTRA_CFLAGS value builds in the same -extra directories and make does not see a
# changed flag, so a run with other flags would measure the previous run's objects: start clean.
[ -n "$SUFFIX" ] && [ "${REUSE:-0}" != 1 ] && rm -rf build/*"$SUFFIX"

clean_log() { sed 's/\x1b\[[0-9;]*m//g' | tr -d '\r' | sed 's/\.\.$//'; }

{
    echo "# Measurement $LABEL"
    echo
    echo "Taken $(date '+%Y-%m-%d %H:%M'), nornCore $(git rev-parse --short HEAD)$(git diff --quiet || echo ' + uncommitted changes'), tools/measure.sh${EXTRA_CFLAGS:+ with EXTRA_CFLAGS=\"$EXTRA_CFLAGS\"}."
    echo
    echo "## Size (bytes), tc01"
    echo
    echo "| board | image text | data | bss | kernel+port objects text | data | bss |"
    echo "|---|---|---|---|---|---|---|"
} > "$SUM"

for board in uno mega2560 esp32; do
    if [ "${REUSE:-0}" != 1 ] && ! make -s APP=tc01 BOARD="$board" > "$OUT/size-$board.log" 2>&1; then
        echo "| $board | build failed | | | | | |" >> "$SUM"; continue
    fi
    case $board in
        esp32) SIZE=$HOME/dev/tools/xtensa-esp-elf-16.1.0/bin/xtensa-esp32-elf-size;;
        *)     SIZE=avr-size;;
    esac
    img=$("$SIZE" build/tc01-$board$SUFFIX/nornos_tc01.elf | tail -1 | awk '{print $1" | "$2" | "$3}')
    ker=$("$SIZE" -t build/tc01-$board$SUFFIX/kernel/*.o build/tc01-$board$SUFFIX/port/*/*.o | tail -1 | awk '{print $1" | "$2" | "$3}')
    echo "| $board | $img | $ker |" >> "$SUM"
done

# The lines of a tc10/tc11/tc12 log worth keeping in the summary.
KEY='^tc1[012] |^  |RESULT'

summarize() {   # title logfile
    {
        echo; echo "## $1"; echo; echo '```'
        if grep -q "RESULT" "$2"; then grep -E "$KEY" "$2"; else echo "no RESULT line; see $2"; fi
        echo '```'
    } >> "$SUM"
}

run_hw() {   # app board port
    local app=$1 board=$2 port=$3 log=$OUT/$1-$2.log
    if [ "${REUSE:-0}" = 1 ] && [ -s "$log" ]; then summarize "$app $board" "$log"; return; fi
    if ! make -s APP="$app" BOARD="$board" > "$log" 2>&1 \
       || ! make -s APP="$app" BOARD="$board" PORT="$port" upload >> "$log" 2>&1; then
        summarize "$app $board (build/upload failed)" "$log"; return
    fi
    "$ESP_PYTHON" tools/monitor.py "$port" 115200 "$MON_SECS" 2>&1 | clean_log > "$log"
    summarize "$app $board" "$log"
    echo "$app $board: $(grep -a -o "RESULT $app [A-Z]*" "$log" | tail -1)"
}

run_qemu() {   # app
    local app=$1 log=$OUT/$1-esp32-qemu.log extra="-DTC_TOLERANCE_PERMILLE=30 $EXTRA_CFLAGS"
    if [ "${REUSE:-0}" = 1 ] && [ -s "$log" ]; then summarize "$app esp32 qemu" "$log"; return; fi
    if ! make -s APP="$app" BOARD=esp32 EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
        summarize "$app esp32 qemu (build failed)" "$log"; return
    fi
    make -s APP="$app" BOARD=esp32 EXTRA_CFLAGS="$extra" QEMU_ESP="$QEMU_ESP" SIM_SECONDS="$MON_SECS" sim 2>&1 | clean_log > "$log"
    summarize "$app esp32 qemu" "$log"
    echo "$app esp32 qemu: $(grep -a -o "RESULT $app [A-Z]*" "$log" | tail -1)"
}

for app in tc10 tc11 tc12; do
    [ -e "$AVR_PORT" ] && run_hw "$app" mega2560 "$AVR_PORT"
    [ -n "$ESP_PORT" ] && [ -e "$ESP_PORT" ] && run_hw "$app" esp32 "$ESP_PORT"
    [ -x "$QEMU_ESP/bin/qemu-system-xtensa" ] && run_qemu "$app"
done
echo "summary: $SUM"
