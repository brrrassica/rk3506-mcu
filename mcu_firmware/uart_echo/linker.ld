/* Same TCM layout as shmem_ping: vector table first @ 0xFFF84000. */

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
