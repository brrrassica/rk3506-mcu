/* Bare-metal RK3506 Cortex-M0: m0rt - combined firmware.
 *
 * Merges shmem_ping + uart_echo + spi_xfer into one image: all three
 * services use disjoint shared-window regions and peripherals, and all
 * are polling-based, so a single cooperative main loop runs them:
 *
 *   - header block: alive/uptime (SysTick) + ping/pong protocol
 *   - UART4 echo   (config block at 0x100, re-init on magic commit)
 *   - SPI1 master  (config block at 0x140, transfer on magic commit)
 *
 * Layout contract: ../shmem_layout.h, enforced by _Static_assert below.
 * Linux side: package/utils/m0shmem-ctl (rk-3506-openwrt-7.1).
 */

#include <stdint.h>
#include <stddef.h>
#include "../shmem_layout.h"

#define UART4_BASE	0xFF0E0000u
#define SPI1_BASE	0xFF130000u
#define RMIO_GRF_PMU	0xFF910000u	/* crossbar regs: 0x80 + 4*pad (bank0) */

/* DW APB UART (reg-shift = 2) */
#define UART_RBR	0x00
#define UART_THR	0x00
#define UART_DLL	0x00
#define UART_DLH	0x04
#define UART_LCR	0x0C
#define UART_LSR	0x14
#define LSR_DR		0x01
#define LSR_THRE	0x20

/* DW SSI */
#define SPI_CTRLR0	0x00
#define SPI_SSIENR	0x08
#define SPI_SER		0x10
#define SPI_BAUDR	0x14
#define SPI_SR		0x28
#define SPI_IMR		0x2C
#define SPI_DR		0x60
#define SR_TFNF		0x02u
#define SR_RFNE		0x08u
#define SR_BUSY		0x01u
#define FIFO_DEPTH	32u
#define SPI_TIMEOUT	1000000u
#define UART_TIMEOUT	1000000u

#define RMIO_FUNC_UART4_TX 9
#define RMIO_FUNC_UART4_RX 10
#define RMIO_SPI1_CLK	72u
#define RMIO_SPI1_MOSI	73u
#define RMIO_SPI1_MISO	74u
#define RMIO_SPI1_CSN0	75u
#define RMIO_SPI1_CSN1	76u

#define FW_VERSION	7u

/* SysTick: 2^24 core clocks per wrap */
#define SYST_CSR	(*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR	(*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR	(*(volatile uint32_t *)0xE000E018u)

