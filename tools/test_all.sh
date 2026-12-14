#!/bin/bash
# Runs the whole nornOS test suite and prints one line per result:
#   host unit tests, then every applications/tc* in simavr for each AVR board, then on the
#   ESP32 board, the Pico 2 W and the Black Pill F401 if their serial ports exist. Exit
#   code 1 if anything failed.
#
#   TCS="tc01 tc02"        subset of test applications (default: all tc*)
#   AVR_BOARDS="uno"       default "uno mega2560"
#   ESP_PORT=/dev/ttyUSB0  ESP32 serial port; skipped when absent. ESP_PORT= disables.
#   PICO_PORT=/dev/serial/by-id/usb-nornRTOS_nornOS_console_pico2w-if00
#                          the Pico 2 W's USB console; skipped when absent. PICO_PORT= disables.
#   F401_PORT=/dev/serial/by-id/usb-nornRTOS_nornOS_console_blackpill_f401-if00
#                          the Black Pill F401's USB console; the same. F401_PORT= disables.
#   AVR_HW="mega2560:/dev/ttyACM0 uno:/dev/ttyACM1"
#                          real AVR boards to flash and monitor; default none
#   QEMU_ESP=~/dev/tools/qemu-esp  ESP32 emulator; the esp32 and esp32s3 tests run there when it exists
#   QEMU_BOARDS="esp32"    default "esp32 esp32s3"
#   ARM_QEMU_BOARDS=""     default "mps2-an505 netduinoplus2" (qemu-system-arm from apt)
#   KEEP_LOGS=1            keep build/test-logs/*.log of every run (always kept on failure)
#   MON_SECS=6             seconds to watch a board per test; MON_SECS_tc05=16 per test
# A test's app.mk may name variants, the same test built with more flags and run as well,
# reported as <app>+<name>:  TEST_VARIANTS = rr:-DRTOS_CFG_RR_SLOTS=1  (port/CONTRACT.md
# names the variants a port level needs). VARIANTS=0 runs the plain tests only.
set -u
cd "$(dirname "$0")/.."

TCS=${TCS:-$(ls -d applications/tc* | xargs -n1 basename)}
AVR_BOARDS=${AVR_BOARDS-"uno mega2560"}
ESP_PORT=${ESP_PORT-/dev/ttyUSB0}
PICO_PORT=${PICO_PORT-/dev/serial/by-id/usb-nornRTOS_nornOS_console_pico2w-if00}
F401_PORT=${F401_PORT-/dev/serial/by-id/usb-nornRTOS_nornOS_console_blackpill_f401-if00}
AVR_HW=${AVR_HW-}
ESP_PYTHON=${ESP_PYTHON:-$HOME/dev/tools/esp-venv/bin/python}
LOGS=build/test-logs
mkdir -p "$LOGS"
MON_SECS=${MON_SECS:-6}
MON_SECS_tc05=${MON_SECS_tc05:-20}
MON_SECS_tc13=${MON_SECS_tc13:-12}   # QEMU under load runs the emulated 3 s in up to 8 wall seconds
MON_SECS_tc16=${MON_SECS_tc16:-15}   # 10 s of tickless idle at 100 Hz
MON_SECS_tc17=${MON_SECS_tc17:-15}   # 3 s of SMP on the two cores; QEMU emulates both at about half speed
MON_SECS_tc19=${MON_SECS_tc19:-15}   # three deep sleeps of 2 s, each wake-up a boot
MON_SECS_tc24=${MON_SECS_tc24:-30}   # three light and three deep sleeps, each wake-up a boot
MON_SECS_tc25=${MON_SECS_tc25:-20}   # two boots, four sector erases of up to half a second each

mon_secs() {   # app -> seconds
    local v="MON_SECS_$1"
    echo "${!v:-$MON_SECS}"
}

failures=0
total=0

report() {   # name result detail
    total=$((total + 1))
    printf '%-24s %-5s %s\n' "$1" "$2" "$3"
    [ "$2" = PASS ] || failures=$((failures + 1))
}

clean_log() { sed 's/\x1b\[[0-9;]*m//g' | tr -d '\r' | sed 's/\.\.$//'; }

runs_on() {   # app board -> true if the app's app.mk has no ONLY_BOARDS or lists the board
    local only
    only=$(sed -n 's/^ONLY_BOARDS *= *//p' "applications/$1/app.mk" 2>/dev/null)
    [ -z "$only" ] && return 0
    case " $only " in *" $2 "*) return 0;; esac
    return 1
}

