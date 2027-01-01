# Cortex-M3 hello

Freestanding Blood program for `--target cortex-m3`. The runtime prints
`blood cortex-m3 ok` on the QEMU MPS2 AN385 UART and exits.

Build a compiler that knows the target, then:

```sh
blood build --dev blood.drive.main -o /tmp/blood-new
cd examples/cortex-m3
/tmp/blood-new build --target cortex-m3 -o /tmp/cm3-hello
llvm-nm /tmp/cm3-hello
wc -c /tmp/cm3-hello /tmp/cm3-hello.bin
qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic -semihosting -kernel /tmp/cm3-hello
```

Expected QEMU output: `blood cortex-m3 ok`