struct shmem {
	/* header block */
	volatile uint32_t magic;		/* OFF_MAGIC */
	volatile uint32_t fw_version;		/* OFF_FW_VERSION */
	volatile uint32_t ping_seq;		/* OFF_PING_SEQ */
	volatile uint32_t pong_count;		/* OFF_PONG_COUNT */
	volatile uint32_t alive;		/* OFF_ALIVE */
	volatile uint32_t last_seq;		/* OFF_LAST_SEQ */
	volatile uint32_t uptime_ticks;		/* OFF_UPTIME_TICKS */
	volatile uint8_t  _pad0[0x40 - 0x1C];
	volatile uint8_t  req[PAYLOAD_LEN];	/* OFF_REQ_PAYLOAD */
	volatile uint8_t  echo[PAYLOAD_LEN];	/* OFF_ECHO_PAYLOAD */
	/* uart block */
	volatile uint8_t  _pad1[0x100 - 0xC0];
	volatile uint32_t uart_magic;		/* OFF_UART_MAGIC */
	volatile uint32_t uart_sclk;		/* OFF_UART_SCLK_HZ */
	volatile uint32_t uart_baud;		/* OFF_UART_BAUD */
	volatile uint32_t uart_rmio_tx;		/* OFF_UART_RMIOTX */
	volatile uint32_t uart_rmio_rx;		/* OFF_UART_RMIORX */
	volatile uint32_t uart_echo_count;	/* OFF_UART_ECHO_COUNT */
	/* spi block */
	volatile uint8_t  _pad2[0x140 - 0x118];
	volatile uint32_t spi_magic;		/* OFF_SPI_MAGIC */
	volatile uint32_t spi_cs;		/* OFF_SPI_CS */
	volatile uint32_t spi_bauddiv;		/* OFF_SPI_BAUDDIV */
	volatile uint32_t spi_mode;		/* OFF_SPI_MODE */
	volatile uint32_t spi_len;		/* OFF_SPI_LEN */
	volatile uint32_t spi_status;		/* OFF_SPI_STATUS */
	volatile uint32_t spi_xfer_count;	/* OFF_SPI_XFER_COUNT */
	volatile uint32_t _pad3;		/* 0x15C */
	volatile uint32_t spi_rmio_clk;		/* OFF_SPI_RMIO_CLK */
	volatile uint32_t spi_rmio_mosi;	/* OFF_SPI_RMIO_MOSI */
	volatile uint32_t spi_rmio_miso;	/* OFF_SPI_RMIO_MISO */
	volatile uint32_t spi_rmio_csn;		/* OFF_SPI_RMIO_CSN */
	volatile uint8_t  _pad4[0x180 - 0x170];
	volatile uint8_t  spi_tx[XFER_MAX];	/* OFF_SPI_TX */
	volatile uint8_t  spi_rx[XFER_MAX];	/* OFF_SPI_RX */
	/* doorbell block */
	volatile uint8_t  _pad5[0x200 - 0x200];	/* rx ends exactly at 0x200 */
	volatile uint32_t db_magic;		/* OFF_DB_MAGIC */
	volatile uint32_t db_gpio_base;		/* OFF_DB_GPIO_BASE */
	volatile uint32_t db_pin;		/* OFF_DB_PIN */
	volatile uint32_t db_active_high;	/* OFF_DB_ACTIVE_HIGH */
	volatile uint32_t db_ring_count;	/* OFF_DB_RING_COUNT */

	/* mailbox RX block */
	volatile uint32_t mbox_magic;		/* OFF_MBOX_MAGIC */
	volatile uint32_t mbox_base;		/* OFF_MBOX_BASE */
	volatile uint32_t mbox_rx_cmd;		/* OFF_MBOX_RX_CMD */
	volatile uint32_t mbox_rx_data;		/* OFF_MBOX_RX_DATA */
	volatile uint32_t mbox_rx_count;	/* OFF_MBOX_RX_COUNT */
	volatile uint32_t mbox_tx_cmd;		/* OFF_MBOX_TX_CMD */
	volatile uint32_t mbox_tx_data;		/* OFF_MBOX_TX_DATA */
	volatile uint32_t mbox_tx_seq;		/* OFF_MBOX_TX_SEQ */
	volatile uint32_t mbox_tx_count;	/* OFF_MBOX_TX_COUNT */
};

#define SHMEM	(*(struct shmem *)SHMEM_BASE)
#define RMIO(pad) (*(volatile uint32_t *)(RMIO_GRF_PMU + 0x80 + 4u * (pad)))
#define UART(off) (*(volatile uint32_t *)(UART4_BASE + ((off) << 2)))
#define SPI(off)  (*(volatile uint32_t *)(SPI1_BASE + (off)))

