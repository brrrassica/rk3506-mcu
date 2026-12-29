/* Bare-metal RK3506 Cortex-M0: UART4 echo firmware (no HAL, no VIHAL).
 *
 * Boots from TCM @ 0xFFF84000 like shmem_ping; polls the DW APB UART at
 * 0xFF0E0000 (reg-shift=2) and echoes bytes back.  Clocks SCLK_UART4 /
 * PCLK_UART4 are kept enabled by the Linux side (clocks list of the
 * mcu@fff84000 DT node, rk3506-rproc driver enables them in bulk).
 *
 * The UART pads must be muxed to UART4 by whoever wires them: either the
 * RMIO crossbar (GRF_PMU 0xff910000, offsets 0x80 + 4*rm_io for bank0)
 * programmed here via the shmem contract, or pre-muxed by the bootloader.
 * To stay flexible the firmware takes its config from the shared window:
 *
 *   0x100  u32 uart magic 0x55415231 ("UAR1") — set by Linux to commit
 *   0x104  u32 sclk_hz  (default 24 MHz if 0 or unchanged)
 *   0x108  u32 baud     (default 115200)
 *   0x10C  u32 rmio_tx  (RMIO pad index for TX, 0xFF = none)
 *   0x110  u32 rmio_rx  (RMIO pad index for RX, 0xFF = none)
 *   0x114  u32 echo_count (incremented per echoed byte)
 *
 * Linux flow: insmod rk3506_rproc.ko; then
 *   m0shmem-ctl poke 0x104 24000000   # sclk
 *   m0shmem-ctl poke 0x108 115200     # baud
 *   m0shmem-ctl poke 0x10C 1          # rm_io pad idx for UART4_TX (m0)
 *   m0shmem-ctl poke 0x110 0          # rm_io pad idx for UART4_RX
 *   m0shmem-ctl poke 0x100 0x55415231 # commit -> firmware (re)inits UART
 *
 * DW APB UART register map (offsets << 2 because reg-shift = 2):
 *   0x00 RBR/THR/DLL, 0x04 IER/DLH, 0x08 IIR/FCR, 0x0C LCR,
 *   0x10 MCR, 0x14 LSR, 0x18 MSR, 0x1C SCR
 * LSR bits: DR=0x01, THRE=0x20.
 */

#include <stdint.h>
#include <stddef.h>
#include "../shmem_layout.h"

#define UART4_BASE	0xFF0E0000u
#define RMIO_GRF_PMU	0xFF910000u	/* crossbar regs: 0x80 + 4*pad (bank0) */
#define RMIO_FUNC_UART4_TX 9		/* RMIO function index (TRM table 1-9) */
#define RMIO_FUNC_UART4_RX 10
#define RMIO_FUNC_RMIO	7		/* iomux "route RMIO" value */

#define UART_RBR	0x00
#define UART_THR	0x00
#define UART_DLL	0x00
#define UART_DLH	0x04
#define UART_LCR	0x0C
#define UART_LSR	0x14
#define LSR_DR		0x01
#define LSR_THRE	0x20

#define FW_VERSION	1u
#define REG(off)	(*(volatile uint32_t *)(UART4_BASE + ((off) << 2)))

struct shmem {
	volatile uint32_t magic;	/* 0x00: "HSM0" */
	volatile uint32_t fw_version;	/* 0x04 */
	volatile uint32_t _pad0[62];	/* 0x08..0xFC: shmem_ping area, unused */
	/* uart config block */
	volatile uint32_t uart_magic;	/* 0x100 */
	volatile uint32_t sclk_hz;	/* 0x104 */
	volatile uint32_t baud;		/* 0x108 */
	volatile uint32_t rmio_tx;	/* 0x10C */
	volatile uint32_t rmio_rx;	/* 0x110 */
	volatile uint32_t echo_count;	/* 0x114 */
};

#define SHMEM	(*(struct shmem *)SHMEM_BASE)
#define RMIO(pad) (*(volatile uint32_t *)(RMIO_GRF_PMU + 0x80 + 4u * (pad)))

