# Cortex-M3 arithmetic proof

QEMU program for `--target cortex-m3`. It checks soft-float add, mul, and div,
unsigned and signed 64-bit divide and remainder, and a monotonic SysTick clock
across a 24-bit wrap. The assumed tick rate is 25 MHz.

```sh
blood build --dev blood.drive.main -o /tmp/blood-new
cd examples/cortex-m3-arith
/tmp/blood-new build --target cortex-m3 -o /tmp/cm3-arith
qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic -semihosting -kernel /tmp/cm3-arith
```

Expected output:

```text
blood cortex-m3 ok
float add mul div ok
div64 unsigned signed ok
clock monotonic wrap ok
```