/* layout contract enforcement */
_Static_assert(offsetof(struct shmem, magic) == OFF_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, fw_version) == OFF_FW_VERSION, "layout");
_Static_assert(offsetof(struct shmem, ping_seq) == OFF_PING_SEQ, "layout");
_Static_assert(offsetof(struct shmem, pong_count) == OFF_PONG_COUNT, "layout");
_Static_assert(offsetof(struct shmem, alive) == OFF_ALIVE, "layout");
_Static_assert(offsetof(struct shmem, last_seq) == OFF_LAST_SEQ, "layout");
_Static_assert(offsetof(struct shmem, uptime_ticks) == OFF_UPTIME_TICKS, "layout");
_Static_assert(offsetof(struct shmem, req) == OFF_REQ_PAYLOAD, "layout");
_Static_assert(offsetof(struct shmem, echo) == OFF_ECHO_PAYLOAD, "layout");
_Static_assert(offsetof(struct shmem, uart_magic) == OFF_UART_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, uart_sclk) == OFF_UART_SCLK_HZ, "layout");
_Static_assert(offsetof(struct shmem, uart_baud) == OFF_UART_BAUD, "layout");
_Static_assert(offsetof(struct shmem, uart_rmio_tx) == OFF_UART_RMIOTX, "layout");
_Static_assert(offsetof(struct shmem, uart_rmio_rx) == OFF_UART_RMIORX, "layout");
_Static_assert(offsetof(struct shmem, uart_echo_count) == OFF_UART_ECHO_COUNT, "layout");
_Static_assert(offsetof(struct shmem, spi_magic) == OFF_SPI_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, spi_cs) == OFF_SPI_CS, "layout");
_Static_assert(offsetof(struct shmem, spi_bauddiv) == OFF_SPI_BAUDDIV, "layout");
_Static_assert(offsetof(struct shmem, spi_mode) == OFF_SPI_MODE, "layout");
_Static_assert(offsetof(struct shmem, spi_len) == OFF_SPI_LEN, "layout");
_Static_assert(offsetof(struct shmem, spi_status) == OFF_SPI_STATUS, "layout");
_Static_assert(offsetof(struct shmem, spi_xfer_count) == OFF_SPI_XFER_COUNT, "layout");
_Static_assert(offsetof(struct shmem, spi_rmio_clk) == OFF_SPI_RMIO_CLK, "layout");
_Static_assert(offsetof(struct shmem, spi_rmio_mosi) == OFF_SPI_RMIO_MOSI, "layout");
_Static_assert(offsetof(struct shmem, spi_rmio_miso) == OFF_SPI_RMIO_MISO, "layout");
_Static_assert(offsetof(struct shmem, spi_rmio_csn) == OFF_SPI_RMIO_CSN, "layout");
_Static_assert(offsetof(struct shmem, spi_tx) == OFF_SPI_TX, "layout");
_Static_assert(offsetof(struct shmem, spi_rx) == OFF_SPI_RX, "layout");
_Static_assert(offsetof(struct shmem, db_magic) == OFF_DB_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, db_gpio_base) == OFF_DB_GPIO_BASE, "layout");
_Static_assert(offsetof(struct shmem, db_pin) == OFF_DB_PIN, "layout");
_Static_assert(offsetof(struct shmem, db_active_high) == OFF_DB_ACTIVE_HIGH, "layout");
_Static_assert(offsetof(struct shmem, db_ring_count) == OFF_DB_RING_COUNT, "layout");
_Static_assert(offsetof(struct shmem, mbox_magic) == OFF_MBOX_MAGIC, "layout");
_Static_assert(offsetof(struct shmem, mbox_base) == OFF_MBOX_BASE, "layout");
_Static_assert(offsetof(struct shmem, mbox_rx_cmd) == OFF_MBOX_RX_CMD, "layout");
_Static_assert(offsetof(struct shmem, mbox_rx_data) == OFF_MBOX_RX_DATA, "layout");
_Static_assert(offsetof(struct shmem, mbox_rx_count) == OFF_MBOX_RX_COUNT, "layout");
_Static_assert(offsetof(struct shmem, mbox_tx_cmd) == OFF_MBOX_TX_CMD, "layout");
_Static_assert(offsetof(struct shmem, mbox_tx_data) == OFF_MBOX_TX_DATA, "layout");
_Static_assert(offsetof(struct shmem, mbox_tx_seq) == OFF_MBOX_TX_SEQ, "layout");
_Static_assert(offsetof(struct shmem, mbox_tx_count) == OFF_MBOX_TX_COUNT, "layout");

extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t _estack;

void Reset_Handler(void);
void SysTick_Handler(void);
void Mailbox0_Handler(void);
int main(void);
static void db_config(void);
static void db_pulse(void);
static void mbox_rx_process(void);
static void mbox_service(void);
static inline uint32_t irq_lock(void);
static inline void irq_unlock(uint32_t primask);

volatile uint32_t g_ticks;

