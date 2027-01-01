/* Rockchip RKnanoD Core 0 map. Code at 0x03050000. The IDB loader reads the
 * vector table at the start of data (0x03004000) and sets SP from it. The stack
 * grows down through the 16 KiB below that address. Data and BSS end before
 * 0x0304A000, where the loader runs while it clears BSS. */
ENTRY(Reset_Handler)

MEMORY
{
  CODE (rx)  : ORIGIN = 0x03050000, LENGTH = 0x30000
  RAM  (rwx) : ORIGIN = 0x03004000, LENGTH = 0x46000
}

_estack = 0x03004000;

SECTIONS
{
  .text : {
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
  } > CODE

  .data : {
    _sdata = .;
    KEEP(*(.vectors))
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > CODE
  _sidata = LOADADDR(.data);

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
