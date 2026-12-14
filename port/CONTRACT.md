# The port contract

What a port of nornCore to a new CPU or architecture must provide, and how it proves it.
nornDocs porting.md explains *how* each piece is built (the interrupt model, the context
switch, time, several cores); this file says *what* is required and *which test shows
it*. The ESP32 port (port/xtensa, hal/xtensa) is the reference: it was the first to have
Base and nearly every capability, and where a requirement below is unclear, what the
ESP32 does is the answer. The Pico 2 W port (port/arm, hal/arm) is the second, and has
gone further in places (light sleep); the Black Pill F401 (STM32F401, the same port/arm
with soc_stm32f4.c) is the third, a one core Cortex-M4F. The table at the end shows them.

A port is described by its levels. **Base** is required: a port without it is not a port
of nornCore, whatever else it has. Every **capability** above it is optional and claimed
on its own, but a capability is claimed whole or not at all. The **reference level** is
Base plus every capability the chip has hardware for, which is what the ESP32 and the
Pico 2 W have.

## The rules that apply to every level

1. **A claim is a test that runs.** A port has a level when the board is listed in the
   `ONLY_BOARDS` of every test the level names (or the test has no list), and
   `tools/test_all.sh` runs those tests on the board or its emulator and they pass. A
   test named `tcNN+name` is a variant: the same test built with the flags its app.mk
   gives in `TEST_VARIANTS` (`rr:-DRTOS_CFG_RR_SLOTS=1`), which test_all.sh runs as well.
   A feature verified once by hand is not claimed until it is in a test that keeps
   running.
2. **What is off costs nothing.** An option or capability not enabled adds no byte to the
   image. Adding a port must leave every other board's images unchanged: tc01 stays
   byte-identical on the existing boards (6918 uno, 7066 mega2560, 10146 esp32, 9220
   pico2w, 10392 blackpill_f401 since 2026-12-14: the Cortex-M application timer writes
   its alarm before it checks the time) and `tools/size_check.sh`
   in nornRTOS passes; its step 5 holds these numbers (TC01_REF) and fails on any other.
3. **Never silent.** An option the port cannot provide is a compile error (`#error` in
   port.h, naming what is missing), not an option that builds and does nothing. The
   kernel refuses `RTOS_CFG_SMP` on a port without `RTOS_PORT_SMP`; the port refuses the
   rest itself (`RTOS_CFG_STACK_GUARD` without a guard, for instance).
4. **The kernel is not touched.** A port is `port/<arch>/`, `hal/<arch>/`, one line in the
   Makefile mapping its boards to the architecture, and a section in `tools/test_all.sh`.
   If the port needs something of the kernel, the need goes into the kernel's port
   interface for every port (as `rtos_port_spinHook` and `rtos_kernel_coreWaking` did for
   tickless SMP), documented in porting.md.
5. **The host tests stay green.** `make host-test` does not involve the port; it passes
   before and after.
6. **The numbers are measured, not copied.** `RTOS_PORT_MIN_STACK` from tc11, the timing
   figures from tc04 and tc10 into the README's tables, every capability's own figures
   (switch time, wake-up time, update time) into the README where the capability is
   described.