__attribute__((section(".isr_vector"), used))
const void *vector_table[] = {
	(void *)&_estack,
	(void *)Reset_Handler,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,	/* exceptions 2..14 */
	(void *)SysTick_Handler,	/* exception 15: SysTick */
	/* external IRQs start here; MBOX_M0_IRQ = 22 (MAILBOX_8MUX1) */
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,	/* 16..27 */
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0,		/* 28..37 */
	(void *)Mailbox0_Handler,		/* 16 + 22 = 38 */
};

void SysTick_Handler(void)
{
	g_ticks++;
}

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
	/* pad indexes come from the shared window: reject anything
	 * outside the bank0 rm_io range instead of turning it into a
	 * wild 0x80 + 4*pad register address */
	if (pad > 0x1Fu)
		return;
	RMIO(pad) = 0x7F0000u | func;
}

/* ---- UART4 echo ---- */

/* pace every write on THRE like uart_echo.c: without a FIFO the
 * holding register is overwritten by back-to-back THR stores.  Bound
 * the wait like the SPI paths: if THRE never sets (gated clock,
 * rerouted pads, bad divisor) skip the character instead of spinning
 * forever, so the shared main loop keeps servicing ping/SPI/mailbox. */
static void uart_putc(uint8_t c)
{
	uint32_t wait = UART_TIMEOUT;

	while (!(UART(UART_LSR) & LSR_THRE))
		if (--wait == 0u)
			return;
	UART(UART_THR) = c;
}

static void uart_init(void)
{
	uint32_t sclk = SHMEM.uart_sclk ? SHMEM.uart_sclk : 24000000u;
	uint32_t baud = SHMEM.uart_baud ? SHMEM.uart_baud : 115200u;

	/* 16u * baud must not wrap: a zero period would hang the
	 * subtraction loop below (and the main loop with it) */
	if (baud > UINT32_MAX / 16u)
		baud = 115200u;

	/* divisor = round(sclk / (16*baud)), no division (keeps the image
	 * free of libgcc, which is built for ARMv7 and unsafe on the M0) */
	uint32_t period = 16u * baud;
	uint32_t rem = sclk + (period >> 1);
	uint32_t div = 0;
	while (rem >= period) {
		rem -= period;
		div++;
	}

	/* a zero divisor (baud near sclk/16) is invalid on the DW APB
	 * UART: clamp so the port stays clocked */
	if (div == 0u)
		div = 1u;

	if (SHMEM.uart_rmio_tx != 0xFFu)
		rmio_route(SHMEM.uart_rmio_tx & 0xFFFFu, RMIO_FUNC_UART4_TX);
	if (SHMEM.uart_rmio_rx != 0xFFu)
		rmio_route(SHMEM.uart_rmio_rx & 0xFFFFu, RMIO_FUNC_UART4_RX);

	(void)UART(UART_RBR);
	UART(UART_LCR) = 0x83u;
	UART(UART_DLL) = div & 0xFFu;
	UART(UART_DLH) = (div >> 8) & 0xFFu;
	UART(UART_LCR) = 0x03u;

	uart_putc('U');
	uart_putc('A');
	uart_putc('R');
	uart_putc('T');
	uart_putc('4');
	uart_putc('\r');
	uart_putc('\n');
}

static void uart_service(void)
{
	static uint32_t last_magic;

	if (SHMEM.uart_magic != last_magic) {
		last_magic = SHMEM.uart_magic;
		uart_init();
		SHMEM.uart_echo_count = 0;
	}
	while (UART(UART_LSR) & LSR_DR) {
		uint8_t c = UART(UART_RBR);

		uart_putc(c);
		SHMEM.uart_echo_count++;
	}
}

/* ---- SPI1 master ---- */

