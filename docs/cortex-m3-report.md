# Cortex-M3 port report

Status of the Blood `cortex-m3` (`thumbv7m-none-eabi`) port and the QEMU proof.
Design: [`cortex-m3.md`](cortex-m3.md). Sample: [`examples/cortex-m3`](../examples/cortex-m3).

## What works

- `--target cortex-m3` and triple `thumbv7m-none-eabi` parse as a first-class target.
- 32-bit pointers, soft-float, freestanding runtime, no libc, no OS.
- `blood build --target cortex-m3` writes an ELF and a raw `.bin`.
- Startup: vector table, `Reset_Handler`, `.data` copy, `.bss` clear, Blood `main`.
- Fixed SRAM heap using the existing 32-bit freestanding allocator.
- QEMU `mps2-an385` boots the image, prints on UART0, and exits via semihosting.
- Size controls on this target: `-fno-pic`, `-ffunction-sections`, `-fdata-sections`, `--gc-sections`, `-nostdlib`. Release LTO still follows the existing Blood LTO knobs.

## Binary size

Measured on the hello sample (`examples/cortex-m3`) with a `--dev` compiler:

| Artifact | Size |
|---|---|
| ELF `/tmp/cm3-sample` | 143444 bytes (includes debug info) |
| Raw `/tmp/cm3-sample.bin` | 636 bytes |
| `llvm-size` text | 608 bytes |
| `llvm-size` data | 28 bytes |

Symbols present: `Reset_Handler`, `main`, `memcpy`.

The 636-byte raw image is the loaded code. The ~4 MiB `bss` figure from `llvm-size` is the MPS2 heap window, not initialized data.

## Reproduce

```sh
# Host tools: clang, ld.lld, llvm-objcopy, llvm-nm, qemu-system-arm
blood build --dev blood.drive.main -o /tmp/blood-new
cd examples/cortex-m3
/tmp/blood-new build --target cortex-m3 -o /tmp/cm3-sample
llvm-nm /tmp/cm3-sample
wc -c /tmp/cm3-sample /tmp/cm3-sample.bin
qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic -semihosting -kernel /tmp/cm3-sample
```

## QEMU output

```
blood cortex-m3 ok
```

QEMU exit status: 0.

## Remaining gaps

- Device link still uses the MPS2 map. `compiler/rt/cortex-m3/rknanod.ld` is the RKnanoD map and is not the default yet.
- No Echo Mini LCD, keys, eMMC, USB, I2S, CS43131, or Core 1 decoder load.
- No HIFIEC / `RKnanoFW` pack and no flash path.
- `std.sys` OS services are not board drivers yet. A program that needs `Fs` or a real clock still has nowhere to land.
- Hosted `std` threads, processes, and POSIX I/O stay unavailable.
- Soft-float and 64-bit libcalls rely on `libgcc` from `gcc-arm-none-eabi` (`thumb/nofp`).
- Dual-core bring-up, high-RAM overlays, library DB, and Pulse index reader are later firmware work.

## Hands-on Echo Mini spike

**Yes, a hands-on spike is still needed.** QEMU proves the compiler, runtime, startup, and UART path on a Cortex-M3 model. It does not boot the RKnanoD loader map (`0x03050000`), does not exercise the LCD or storage, and does not show that a Blood image fits the player's code window after real drivers. That spike is the next phase; this port stops at the QEMU proof.
