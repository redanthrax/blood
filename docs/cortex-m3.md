# Cortex-M3 freestanding target

Design for a bare-metal 32-bit ARM port of Blood. The immediate goal is
`blood build --target cortex-m3` producing an ELF and a raw binary that can run
under QEMU. Custom Snowsky Echo Mini firmware in Blood comes later; this page
records the constraints that later firmware places on the runtime so the port
does not close those doors.

Hardware facts below come from public Echo Mini notes (EchoPod
`docs/hardware.md` and `docs/architecture.md` for memory and boot facts only;
echo-mini-newfw and FROST for the same map). No GPL source is copied into Blood.

## Target

| Item | Value |
|---|---|
| Short name | `cortex-m3` |
| LLVM triple | `thumbv7m-none-eabi` |
| CPU | Cortex-M3 (`-mcpu=cortex-m3`) |
| Pointers / `usize` | 32-bit |
| Float | Soft-float (Cortex-M3 has no FPU) |
| Object format | ELF |
| OS | None (freestanding, `TargetOsKind` bare / unknown) |
| libc | None |
| Unwinding | None (`nounwind`, trap on panic) |

Accepted spellings: `cortex-m3`, `thumbv7m-none-eabi`. The machine profile lives
in `compiler/codegen/target_profile.blood` with the other targets.

C ABI is ARM AAPCS (32-bit), not AAPCS64 and not Wasm32. Blood-to-Blood calls
follow the existing 32-bit pointer layout already used for `wasm32`. Narrow C
integers use AAPCS sign/zero extension to 32 bits.

`std.os.Os` gains a bare-metal variant so `@target(os: "none")` and
`std.os.target()` do not pretend the image is Wasm. 32-bit layout checks in
`std` key off pointer width (or `target_os` covering both Wasm and bare metal),
never off a 64-bit host assumption.

## Hardware map (RKnanoD)

Rockchip RKnanoD, two Cortex-M3 cores, no OS, no MMU.

| Region | Range | Size | Role |
|---|---|---|---|
| Core 0 data RAM | `0x03004000`–`0x0304C000` | ~288 KiB | `.data`, `.bss`, heap, stack |
| Core 0 code | `0x03050000` | ~157 KiB budget | `.text`, `.rodata`, `.data` load image |
| High RAM | `0x0307A000`–`0x0309EFFF` | 148 KiB | Later overlays (library rescan, USB) |
| Core 1 RAM | `0x01000000`–`0x0105FFFF` | 384 KiB | Decoder loaded on demand; scratch while stopped |

Core 0 runs the app. Core 1 can run a decoder loaded on demand. The default
linker script places the vector table and code at `0x03050000`, copies `.data`
into `0x03004000`, and keeps the stack at the top of data RAM. High RAM and
Core 1 RAM stay reserved: the first firmware load must not consume them.

QEMU proof uses `mps2-an385` (Cortex-M3). That board maps code at `0x00000000`
and SRAM at `0x20000000`. This port's `blood build --target cortex-m3` links the
MPS2 map so the QEMU proof can boot. `blood build --target rknanod` links the
same Cortex-M3 target against the RKnanoD map: code at `0x03050000`, vector
table at `0x03004000`, stack growing down from `0x03004000`.

## Runtime (`core`)

Freestanding 32-bit runtime, reused from `compiler/llvm/runtime/freestanding.blood`
with a Cortex-M3 page source instead of Wasm linear memory:

- Panic / abort: record a trap site and `bkpt` / `llvm.trap`. No unwinder, no
  libc `exit`.
- Allocator: the existing 32-bit boundary-tag segregated-fit heap, backed by a
  fixed SRAM window. Optional bump-only mode for the smallest images. No
  `mmap`, no Wasm `memory.grow`.
- `memcpy` / `memset` / `memmove`: LLVM intrinsics lowered without libc.
- Atomics: LLVM `atomicrmw` / `cmpxchg` on a single core. Interrupt masking
  (`cpsid`/`cpsie`) is the later SMP/IRQ story; Core 0 firmware starts
  single-threaded.
- `needs` services: no OS. `std.sys.Stdio` writes through a board hook (QEMU
  semihosting or UART for the proof; later Echo Mini has no UART console in
  the product UI). `Fs`, `Clock`, and similar services fail closed until a
  board driver provides them.