static uint32_t spi_xfer(void)
{
	uint32_t len = SHMEM.spi_len;
	uint32_t cs = SHMEM.spi_cs & 1u;	/* 0..1: 2 CSNs only */
	uint32_t bauddiv;
	uint32_t n, wait, rx = 0;

	if (len == 0 || len > XFER_MAX)
		return 1;

	if (SHMEM.spi_rmio_clk  != 0xFFu) rmio_route(SHMEM.spi_rmio_clk,  RMIO_SPI1_CLK);
	if (SHMEM.spi_rmio_mosi != 0xFFu) rmio_route(SHMEM.spi_rmio_mosi, RMIO_SPI1_MOSI);
	if (SHMEM.spi_rmio_miso != 0xFFu) rmio_route(SHMEM.spi_rmio_miso, RMIO_SPI1_MISO);
	if (SHMEM.spi_rmio_csn  != 0xFFu) rmio_route(SHMEM.spi_rmio_csn,
			cs ? RMIO_SPI1_CSN1 : RMIO_SPI1_CSN0);

	SPI(SPI_SSIENR) = 0;
	SPI(SPI_CTRLR0) = ((SHMEM.spi_mode & 1u) << 6)
			| (((SHMEM.spi_mode >> 1) & 1u) << 7)
			| (0x0u << 8);
	SPI(SPI_IMR) = 0;
	bauddiv = SHMEM.spi_bauddiv & ~1u;	/* contract: even, >= 2 */
	SPI(SPI_BAUDR) = bauddiv >= 2u ? bauddiv : 2u;
	SPI(SPI_SER) = 1u << cs;
	SPI(SPI_SSIENR) = 1;

	for (n = 0; n < len; n++) {
		wait = SPI_TIMEOUT;
		while (!(SPI(SPI_SR) & SR_TFNF))
			if (--wait == 0u)
				goto timeout;
		SPI(SPI_DR) = SHMEM.spi_tx[n];
		/* TMOD = TX&RX: every pushed frame lands one RX frame and
		 * the RX FIFO is only FIFO_DEPTH deep, so drain as we fill
		 * or transfers longer than FIFO_DEPTH overflow it */
		while (SPI(SPI_SR) & SR_RFNE) {
			if (rx < len)
				SHMEM.spi_rx[rx] = (uint8_t)SPI(SPI_DR);
			else
				(void)SPI(SPI_DR);
			rx++;
		}
	}
	wait = SPI_TIMEOUT;
	while (SPI(SPI_SR) & SR_BUSY)
		if (--wait == 0u)
			goto timeout;
	/* frames still in flight after the last TX push */
	while (rx < len) {
		wait = SPI_TIMEOUT;
		while (!(SPI(SPI_SR) & SR_RFNE))
			if (--wait == 0u)
				goto timeout;
		SHMEM.spi_rx[rx++] = (uint8_t)SPI(SPI_DR);
	}

	SPI(SPI_SSIENR) = 0;
	return 0;

timeout:
	SPI(SPI_SSIENR) = 0;
	while (SPI(SPI_SR) & SR_RFNE)
		(void)SPI(SPI_DR);
	return 1;
}

static void spi_service(void)
{
	static uint32_t last_magic;

	if (SHMEM.spi_magic != last_magic) {
		last_magic = SHMEM.spi_magic;
		SHMEM.spi_status = spi_xfer();
		SHMEM.spi_xfer_count++;
		db_pulse();	/* wake Linux: transfer done */
	}
}

/* ---- GPIO doorbell ---- */

static void db_config(void)
{
	static uint32_t last_magic;
	uint32_t primask;

	if (SHMEM.db_magic == last_magic || SHMEM.db_magic != DB_MAGIC)
		return;
	last_magic = SHMEM.db_magic;
	/* reset with IRQs off: db_pulse() bumps db_ring_count under
	 * irq_lock() and the mailbox NVIC handler can preempt here */
	primask = irq_lock();
	SHMEM.db_ring_count = 0;
	irq_unlock(primask);
	if (SHMEM.db_gpio_base == 0u)
		return;
	/* set direction to output, park at idle level */
	{
		volatile uint32_t *dr  = (volatile uint32_t *)(SHMEM.db_gpio_base + GPIO_SWPORT_DR);
		volatile uint32_t *ddr = (volatile uint32_t *)(SHMEM.db_gpio_base + GPIO_SWPORT_DDR);
		uint32_t bit = 1u << (SHMEM.db_pin & 31u);

		*ddr |= bit;
		if (SHMEM.db_active_high)
			*dr &= ~bit;
		else
			*dr |= bit;
	}
}