7. **Vendored code carries its licence** in THIRD_PARTY_LICENSES.md (the ESP32's radio
   blobs, the Pico's cyw43-driver, Monocypher).

## Base: required

### The port interface (port/<arch>/port.h)

Every name in porting.md section 1, with these contracts:

| Item | Contract |
|---|---|
| `rtos_port_ctx_t`, `rtos_port_cs_t`, `rtos_port_runtime_t` | The saved context (a stack pointer), the critical section's saved state, the run time count's width. |
| `RTOS_PORT_MIN_STACK`, `RTOS_PORT_STACK_ALIGN`, `RTOS_PORT_DEFAULT_STACK`, `RTOS_PORT_LARGE_STACK`, `RTOS_PORT_STACK_WARN` | Measured with tc11 (rule 6). |
| `RTOS_PORT_CORES` | 1 for a one core chip; the number of cores the kernel may run on otherwise, with `RTOS_PORT_SMP_DEFAULT`. |
| `RTOS_PORT_WEAK`, `RTOS_PORT_NOINIT`, `RTOS_PORT_STR`, `RTOS_PORT_RUNTIME_HZ` | As porting.md says. `RTOS_PORT_NOINIT` data must survive a software and a watchdog reset (the panic record). |
| `rtos_port_enterCritical` / `rtos_port_exitCritical` | Mask every interrupt at or below the kernel level; nestable; the old state restored exactly. On a CPU with priority levels the kernel level is a defined constant and everything above it never calls the kernel (porting.md "What the mask covers"). |
| `rtos_port_enableInterrupts`, `rtos_port_idleSleep`, `rtos_port_halt`, `rtos_port_reset` | As porting.md says; `halt` keeps a console that needs servicing (a USB port) serviced. |
| `rtos_port_switchContext` | The solicited switch, from task and from interrupt context, interrupts masked. |
| `rtos_port_initStack` | The first switch into a new stack starts the trampoline with interrupts masked. |
| `RTOS_ISR(name)` and the interrupt entry | Every interrupt that may call the kernel ends in the ISR tail; the switch the tail asks for happens before the interrupted task resumes, and never leaves a handler running on another task's stack. A port with an interrupt table exposes `rtos_port_attachInterrupt`. |
| `rtos_port_startTimer` | The tick at every `RTOS_CFG_TICK_HZ` the kernel accepts (100, 200, 500, 1000). |
| `rtos_port_getRunTimeCounter`, `rtos_getTimeUs` | Monotonic, from the same time base as the tick (porting.md "Time"). |
| `rtos_port_idleSleepTicks(n)` | Defined on every port. A port without a timer that survives the sleep may sleep one tick and return (the AVR does); it then does not claim *Tickless* below. |
| `rtos_port_getResetCause` | One of `RTOS_RESET_*`, telling at least power-on, software and watchdog apart. |
| `rtos_port_wdtStart(ms)` / `rtos_port_wdtKick` | A hardware watchdog in reset mode (`RTOS_CFG_WATCHDOG`). |
| `rtos_port_freeStack(ctx)` | Release what `initStack` allocated, for `rtos_reapTask` (dynamic tasks); empty on every port so far. |
| `RTOS_PORT_IN_ISR()` | Should: true inside an interrupt, so that the dynamic task API can refuse calls from there. Without it the rule is the application's (the AVR). |
| Faults | A CPU fault (bus error, illegal instruction, divide by zero where the CPU traps) ends in a report on the console with the cause, the PC and the running task, and then the configured panic action. A CPU without fault exceptions (the AVR) has nothing to report. |

### Kernel features that ask nothing more of the port

These are kernel code, but a port is not approved until they are shown to run on it,
because they lean on the port's switch, critical sections and stack handling in ways the
basic tests do not: **dynamic tasks** (`RTOS_CFG_DYNAMIC_TASKS`: start, exit, reap, stack
from the heap), **round robin slots** (`RTOS_CFG_RR_SLOTS`: time slicing at the tick,
more than 31 tasks), streams, the heap, event groups, suspend, software timers, run time
statistics, the stack canary (`RTOS_CFG_STACK_CHECK`), panic and the persistent record,
the watchdog.

### The board HAL (hal/<arch>/)

| File | Contract |
|---|---|
| `uart.c` (hal/uart.h) | The console: `uart_init`, `uart_putc`/`puts`/`putU32`/`putI32`/`putHex8`, `uart_flush`, `uart_getc`, the receive callback and stream. Every test speaks through it. |
| `board.h` | `BOARD_NAME`, `BOARD_PIN_LED`; the application timer (`board_appTimerStart`, `BOARD_APP_TIMER_VECT`, `BOARD_APP_TIMER_COUNT_HZ`, `BOARD_APP_TIMER_HZ_IS_EXACT`), an interrupt source independent of the tick that the tests drive the kernel from; the high resolution timer (`board_hiresTimer*`); the cycle counter (`BOARD_HAS_CYCLE_COUNTER`, `board_cycles`, `BOARD_CYCLES_HZ`, `BOARD_CYCLES_MASK`), which tc10 and tc12 need. A board without free timers for the last two (the UNO) says so and skips those tests. |
| `hal_arch.h`, `gpio_arch.h` | Flash strings, delays, pin access (hal/gpio.h). |
| `flash.c` (hal/flash.h) | The two blocks of non-volatile memory nornStore keeps its data in: read, write, erase, safe against the running code (code in flash, the other core) and against interrupts. |

### Build and tools

`port/<arch>/arch.mk` with `image`, `upload`, `monitor` and, where an emulator exists,
`sim`; the board's line in the Makefile; a section in `tools/test_all.sh` that builds and
runs the tests on the board (and in the emulator, if there is one); the board in
`tools/size_check.sh` of nornRTOS with its tc01 reference.

### Tests that prove Base

| Test | Shows |
|---|---|
| host-test | The kernel itself, unchanged (rule 5). |
| tc01 | Tick, one interrupt source, semaphore from an interrupt, ceiling mutex, events, stack check. |
| tc02, tc03 | Queues and mailbox from an interrupt, notifications, software timers. |
| tc04 | Context switch, interrupt latency and jitter: the README's figures. |
| tc05 | Panic, reset, the persistent record, the watchdog. |
| tc08 | Heap, event groups, suspend, and the idle path with `RTOS_CFG_TICKLESS` (one tick or many). |
| tc11 | Stack need per kind of task: `RTOS_PORT_MIN_STACK`. |
| tc13 | Dynamic tasks under the watchdog and the stack monitor. |
| tc14 | Stream buffers fed from the application timer. |
| tc13+rr | Dynamic tasks with round robin slots: time slicing at the tick on the port's switch. |
| tc10, tc12 | The kernel's cost in cycles, also with dynamic tasks; where the board has the cycle counter. |

### Documentation

A row per test in the README's test list, the timing tables (tc04, tc10), porting.md: a
paragraph on how the port maps the interrupt model (as "Cortex-M" does), the board's
README in nornRTOS (`boards/<board>/README.md`), and the port in nornDocs scope.md.

## Capabilities: optional, each claimed whole

| Capability | The port provides | Proven by |
|---|---|---|
| **FPU** | Floating point registers kept per task across preemption; lazy saving where the CPU allows it, with `rtos_port_fpuSwitchCount()` counting the switches that saved FPU state. | tc06 (the count above 100). |
| **Tickless** | `rtos_port_idleSleepTicks(n)` sleeping past the tick on a timer that keeps running; the missed ticks counted at the entry of the interrupt that ends the sleep, before its handler (porting.md "Time"). | tc08 and tc16 (a wake-up source that is not the tick). |
| **Hardware stack guard** | `RTOS_CFG_STACK_GUARD`: `RTOS_PORT_SWITCH_HOOK` arms a guard over the lowest 32 bytes of the next task's stack (a data breakpoint, an MPU region); a store there is `RTOS_PANIC_STACK_OVERFLOW` with the PC; `#error` without `RTOS_CFG_STACK_CHECK`. | tc18. |
| **SMP** | `RTOS_PORT_SMP`, `rtos_port_coreId`, the kernel lock (`lockAcquire`/`lockRelease`, `rtos_port_spinHook` for the masked wait), `rtos_port_startCore`, the IPI (`rtos_port_ipi`, the kernel's `rtos_port_ipiHandler`), `irqMask`/`irqRestore`, `stallOtherCore`/`resumeOtherCore` answered also by a core waiting for the lock, one run time clock for all cores, the interrupt entry taking the lock and calling `rtos_kernel_coreWaking` (porting.md 4b). Every exception that can call the kernel goes through the same lock and switch epilogue, the tick's included. hal/flash.c parks the other core. With *Tickless*, the kernel's SMP tickless rule. | tc17 and tc17+rr (affinity, wake-ups across cores, round robin members on both cores), tc21 (tickless SMP, with *Tickless*), tc20 (hal/flash.h written while the other core runs). |
| **AMP** | `RTOS_PORT_AMP`: a second kernel instance on the other core from its own image (`rtos_port_startAppCpu`, which checks the image against its memory window and its entry against the bytes copied before anything is written), the shared window and the cross-core interrupt (`attachCrossCore`, `signalOtherCore`, `ackCrossCore`, `rtos_port_barrier`) for hal/amp.c; the console-less core's fault recorded in the window (`amp_coreFault`). | tc07 (requests across the link), tc23 (the fault record). |
| **Deep sleep** | hal/power.h: `power_deepSleep(ms)` woken by a timer on a slow clock calibrated against the crystal (`power_slowClockPeriod`), `POWER_RTC_DATA` kept, the wake-up a reset with `RTOS_RESET_DEEP_SLEEP`. | tc19 (ESP32), tc24 (RP2350). |
| **Light sleep** | hal/power.h: `power_lightSleep(ms)` with the clocks stopped and RAM kept, the tick and the time base caught up afterwards, the console back; `power_timeMs`. | tc24. |
| **Update over the air** | hal/ota.h (begin, write, end, confirm, running slot and state) in an `OTA=1` build: two slots, the image hashed and its ed25519 signature checked before it can be preferred, a trial boot that rolls back unless confirmed (also when it hangs), the default build unchanged. | examples/ota with nornRTOS `tools/ota_test.sh` (ESP32) or `tools/ota_test_pico.sh` (RP2350): update, roll back, forged signature, hang. |
| **Code in external flash** | Where the chip runs code from flash through a cache or a mapping the port sets up itself: constants and code there, the flash writes safe against it. | tc09 (ESP32). The RP2350's XIP needs nothing of the port and is not a capability. |
| **Emulator** | The port runs in QEMU (or simavr) and `tools/test_all.sh` runs its tests there: every change is checked without the board. | The emulator section of test_all.sh. |

nornWIFI, nornNET and the other modules are not part of the port contract: they sit on
the HAL and have their own (nornWIFI's README for a radio backend).

## Where the ports stand (2026-12-11, the Black Pill F401 added)

`✓` claimed (the tests run in test_all.sh and pass), `◐` works and was verified on the
board, but the test's `ONLY_BOARDS` does not list the board yet (rule 1: not a claim),
`✗` not built, `–` the chip has no hardware for it.

| Level | esp32 | pico2w | blackpill_f401 | mega2560 | uno | esp32s3 (QEMU) |
|---|---|---|---|---|---|---|
| Base | ✓ | ✓ | ✓ | ✓ | ✓ (no tc10, tc12: no free timers) | ◐ (one core, RAM image; tc05's watchdog stage not in QEMU) |
| FPU | ✓ | ✓ | ✓ | – | – | ✓ |
| Tickless | ✓ | ✓ | ✓ | ✗ (one tick: no timer survives the sleep) | ✗ | ✓ |
| Hardware stack guard | ✓ | ✓ | ✓ (Armv7-M MPU) | – | – | ✓ |
| SMP | ✓ | ✓ | – | – | – | ✗ |
| AMP | ✓ | ✓ | – | – | – | ✗ |
| Deep sleep | ✓ | ✓ | ✓ (Standby, tc24) | ✗ | ✗ | ✗ |
| Light sleep | ✗ | ✓ | ✓ (Stop, tc24) | ✗ | ✗ | ✗ |
| Update over the air | ✓ | ✓ | ✗ (no A/B in the ROM: a boot loader of its own, open) | – | – | ✗ |
| Code in external flash | ✓ | – | – | – | – | ✗ |
| Emulator | ✓ | ✓ (mps2-an505, the same port) | ✓ (netduinoplus2, the same port: Base and tc18) | ✓ (simavr) | ✓ (simavr) | ✓ |

hal/flash.h on the Black Pill is its internal flash's sectors 1 and 2 (tc25, which the
Pico runs too).

The host port (port/host) runs the kernel on Linux threads for the unit tests, SMP
included; it is a test harness, not a target, and claims nothing here.

## Bringing a new port up, in the contract's order

1. `applications/hello` without the scheduler: start-up, console, a pin.
2. The port interface and the board HAL; tc01, then tc02, tc03, tc05, tc08, tc11, tc13,
   tc14 until all pass, then tc04 and tc10 for the figures. That is Base.
3. Each capability the chip has, in the order the ESP32 got them: FPU (tc06), tickless
   (tc16), the stack guard (tc18), several cores (SMP first, tc17, tc21; AMP after,
   tc07, tc23), power (tc19 or tc24), updates (the OTA test). Each one with its rule 2
   check (the other boards byte-identical) and its documentation before the next.
4. The status table above gets the new column.

The ESP32 port's history (nornInternal/nornCore: smp_plan.md, ota_plan.md, the
measurements) and the Pico's (pico2w_plan.md, with every trap of the bring-up) are the
worked examples.