Startup, emitted as LLVM IR (no C runtime):

1. Vector table: initial SP, `Reset_Handler`, default fault handlers.
2. `Reset_Handler`: copy `.data` from the load image, clear `.bss`, call
   Blood `main`, then halt.
3. Optional QEMU exit via semihosting after `main` returns.

## Link and size

Release Cortex-M3 links use:

- `-Os` (or `-Oz` when that still links)
- LTO
- `--gc-sections` / dead-code elimination
- `-fno-exceptions`, `-fno-unwind-tables`, `nounwind`
- `-nostdlib -ffreestanding -static`
- soft-float (`-mfloat-abi=soft`)

`blood build --target cortex-m3 -o OUT` writes the ELF at `OUT` and the raw
binary at `OUT.bin` (`llvm-objcopy -O binary`). The 157 KiB code budget is the
size gate for later firmware; the QEMU sample only has to fit the QEMU board.

The Echo Mini link is `--target rknanod` and uses the RKnanoD script, with
code at `0x03050000`. `--target cortex-m3` keeps the MPS2 map so the QEMU
hello still boots in `qemu-system-arm`. The Cortex-M3 link does not use
`arm-none-eabi` libgcc. Soft-float and 64-bit divide are integer helpers in
the freestanding runtime (`__addsf3`, `__aeabi_uldivmod`, and the matching
compiler-rt names). `clock_gettime` reads SysTick and counts 24-bit wraps.
The assumed tick rate is 24 MHz, the Echo Mini boot clock in the hardware
notes, so nanoseconds are `ticks * 125 / 3`. QEMU MPS2 AN385 SysTick runs
at 25 MHz, so a QEMU reading is about 4% short. The hello banner does not
use the clock.

`std.sys.Clock` can read that monotonic clock. The other freestanding
`std.sys` services stay unbacked on this board:

- `Stdio`: QEMU UART is a runtime `write` hook. `--target rknanod` skips that MPS2 UART store, because the Echo Mini does not map `0x40004000`. `std.sys.Stdio` still speaks POSIX descriptors, and the player has no console.
- `Fs`: the LCD spike reads named eMMC sector ranges directly. There is no volume or directory layer for `std.sys.Fs`.
- `Env`: bare metal has no environment block.
- `Tty`, `Poll`, `Net`, `Dns`, `Process`, `Signals`, `Unix`, `Caps`, `HostTelemetry`, `TlsRoots`: no kernel, sockets, or process table.

## Later firmware constraints (do not implement now)

The phase after this port is Echo Mini firmware. That work is out of scope
here: no LCD spike, no HIFIEC pack, no flash, no library scanner, no UI. The
runtime and `needs` split must still be able to support it:

- Incremental library rescan keyed by file mtime and size.
- A compact binary DB on internal storage: artist, album artist, album, track,
  year, genre, art offset.
- A progress screen; background or automatic rescan after USB disconnect.
- Reading a precomputed index written by the Pulse desktop app so the player
  can skip scanning.
- A small LCD and buttons; later playback on the CS43131 DACs.

Implications for this port:

- Keep a real heap (or a documented bump + fixed heap) so a compact DB and
  scan working set can allocate without an OS.
- Keep `needs` services board-backed, so `Fs` can later sit on eMMC/FAT and
  `Clock` on SysTick or the RTC, without baking in POSIX.
- Do not place the default image in high RAM or Core 1 RAM; rescan overlays
  and the on-demand decoder need those windows.
- Do not require threads, processes, or a hosted filesystem for `core`.
- Code-size controls stay on by default so a later UI + scan + playback image
  can still fit the ~157 KiB code window (overlays remain available for the
  heavy rescan path).

## QEMU proof

Build a small Blood program for `cortex-m3`, check ELF size and symbols
(`Reset_Handler`, `main`), run it under QEMU with semihosting or UART, and
record the output. That proves the compiler, runtime, startup, and link. It
does not prove RKnanoD boot, LCD, storage, or audio.

## Gaps this design leaves for later

- Echo Mini LCD, keys, eMMC, USB, I2S, CS43131, Core 1 decoder load.
- HIFIEC / `RKnanoFW` image packing.
- Dual-core bring-up and overlay loading into high RAM.
- A Pulse-format index reader and the on-device library DB.