/* PRIMASK save/disable/restore: the mailbox NVIC handler (IRQ 22) can
 * preempt any main-loop path that touches shared window state, and
 * the RX body below runs from both the handler and the poll path. */
static inline uint32_t irq_lock(void)
{
	uint32_t primask;

	__asm volatile("mrs %0, primask\n"
		       "cpsid i"
		       : "=r" (primask) : : "memory");
	return primask;
}

static inline void irq_unlock(uint32_t primask)
{
	__asm volatile("msr primask, %0" : : "r" (primask) : "memory");
}

static void db_pulse(void)
{
	uint32_t primask;

	if (SHMEM.db_magic != DB_MAGIC || SHMEM.db_gpio_base == 0u)
		return;
	{
		volatile uint32_t *dr = (volatile uint32_t *)(SHMEM.db_gpio_base + GPIO_SWPORT_DR);
		uint32_t bit = 1u << (SHMEM.db_pin & 31u);

		if (SHMEM.db_active_high) {
			*dr |= bit;	/* rising edge = ring */
			*dr &= ~bit;	/* back to idle low */
		} else {
			*dr &= ~bit;	/* falling edge = ring */
			*dr |= bit;
		}
	}
	/* plain non-atomic RMW on the M0: bump with IRQs off so a
	 * handler preemption can't tear the count (also reached from
	 * the ping/spi paths) */
	primask = irq_lock();
	SHMEM.db_ring_count++;
	irq_unlock(primask);
}

/* ---- mailbox RX/TX ----
 * RX: interrupt-driven.  The A7 side (rk3506-mbox driver / m0mbox
 * client) writes data<<32|cmd to the block's A2B_CMD/DAT pair, which
 * sets RX_DONE in that half's STATUS and raises the combined
 * mailbox IRQ into the M0's NVIC (IRQ 22, MAILBOX_8MUX1 per the TRM
 * M0 NVIC table).  Mailbox0_Handler acks (writes RX_DONE back),
 * publishes the message to the window and pulses the doorbell so
 * Linux knows a message landed; the poll fallback below does the
 * same work if the IRQ is not wired.
 *
 * TX: the A7 bumps tx_seq (after filling tx_cmd/tx_data); the M0
 * mirrors the A7 send protocol into the B2A half — write CMD (0x18),
 * then DAT (0x1C) last to trigger — but only when the previous send
 * has been acked (RX_DONE in B2A_STATUS cleared by the A7's IRQ). */

/* RX body, shared by the poll path and the NVIC handler: if a message
 * is pending in the A7->M0 half, ack it and publish to the window. */
static void mbox_rx_process(void)
{
	volatile uint32_t *rx_status = (volatile uint32_t *)
		(SHMEM.mbox_base + MBOX_RX_STATUS);
	uint32_t primask;

	/* atomic claim: test-read-ack (plus the shared counter updates,
	 * which are plain non-atomic RMW on the M0) must not interleave
	 * with the other path, or one message is published twice or a
	 * torn count lands in the window */
	primask = irq_lock();
	if (*rx_status & MBOX_ST_RX_DONE) {
		uint32_t cmd = *(volatile uint32_t *)
			(SHMEM.mbox_base + MBOX_RX_CMD);
		uint32_t data = *(volatile uint32_t *)
			(SHMEM.mbox_base + MBOX_RX_DAT);

		/* ack first so the A7 may reuse the block, then
		 * publish + doorbell */
		*rx_status = MBOX_ST_RX_DONE;
		SHMEM.mbox_rx_cmd = cmd;
		SHMEM.mbox_rx_data = data;
		SHMEM.mbox_rx_count++;
		db_pulse();
	}
	irq_unlock(primask);
}

/* NVIC handler for IRQ 22 (MAILBOX_8MUX1): same work as the poll
 * fallback below.  The poll path stays enabled — the RX claim in
 * mbox_rx_process() is atomic, so the message is handled exactly
 * once either way. */
