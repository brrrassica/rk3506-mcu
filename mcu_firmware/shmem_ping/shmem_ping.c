/* Bare-metal RK3506 Cortex-M0: A7<->M0 shared-memory ping firmware.
 * No HAL, no VIHAL — plain register-level code.
 *
 * Boots from TCM at 0xFFF84000 (vector table must be first; the
 * rk3506-rproc driver starts the core at the TCM base).  Polls the DDR
 * shared window at 0x1FF00000 (OpenWrt LuckFox Core3506 dtsi (core3506.dtsi):
 * m0-shmem@1ff00000, 1 MiB, no-map) for ping requests from Linux
 * (/dev/m0shmem via kmod-rk3506-m0-shmem).
 *
 * Layout contract (byte offsets in the 1 MiB window):
 *   0x00  u32  magic   0x484D3053 ("HSM0")
 *   0x04  u32  fw_version (1)
 *   0x08  u32  linux->m0 ping sequence (Linux increments, M0 watches)
 *   0x0C  u32  m0->linux pong count (M0 increments after each echo)
 *   0x10  u32  alive counter (incremented every main-loop iteration)
 *   0x14  u32  last ping seq seen (echoed back for comparison)
 *   0x18  u32  uptime_ticks: SysTick wraps (each wrap = 2^24 core clocks)
 *   0x40  64B  request payload, copied verbatim to 0x80 on each ping
 *   0x80  64B  echo payload
 *
 * The core clock is not assumed: Linux measures uptime_ticks over a
 * known interval (m0shmem-ctl tickrate) and derives the M0 frequency,
 * so the "200 MHz" configuration is verified, not trusted.
 *
 * Memory barriers: the M0 has no D-cache, so plain stores reach DDR;
 * only compiler reordering matters, hence the volatile accesses.
 */

#include <stdint.h>
#include <stddef.h>
#include "../shmem_layout.h"

/* SysTick: counts down from 0x00FFFFFF at the core clock, interrupt on
 * each wrap -> uptime_ticks counts (core_clk / 2^24) seconds. */
#define SYSTICK_BASE	0xE000E010u
#define SYST_CSR	(*(volatile uint32_t *)(SYSTICK_BASE + 0x0))
#define SYST_RVR	(*(volatile uint32_t *)(SYSTICK_BASE + 0x4))
#define SYST_CVR	(*(volatile uint32_t *)(SYSTICK_BASE + 0x8))
#define SYSTICK_MAX	0x00FFFFFFu

#define FW_VERSION	2u

struct shmem {
	volatile uint32_t magic;
	volatile uint32_t fw_version;
	volatile uint32_t ping_seq;
	volatile uint32_t pong_count;
	volatile uint32_t alive;
	volatile uint32_t last_seq;
	volatile uint32_t uptime_ticks;
	uint8_t _pad[0x40 - 0x1C];
	volatile uint8_t req[PAYLOAD_LEN];
	volatile uint8_t echo[PAYLOAD_LEN];
};

#define SHMEM	(*(struct shmem *)SHMEM_BASE)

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

/* Provided by the linker script. */
extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t _estack;

void Reset_Handler(void);
void SysTick_Handler(void);
int main(void);

volatile uint32_t g_ticks;

__attribute__((section(".isr_vector"), used))
const void *vector_table[] = {
	(void *)&_estack,	/* initial SP (top of TCM) */
	(void *)Reset_Handler,	/* reset */
	0,			/* NMI */
	0,			/* HardFault */
	0, 0, 0, 0,		/* reserved (4..7) */
	0, 0, 0, 0, 0, 0, 0,	/* SVCall..PendSV (8..14), we poll */
	(void *)SysTick_Handler, /* exception 15: SysTick */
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

static void memcpy32(volatile uint8_t *dst, const volatile uint8_t *src, unsigned n)
{
	while (n--)
		*dst++ = *src++;
}

int main(void)
{
	uint32_t seen_seq;

	SHMEM.magic = SHMEM_MAGIC;
	SHMEM.fw_version = FW_VERSION;
	SHMEM.pong_count = 0;
	SHMEM.alive = 0;
	SHMEM.last_seq = 0;
	SHMEM.uptime_ticks = 0;
	seen_seq = SHMEM.ping_seq;

	/* SysTick: core-clock source, interrupt on wrap of 2^24 */
	SYST_RVR = SYSTICK_MAX;
	SYST_CVR = 0;
	SYST_CSR = 7;	/* ENABLE | TICKINT | CLKSOURCE(core) */

	while (1) {
		SHMEM.alive++;
		SHMEM.uptime_ticks = g_ticks;

		uint32_t seq = SHMEM.ping_seq;
		if (seq != seen_seq) {
			seen_seq = seq;
			SHMEM.last_seq = seq;

			memcpy32(SHMEM.echo, SHMEM.req, PAYLOAD_LEN);

			/* pong first, payload after: Linux reads pong_count
			 * as the completion flag, then the echo buffer */
			SHMEM.pong_count++;
		}
	}
}
