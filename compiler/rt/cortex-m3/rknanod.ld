/* Rockchip RKnanoD Core 0 map. Code at 0x03050000; data RAM 0x03004000-0x0304C000.
 * High RAM 0x0307A000-0x0309EFFF and Core 1 RAM 0x01000000-0x0105FFFF stay reserved. */
ENTRY(Reset_Handler)

MEMORY
{
  CODE (rx)  : ORIGIN = 0x03050000, LENGTH = 0x30000
  RAM  (rwx) : ORIGIN = 0x03004000, LENGTH = 0x48000
}

_estack = 0x0304C000;

SECTIONS
{
  .vectors : {
    KEEP(*(.vectors))
  } > RAM

  .text : {
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
    _sidata = .;
  } > CODE

  .data : AT (_sidata) {
    _sdata = .;
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } > RAM

  .bss (NOLOAD) : {
    _sbss = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
  } > RAM

  .heap (NOLOAD) : {
    . = ALIGN(16);
    __blood_cm3_heap_base = .;
    . = 0x0304A000;
    __blood_cm3_heap_end = .;
  } > RAM

  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) }
}
