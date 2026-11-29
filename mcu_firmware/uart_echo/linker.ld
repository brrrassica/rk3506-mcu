/* Linker script: RK3506 Cortex-M0 TCM, 32 KiB.
 * IMPORTANT: addresses are TCM-relative (origin 0) — from the M0's
 * perspective the TCM is mapped at address 0 (Rockchip "map 0 to sram /
 * TCM mode" SIP flow); the A7 side sees the same SRAM at 0xFFF84000.
 * The rk3506-rproc loader translates 0-relative ELF addresses
 * (da_to_va: da + len <= 0x8000), and starts the core at the TCM base,
 * so the vector table must still be the first thing in the image. */

ENTRY(Reset_Handler)

MEMORY
{
	TCM (rwx) : ORIGIN = 0x00000000, LENGTH = 32K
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
