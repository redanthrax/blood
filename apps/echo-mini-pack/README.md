# echo-mini-pack

Pack a RKnanoD Blood ELF into a 5 MiB `HIFIEC*.IMG` (`RKnanoFW`) image.
The CRC-32 trailer sits at `0x500000`, so the file is 5,242,884 bytes.

```sh
blood build echo_mini_pack.main -o /tmp/echo-pack
/tmp/echo-pack firmware.elf HIFIEC00.IMG
```
