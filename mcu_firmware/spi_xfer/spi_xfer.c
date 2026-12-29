/* Bare-metal RK3506 Cortex-M0: SPI1 master firmware (no HAL, no VIHAL).
 *
 * DW SSI controller ("rockchip,rk3066-spi" compatible) at 0xFF130000,
 * 2 chip-selects.  Linux drives transfers through the shared window:
 * it writes a config + payload, commits via a magic, and the M0 runs
 * one full-duplex SPI transfer and publishes the RX bytes + completion.
 *
 * Shared window contract (offsets 0x140..):
 *   0x140  u32  magic 0x53505831 ("SPX1") — change to commit a transfer
 *   0x144  u32  cs        (0 or 1 -> SER bit)
 *   0x148  u32  bauddiv   (BAUDR register: divider of CLK_SPI1; even, >= 2)
 *   0x14C  u32  mode      (bits: bit0 CPHA, bit1 CPOL; 0..3)
 *   0x150  u32  len       (transfer length in bytes, 1..64)
 *   0x154  u32  status    (0x00 ok, 0x01 timeout, 0xFF busy/init)
 *   0x158  u32  xfer_count (completed transfers)
 *   0x180  64B  TX buffer  (written by Linux)
 *   0x1C0  64B  RX buffer  (filled by M0)
 *
 * RMIO crossbar routing (TRM function table): SPI1_CLK=72, MOSI=73,
 * MISO=74, CSN0=75, CSN1=76.  Pads are set from config only when their
 * rm_io index is given (0xFF = leave pads alone).
 *   0x15C.. use 0x160 rmio_clk, 0x164 rmio_mosi, 0x168 rmio_miso,
 *   0x16C rmio_csn  (u32 each)
 *
 * NOTE: the SPI1 clocks (CLK_SPI1/PCLK_SPI1) must be in the mcu@fff84000
 * clocks list so Linux keeps them ungated (rk3506-rproc bulk-enables
 * them); the pads must physically reach the header/SPI device.
 *
 * DW SSI registers (offsets, 32-bit):
 *   CTRLR0 0x00, SSIENR 0x08, SER 0x10, BAUDR 0x14,
 *   TXFLR 0x20, RXFLR 0x24, SR 0x28, IMR 0x2C, DR 0x60
 * CTRLR0 (rk3066 layout): DFS[1:0]=0 (8-bit), CFS[3:2]=0,
 *   SCPH bit6, SCPOL bit7, TMOD[9:8]: 0 = TX&RX duplex.
 * SR: bit0 BUSY, bit1 TFNF, bit3 RFNE.
 */

#include <stdint.h>
#include <stddef.h>
#include "../shmem_layout.h"

#define SPI1_BASE	0xFF130000u
#define FIFO_DEPTH	32u		/* DW SSI tx/rx FIFO; safe minimum */
#define TIMEOUT		1000000u	/* busy loops per wait stage */

#define SPI_CTRLR0	0x00
#define SPI_SSIENR	0x08
#define SPI_SER		0x10
#define SPI_BAUDR	0x14
#define SPI_TXFLR	0x20
#define SPI_RXFLR	0x24
#define SPI_SR		0x28
#define SPI_IMR		0x2C
#define SPI_DR		0x60

#define SR_TFNF		0x02u
#define SR_RFNE		0x08u
#define SR_BUSY		0x01u

#define REG(off)	(*(volatile uint32_t *)(SPI1_BASE + (off)))

struct shmem {
	volatile uint32_t magic;		/* 0x00 "HSM0" */
	volatile uint32_t fw_version;		/* 0x04 */
	volatile uint32_t _pad0[62];		/* 0x08..0xFC: config blocks, unused */
	volatile uint32_t uart_magic;		/* 0x100 (unused here) */
	volatile uint32_t _pad1[0x3C / 4];	/* 0x104..0x13C */
	volatile uint32_t spi_magic;		/* 0x140 */
	volatile uint32_t cs;			/* 0x144 */
	volatile uint32_t bauddiv;		/* 0x148 */
	volatile uint32_t mode;			/* 0x14C */
	volatile uint32_t len;			/* 0x150 */
	volatile uint32_t status;		/* 0x154 */
	volatile uint32_t xfer_count;		/* 0x158 */
	volatile uint32_t _pad2;		/* 0x15C */
	volatile uint32_t rmio_clk;		/* 0x160 */
	volatile uint32_t rmio_mosi;		/* 0x164 */
	volatile uint32_t rmio_miso;		/* 0x168 */
	volatile uint32_t rmio_csn;		/* 0x16C */
	volatile uint8_t  _pad3[0x180 - 0x170];	/* 0x170..0x17F */
	volatile uint8_t  tx[XFER_MAX];		/* 0x180 */
	volatile uint8_t  rx[XFER_MAX];		/* 0x1C0 */
};

/* linker: shmem struct spans 0x00..0x200; assert at build time below */
#define SHMEM	(*(struct shmem *)SHMEM_BASE)
#define RMIO(pad) (*(volatile uint32_t *)(0xFF910000u + 0x80u + 4u * (pad)))