# The tests with their variants: tc13 tc13+rr ... (TEST_VARIANTS in app.mk).
expand() {
    local app v
    for app in "$@"; do
        echo "$app"
        [ "${VARIANTS:-1}" = 1 ] || continue
        for v in $(sed -n 's/^TEST_VARIANTS *= *//p' "applications/$app/app.mk" 2>/dev/null); do
            echo "$app+${v%%:*}"
        done
    done
}
variant_flags() {   # app+name -> the variant's flags (empty for the plain test)
    local app=${1%%+*} name v
    [ "$app" = "$1" ] && return 0
    name=${1#*+}
    for v in $(sed -n 's/^TEST_VARIANTS *= *//p' "applications/$app/app.mk" 2>/dev/null); do
        [ "${v%%:*}" = "$name" ] && echo "${v#*:}" | tr ',' ' '
    done
}
# Builds with EXTRA_CFLAGS share build/<app>-<board>-extra whatever the flags are, and make
# does not see a flag change: a fresh directory for every such build.
fresh() { [ -z "$3" ] || rm -rf "build/$1-$2-extra" "build/$1-core1-$2-extra"; }

result_of() {   # app logfile -> PASS/FAIL/NONE and the detail line
    local app=$1 log=$2 line
    line=$(grep -a -o "RESULT $app [A-Z]*" "$log" | tail -1)
    if [ -z "$line" ]; then
        echo "NONE no RESULT line (crash, hang or assertion); see $log"
    else
        echo "${line##* } $(grep -a 'CHECK FAILED\|ASSERTION\|FATAL' "$log" | head -1)"
    fi
}

# ---- the host test runner itself: a test that fails must fail `make host-test`, or every
#      host result below is meaningless.
probe=$LOGS/failing-probe
printf '#!/bin/sh\necho "FAIL: probe"\nexit 7\n' > "$probe"; chmod +x "$probe"
if make -s host-test HOST_TESTS="$probe" > "$LOGS/host-runner.log" 2>&1; then
    report "host-runner" FAIL "a failing test did not fail make host-test"
else
    report "host-runner" PASS "a failing test fails the target"
fi

# ---- host unit tests
log=$LOGS/host.log
if make -s host-test > "$log" 2>&1; then
    report "host-test" PASS "$(grep -c PASS "$log") programs"
else
    report "host-test" FAIL "see $log"
fi

# ---- AVR boards in simavr. simavr has no bootloader, so it also runs the variant that
#      resets through the watchdog (SIM_EXTRA_tc05), which real boards may not survive.
SIM_EXTRA_tc05=${SIM_EXTRA_tc05:--DRTOS_CFG_AVR_RESET_VIA_WDT=1}
for board in $AVR_BOARDS; do
    for test in $(expand $TCS); do
        app=${test%%+*}
        runs_on "$app" "$board" || continue
        v="SIM_EXTRA_$app"; extra=$(echo "${!v:-} $(variant_flags "$test")" | xargs)
        log=$LOGS/$test-$board.log; fresh "$app" "$board" "$extra"
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
            report "$test $board" FAIL "build failed; see $log"; continue
        fi
        timeout 300 make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" sim 2>&1 | clean_log > "$log"
        read -r res detail <<< "$(result_of "$app" "$log")"
        report "$test $board" "$res" "$detail"
    done
done

# ---- ESP32 and ESP32-S3 in QEMU
QEMU_ESP=${QEMU_ESP:-$HOME/dev/tools/qemu-esp}
QEMU_BOARDS=${QEMU_BOARDS-"esp32 esp32s3"}
if [ -x "$QEMU_ESP/bin/qemu-system-xtensa" ]; then
    for board in $QEMU_BOARDS; do
    for test in $(expand $TCS); do
        app=${test%%+*}
        runs_on "$app" "$board" || continue
        if grep -q '^NO_QEMU *= *1' "applications/$app/app.mk" 2>/dev/null; then
            echo "$test $board qemu: NO_QEMU in app.mk, skipped"; continue
        fi
        extra=$(echo "-DTC_TOLERANCE_PERMILLE=30 $(variant_flags "$test")" | xargs)
        log=$LOGS/$test-$board-qemu.log; fresh "$app" "$board" "$extra"
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
            report "$test $board qemu" FAIL "build failed; see $log"; continue
        fi
        make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" QEMU_ESP="$QEMU_ESP" SIM_SECONDS="$(mon_secs "$app")" sim 2>&1 | clean_log > "$log"
        read -r res detail <<< "$(result_of "$app" "$log")"
        report "$test $board qemu" "$res" "$detail"
    done
    done
else
    echo "esp32 qemu: $QEMU_ESP not present, skipped"
fi

# ---- Cortex-M in QEMU (apt: qemu-system-arm): the MPS2 AN505 (M33) and the Netduino Plus 2
#      (STM32F405, M4) of port/arm
ARM_QEMU_BOARDS=${ARM_QEMU_BOARDS-"mps2-an505 netduinoplus2"}
if command -v qemu-system-arm > /dev/null 2>&1; then
    for board in $ARM_QEMU_BOARDS; do
    for test in $(expand $TCS); do
        app=${test%%+*}
        runs_on "$app" "$board" || continue
        if grep -q '^NO_QEMU *= *1' "applications/$app/app.mk" 2>/dev/null; then
            echo "$test $board qemu: NO_QEMU in app.mk, skipped"; continue
        fi
        extra=$(echo "-DTC_TOLERANCE_PERMILLE=30 $(variant_flags "$test")" | xargs)
        log=$LOGS/$test-$board-qemu.log; fresh "$app" "$board" "$extra"
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
            report "$test $board qemu" FAIL "build failed; see $log"; continue
        fi
        make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" SIM_SECONDS="$(mon_secs "$app")" sim 2>&1 | clean_log > "$log"
        read -r res detail <<< "$(result_of "$app" "$log")"
        report "$test $board qemu" "$res" "$detail"
    done
    done
else
    echo "arm qemu: qemu-system-arm not installed, skipped"
fi

# ---- AVR boards on real hardware
for entry in $AVR_HW; do
    board=${entry%%:*}; port=${entry#*:}
    if [ ! -e "$port" ]; then
        echo "$board: $port not present, skipped"; continue
    fi
    for test in $(expand $TCS); do
        app=${test%%+*}
        runs_on "$app" "$board" || continue
        extra=$(variant_flags "$test")
        log=$LOGS/$test-$board-hw.log; fresh "$app" "$board" "$extra"
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
            report "$test $board hw" FAIL "build failed; see $log"; continue
        fi
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" PORT="$port" upload >> "$log" 2>&1; then
            report "$test $board hw" FAIL "upload failed; see $log"; continue
        fi
        "$ESP_PYTHON" tools/monitor.py "$port" 115200 "$(mon_secs "$app")" 2>&1 | clean_log > "$log"
        read -r res detail <<< "$(result_of "$app" "$log")"
        report "$test $board hw" "$res" "$detail"
    done
done

# ---- ESP32 on the real board
if [ -n "$ESP_PORT" ] && [ -e "$ESP_PORT" ]; then
    for test in $(expand $TCS); do
        app=${test%%+*}
        runs_on "$app" esp32 || continue     # a test for other boards only (tc20 and on)
        extra=$(variant_flags "$test")
        log=$LOGS/$test-esp32.log; fresh "$app" esp32 "$extra"
        if ! make -s APP="$app" BOARD=esp32 EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
            report "$test esp32" FAIL "build failed; see $log"; continue
        fi
        if ! make -s APP="$app" BOARD=esp32 EXTRA_CFLAGS="$extra" PORT="$ESP_PORT" upload >> "$log" 2>&1; then
            report "$test esp32" FAIL "upload failed; see $log"; continue
        fi
        "$ESP_PYTHON" tools/monitor.py "$ESP_PORT" 115200 "$(mon_secs "$app")" 2>&1 | clean_log > "$log"
        read -r res detail <<< "$(result_of "$app" "$log")"
        report "$test esp32" "$res" "$detail"
    done
elif [ -n "$ESP_PORT" ]; then
    echo "esp32: $ESP_PORT not present, skipped"
fi

# ---- the boards on their own USB console (boards/pico2w, the Black Pill F401): the upload
#      restarts a running nornRTOS image into the loader by itself (no button), the port
#      comes back after the restart and tools/usb_console.py waits for it.
usb_board() {   # board port
    local board=$1 port=$2 test app extra log res detail
    if [ -z "$port" ]; then return; fi
    if [ ! -e "$port" ]; then echo "$board: $port not present, skipped"; return; fi
    for test in $(expand $TCS); do
        app=${test%%+*}
        runs_on "$app" "$board" || continue
        extra=$(variant_flags "$test")
        log=$LOGS/$test-$board.log; fresh "$app" "$board" "$extra"
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" > "$log" 2>&1; then
            report "$test $board" FAIL "build failed; see $log"; continue
        fi
        if ! make -s APP="$app" BOARD="$board" EXTRA_CFLAGS="$extra" upload >> "$log" 2>&1; then
            report "$test $board" FAIL "upload failed; see $log"; continue
        fi
        "$ESP_PYTHON" tools/usb_console.py "$port" "$(mon_secs "$app")" "$app" 2>&1 | clean_log > "$log"
        read -r res detail <<< "$(result_of "$app" "$log")"
        report "$test $board" "$res" "$detail"
    done
}
usb_board pico2w "$PICO_PORT"
usb_board blackpill_f401 "$F401_PORT"

echo "----"
echo "$((total - failures)) of $total passed"
[ "${KEEP_LOGS:-0}" = 1 ] || [ $failures -gt 0 ] || rm -rf "$LOGS"
[ $failures -eq 0 ]
