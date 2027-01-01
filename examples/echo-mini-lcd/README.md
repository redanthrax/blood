# Echo Mini LCD spike

Blood test screen for the Snowsky Echo Mini 320x170 panel. Near-black ground,
blood-red marks, lowercase labels. Not the player. The same image reads the
key ladder, the named `idb` range at eMMC sectors 64 and 65, and clocks a PCM
block to the CS43131 path over I2S1 and DMAC1 channel 5. Pixels go out by DMA.
`--target rknanod` is the Echo Mini link. Pass emulator argument `1` to force
panel variant B.

```sh
blood build --dev blood.drive.main -o /tmp/blood-new
cd examples/echo-mini-lcd
/tmp/blood-new build --target rknanod -o /tmp/echo-lcd
cd ../..
/tmp/blood-new build echo_mini_pack.main -o /tmp/echo-pack
/tmp/echo-pack /tmp/echo-lcd /tmp/HIFIEC00.IMG
```

`--target cortex-m3` still links the QEMU MPS2 map. `--target rknanod` uses
code at `0x03050000` and the vector table at `0x03004000`.