/* layout contract enforcement */
_Static_assert(offsetof(struct shmem, magic) == OFF_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, fw_version) == OFF_FW_VERSION, "layout");
_Static_assert(offsetof(struct shmem, spi_magic) == OFF_SPI_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, cs) == OFF_SPI_CS, "layout");
_Static_assert(offsetof(struct shmem, bauddiv) == OFF_SPI_BAUDDIV, "layout");
_Static_assert(offsetof(struct shmem, mode) == OFF_SPI_MODE, "layout");
_Static_assert(offsetof(struct shmem, len) == OFF_SPI_LEN, "layout");
_Static_assert(offsetof(struct shmem, status) == OFF_SPI_STATUS, "layout");
_Static_assert(offsetof(struct shmem, xfer_count) == OFF_SPI_XFER_COUNT, "layout");
_Static_assert(offsetof(struct shmem, rmio_clk) == OFF_SPI_RMIO_CLK, "layout");
_Static_assert(offsetof(struct shmem, rmio_mosi) == OFF_SPI_RMIO_MOSI, "layout");
_Static_assert(offsetof(struct shmem, rmio_miso) == OFF_SPI_RMIO_MISO, "layout");
_Static_assert(offsetof(struct shmem, rmio_csn) == OFF_SPI_RMIO_CSN, "layout");
_Static_assert(offsetof(struct shmem, tx) == OFF_SPI_TX, "layout");
_Static_assert(offsetof(struct shmem, rx) == OFF_SPI_RX, "layout");

#define RMIO_SPI1_CLK	72u
#define RMIO_SPI1_MOSI	73u
#define RMIO_SPI1_MISO	74u
#define RMIO_SPI1_CSN0	75u
#define RMIO_SPI1_CSN1	76u

#define FW_VERSION	1u

extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t _estack;

void Reset_Handler(void);
int main(void);

__attribute__((section(".isr_vector"), used))
const void *vector_table[] = {
	(void *)&_estack,
	(void *)Reset_Handler,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

void Reset_Handler(void)
{
	uint32_t *p = &__bss_start__;
	while (p < &__bss_end__)
		*p++ = 0;
	main();
	while (1)
		;
}

static void rmio_route(uint32_t pad, uint32_t func)
{
	/* GRF write convention: [31:16] write-enable bits, [15:0] data */
	/* pad indexes come from the shared window: reject anything
	 * outside the bank0 rm_io range instead of turning it into a
	 * wild 0x80 + 4*pad register address */
	if (pad > 0x1Fu)
		return;
	RMIO(pad) = 0x7F0000u | func;
}

static uint32_t spi_xfer(void)
{
	uint32_t len = SHMEM.len;
	uint32_t cs = SHMEM.cs & 1u;		/* 0..1: 2 CSNs only */
	uint32_t bauddiv;
	uint32_t n, wait, rx = 0;

	if (len == 0 || len > XFER_MAX)
		return 1;

	/* pads */
	if (SHMEM.rmio_clk  != 0xFFu) rmio_route(SHMEM.rmio_clk,  RMIO_SPI1_CLK);
	if (SHMEM.rmio_mosi != 0xFFu) rmio_route(SHMEM.rmio_mosi, RMIO_SPI1_MOSI);
	if (SHMEM.rmio_miso != 0xFFu) rmio_route(SHMEM.rmio_miso, RMIO_SPI1_MISO);
	if (SHMEM.rmio_csn  != 0xFFu) rmio_route(SHMEM.rmio_csn,
			cs ? RMIO_SPI1_CSN1 : RMIO_SPI1_CSN0);

	REG(SPI_SSIENR) = 0;			/* disable to program */

	REG(SPI_CTRLR0) = ((SHMEM.mode & 1u) << 6)	/* SCPH */
			| (((SHMEM.mode >> 1) & 1u) << 7)	/* SCPOL */
			| (0x0u << 8);			/* TMOD = TX&RX */
	REG(SPI_IMR)   = 0;			/* polling, no IRQs */
	bauddiv = SHMEM.bauddiv & ~1u;		/* contract: even, >= 2 */
	REG(SPI_BAUDR) = bauddiv >= 2u ? bauddiv : 2u;
	REG(SPI_SER)   = 1u << cs;
	REG(SPI_SSIENR)= 1;

	for (n = 0; n < len; n++) {
		wait = TIMEOUT;
		while (!(REG(SPI_SR) & SR_TFNF))
			if (--wait == 0u)
				goto timeout;
		REG(SPI_DR) = SHMEM.tx[n];
		/* TMOD = TX&RX: every pushed frame lands one RX frame and
		 * the RX FIFO is only FIFO_DEPTH deep, so drain as we fill
		 * or transfers longer than FIFO_DEPTH overflow it */
		while (REG(SPI_SR) & SR_RFNE) {
			if (rx < len)
				SHMEM.rx[rx] = (uint8_t)REG(SPI_DR);
			else
				(void)REG(SPI_DR);
			rx++;
		}
	}

	/* wait until the last frame is fully shifted out */
	wait = TIMEOUT;
	while (REG(SPI_SR) & SR_BUSY)
		if (--wait == 0u)
			goto timeout;

	/* frames still in flight after the last TX push */
	while (rx < len) {
		wait = TIMEOUT;
		while (!(REG(SPI_SR) & SR_RFNE))
			if (--wait == 0u)
				goto timeout;
		SHMEM.rx[rx++] = (uint8_t)REG(SPI_DR);
	}

	REG(SPI_SSIENR) = 0;
	return 0;

timeout:
	REG(SPI_SSIENR) = 0;
	/* drain RX fifo so the next transfer starts clean */
	while (REG(SPI_SR) & SR_RFNE)
		(void)REG(SPI_DR);
	return 1;
}

int main(void)
{
	uint32_t last_magic = 0;

	SHMEM.magic = SHMEM_MAGIC;
	SHMEM.fw_version = FW_VERSION;
	SHMEM.status = 0xFFu;

	while (1) {
		if (SHMEM.spi_magic != last_magic) {
			last_magic = SHMEM.spi_magic;
			SHMEM.status = spi_xfer();
			SHMEM.xfer_count++;
		}
	}
}
