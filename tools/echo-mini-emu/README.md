# Echo Mini emulator

Headless Cortex-M3 emulator for Echo Mini `HIFIEC70.IMG` files. The CPU is Unicorn Engine. This is not a custom interpreter.

## Build

```sh
make -C tools/echo-mini-emu
```

Needs `libunicorn` and `zlib`.

## Run

```sh
tools/echo-mini-emu/echo-mini-emu IMAGE.IMG --ms 20000 --png out.png --log out.log
tools/echo-mini-emu/echo-mini-emu IMAGE.IMG --disk disk.img --keys keys.txt --shots 15000:a.png,18000:b.png --png end.png --log run.log
```

`--keys` is a file of `MS KEY` lines, or a comma list `MS:KEY,...`. Keys: `VOL-`, `VOL+`, `PLAY`, `MENU`, `BACK`, `NONE`.

The loader checks the `RKnanoFW` header and its copy at `fw_end`, copies overlay entries 0-2, clears BSS, then starts from the vector table.

## Modeled

- CRU / PLL lock
- GPIO2 data, direction, and iomux at `0x50010040`, including backlight pin 4 and power-hold pin 6
- VOP command/data path and ST7789 320x170 panel, row offset 35
- SARADC key ladder, with conversion busy timing, a held DATA latch, and RC settle so a press walks neighbour keys. BACK also chatters across the MENU threshold, which is why a BACK-only hold does not return while an any-key hold still does
- SysTick and TIMER1
- Watchdog kick and expiry
- eMMC DesignWare reads from a disk image; writes are refused and logged

Unmodeled MMIO is logged as `UNMODELED R/W`.

## Timing model

Simulated time follows the core clock the firmware selects in the CRU: 24 MHz on the crystal, or 400 MHz PLL divided by CLKSEL0. Each executed instruction counts as one cycle, plus `--sram-wait` extra cycles when a wait state is known. This RKNanoD map uses on-chip SRAM; no SDRAM wait states are published for the player path, so the default extra wait is 0.

TIMER1 runs at the 24 MHz crystal. SysTick is 1 ms. The firmware samples keys every 2 ms from SysTick.

Each VOP command or data byte adds `--panel-ns` (default 80 ns) of bus time. Each eMMC sector read adds 100 us plus 20 us, the device fit already used for newfw timing.

Hardware calibration is not done yet. The player image is on the device awaiting Gary. Do not treat emulator milliseconds as matched until the bench image has been read on hardware and the table is within 10-15%.

The watchdog first timeout follows pclk: 2.68 s at 200 MHz, and longer while the core is on the 24 MHz crystal. `clock_init` in the bisect images switches the core to that crystal and leaves it there.

Regression budgets, checked before an image goes to Gary once hardware numbers exist: key-edge to pixel under 16 ms, and a full redraw under the hardware full-redraw time plus 15%.

## Not modeled

- USB device, USB disk mode, and MTP
- Audio codec, I2S, DAC I2C timing, and audio DMA sample clocks
- Core B / HiFi decode pipeline
- microSD
- Exact panel and eMMC analog timing
- newfw UI after a test image returns, unless that return path itself runs far enough to draw

Power-on SRAM is filled with a non-zero pattern. The loader still clears BSS. Unmapped fetches and data accesses stop the run as a hang.

The stop line includes `fbhash`, header/body/footer region CRCs, and body `ink` for the replay suite.

A hang is logged when Unicorn faults, the PC sticks, an access misses mapped memory, or the watchdog expires.

Functional replay: `tools/echo-mini-replay/README.md`.