void Mailbox0_Handler(void)
{
	if (SHMEM.mbox_magic == MBOX_MAGIC && SHMEM.mbox_base != 0u)
		mbox_rx_process();
}

static void mbox_service(void)
{
	static uint32_t last_magic;
	static uint32_t last_tx_seq;
	static uint32_t last_base;

	if (SHMEM.mbox_magic != MBOX_MAGIC)
		return;
	/* re-init on first config OR a changed block base (the tool
	 * commits base first, magic last; magic alone does not change,
	 * so base is the re-config signal) */
	/* re-config detection only: on first config (or a changed block
	 * base) reset counters, resync the TX sequence tracker and
	 * enable the combined mailbox IRQ */
	if (SHMEM.mbox_magic != last_magic || SHMEM.mbox_base != last_base) {
		/* reset with IRQs off: mbox_rx_process() bumps the RX
		 * count under irq_lock() (handler or poll path) and the
		 * mailbox NVIC handler can preempt here */
		uint32_t primask = irq_lock();
		last_magic = SHMEM.mbox_magic;
		last_base = SHMEM.mbox_base;
		SHMEM.mbox_rx_count = 0;
		SHMEM.mbox_tx_count = 0;
		irq_unlock(primask);
		last_tx_seq = SHMEM.mbox_tx_seq;
		if (SHMEM.mbox_base == 0u)
			return;
		/* interrupt-driven RX: enable the combined mailbox IRQ;
		 * the handler processes messages as they arrive */
		NVIC_ISER0 = 1u << MBOX_M0_IRQ;
	}
	if (SHMEM.mbox_base == 0u)
		return;

	/* per-call servicing runs on every main-loop pass */
	{
		volatile uint32_t *tx_status = (volatile uint32_t *)
			(SHMEM.mbox_base + MBOX_TX_STATUS);

		/* TX: mirror the A7 send request into the B2A half */
		{
			uint32_t seq = SHMEM.mbox_tx_seq;
			if (seq != last_tx_seq) {
				uint32_t cmd = SHMEM.mbox_tx_cmd;
				uint32_t data = SHMEM.mbox_tx_data;

				last_tx_seq = seq;
				if (!(*tx_status & MBOX_ST_RX_DONE)) {
					/* CMD then DAT: the DAT write triggers */
					*(volatile uint32_t *)
						(SHMEM.mbox_base + MBOX_TX_CMD) = cmd;
					*(volatile uint32_t *)
						(SHMEM.mbox_base + MBOX_TX_DAT) = data;
					SHMEM.mbox_tx_count++;
				}
				/* busy: A7 hasn't acked the previous send; it
				 * should re-bump tx_seq to retry */
			}
		}

		/* RX poll fallback: the RX claim in mbox_rx_process()
		 * is atomic, so no double publish with the handler */
		mbox_rx_process();
	}
}

/* ---- main ---- */

int main(void)
{
	uint32_t seen_seq;

	SHMEM.magic = SHMEM_MAGIC;
	SHMEM.fw_version = FW_VERSION;
	SHMEM.pong_count = 0;
	SHMEM.alive = 0;
	SHMEM.last_seq = 0;
	SHMEM.uptime_ticks = 0;
	SHMEM.spi_status = 0xFFu;
	seen_seq = SHMEM.ping_seq;

	SYST_RVR = 0x00FFFFFFu;
	SYST_CVR = 0;
	SYST_CSR = 7;	/* ENABLE | TICKINT | CLKSOURCE(core) */

	while (1) {
		SHMEM.alive++;
		SHMEM.uptime_ticks = g_ticks;

		/* ping/pong */
		{
			uint32_t seq = SHMEM.ping_seq;
			if (seq != seen_seq) {
				uint32_t i;
				seen_seq = seq;
				SHMEM.last_seq = seq;
				for (i = 0; i < PAYLOAD_LEN; i++)
					SHMEM.echo[i] = SHMEM.req[i];
				SHMEM.pong_count++;
				db_pulse();
			}
		}

		uart_service();
		spi_service();
		db_config();
		mbox_service();
	}
}