/* layout contract enforcement */
_Static_assert(offsetof(struct shmem, magic) == OFF_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, fw_version) == OFF_FW_VERSION, "layout");
_Static_assert(offsetof(struct shmem, uart_magic) == OFF_UART_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, sclk_hz) == OFF_UART_SCLK_HZ, "layout");
_Static_assert(offsetof(struct shmem, baud) == OFF_UART_BAUD, "layout");
_Static_assert(offsetof(struct shmem, rmio_tx) == OFF_UART_RMIOTX, "layout");
_Static_assert(offsetof(struct shmem, rmio_rx) == OFF_UART_RMIORX, "layout");
_Static_assert(offsetof(struct shmem, echo_count) == OFF_UART_ECHO_COUNT, "layout");

extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t _estack;

void Reset_Handler(void);
int main(void);

void Reset_Handler(void)
{
	uint32_t *p = &__bss_start__;
	while (p < &__bss_end__)
		*p++ = 0;
	main();
	while (1)
		;
}

__attribute__((section(".isr_vector"), used))
const void *vector_table[] = {
	(void *)&_estack,
	(void *)Reset_Handler,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

static void uart_init(void)
{
	uint32_t sclk = SHMEM.sclk_hz ? SHMEM.sclk_hz : 24000000u;
	uint32_t baud = SHMEM.baud ? SHMEM.baud : 115200u;
	uint32_t div;

	/* 16u * baud must not wrap: a zero divisor faults the divide below */
	if (baud > UINT32_MAX / 16u)
		baud = 115200u;
	div = (sclk + 8u * baud) / (16u * baud); /* round to nearest */

	/* a zero divisor (baud near sclk/16) is invalid on the DW APB
	 * UART: clamp so the port stays clocked */
	if (div == 0u)
		div = 1u;

	/* optional RMIO crossbar routing: route the UART4 function onto the
	 * requested rm_io pads (GRF write convention: [31:16] write-enable,
	 * [15:0] data — set func, then force iomux to the RMIO value) */
	if (SHMEM.rmio_tx != 0xFFu) {
		uint32_t pad = SHMEM.rmio_tx & 0xFFFFu;

		/* reject pads outside the bank0 rm_io range: the pad
		 * index scales the register address (0x80 + 4*pad) */
		if (pad <= 0x1Fu)
			RMIO(pad) = 0x7F0000u | RMIO_FUNC_UART4_TX;
	}
	if (SHMEM.rmio_rx != 0xFFu) {
		uint32_t pad = SHMEM.rmio_rx & 0xFFFFu;

		if (pad <= 0x1Fu)
			RMIO(pad) = 0x7F0000u | RMIO_FUNC_UART4_RX;
	}

	(void)REG(UART_RBR);		/* clear RX */
	REG(UART_LCR) = 0x83u;		/* 8N1 + DLAB */
	REG(UART_DLL) = div & 0xFFu;
	REG(UART_DLH) = (div >> 8) & 0xFFu;
	REG(UART_LCR) = 0x03u;		/* 8N1, DLAB off */
}

static void uart_putc(uint8_t c)
{
	while (!(REG(UART_LSR) & LSR_THRE))
		;
	REG(UART_THR) = c;
}

int main(void)
{
	uint32_t last_uart_magic = 0;

	SHMEM.magic = SHMEM_MAGIC;
	SHMEM.fw_version = FW_VERSION;

	while (1) {
		/* re-init only when Linux commits a new config */
		if (SHMEM.uart_magic != last_uart_magic) {
			uart_init();
			last_uart_magic = SHMEM.uart_magic;
			SHMEM.echo_count = 0;
			uart_putc('U');
			uart_putc('A');
			uart_putc('R');
			uart_putc('T');
			uart_putc('4');
			uart_putc('\r');
			uart_putc('\n');
		}

		if (REG(UART_LSR) & LSR_DR) {
			uint8_t c = REG(UART_RBR);
			uart_putc(c);
			SHMEM.echo_count++;
		}
	}
}
