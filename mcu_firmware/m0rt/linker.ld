/* Linker script: RK3506 Cortex-M0 TCM @ 0xFFF84000 (32 KiB).
 * The vector table must be the first thing in the image: the
 * rk3506-rproc driver starts the core at the TCM base address. */

ENTRY(Reset_Handler)

MEMORY
{
	TCM (rwx) : ORIGIN = 0xFFF84000, LENGTH = 32K
}

SECTIONS
{
	.isr_vector :
	{
		KEEP(*(.isr_vector))
	} > TCM

	.text :
	{
		*(.text*)
		*(.rodata*)
	} > TCM

	. = ALIGN(4);
	.data :
	{
		*(.data*)
	} > TCM

	. = ALIGN(4);
	__bss_start__ = .;
	.bss (NOLOAD) :
	{
		*(.bss*)
		*(COMMON)
	} > TCM
	. = ALIGN(4);
	__bss_end__ = .;

	_estack = ORIGIN(TCM) + LENGTH(TCM);
}
