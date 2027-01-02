# Echo Mini functional replay

Scripted emulator suite, in the same shape as Pulse replay mode: key-script files, expected-screen checks, and a FAT32 test library. Nothing here flashes a device.

Scripts, checks, and the library live under `tools/echo-mini-replay/`. They are not packed into `HIFIEC70.IMG`.

## Build and run

```sh
make -C tools/echo-mini-emu
blood build tools/echo-mini-replay -o /tmp/echo-mini-replay
/tmp/echo-mini-replay /workspace /tmp/echo-mini-replay-out
```

The first argument is the repository root. The second is the output directory for `table.csv`, logs, and screenshots. The suite runs every staged bisect image and the player.

The runner builds `tools/echo-mini-replay/lib/disk.img` when that file is missing. The library holds tagged MP3 and FLAC, an untagged `1914` folder, long names, a scroll folder, `NEWFWLIB.DAT`, and `HIFIEC70.IMG`.

## Checks

Each case writes a key script, runs `echo-mini-emu`, and checks hang, return (`mmc_cmds`), framebuffer CRC, and region ink. Player cases cover boot and self-test, main-list navigation, wrap or clamp, artists/albums/songs/files, queue fill, now-playing volume, MENU, BACK-tap, 1 s hold return, fast-tap latching, and emulator timing budgets.

Hardware still has to confirm audio, USB, and any fail class the emulator does not yet reproduce. The red-bar BACK miss (`60da5470`) now matches hardware. The list black screen (`db694127`) and the rows PLAY miss (`14dbb272`) still do not: the emulator draws the list and PLAY marks `>`. Those rows stay `hw-unconfirmed-fail` until the model matches. Hardware calibration waits on Gary.

## Hardware labels

| Label | Meaning |
|---|---|
| `hw-pending` | Gary has not run this check on the device |
| `hw-unconfirmed-audio` | Emulator has no DAC, I2S, or codec pipeline |
| `hw-unconfirmed-usb` | Emulator has no USB device path |
| `hw-unconfirmed-fail` | Known hardware fail class not yet reproduced |
