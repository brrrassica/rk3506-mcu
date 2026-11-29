/* Bare-metal RK3506 Cortex-M0: A7<->M0 shared-memory ping firmware.
 * No HAL, no VIHAL — plain register-level code.
 *
 * Boots from TCM at 0xFFF84000 (vector table must be first; the
 * rk3506-rproc driver starts the core at the TCM base).  Polls the DDR
 * shared window at 0x1FF00000 (OpenWrt HZ-RK3506SP_MiniEVM dtsi:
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
 *   0x40  64B  request payload, copied verbatim to 0x80 on each ping
 *   0x80  64B  echo payload
 *
 * Memory barriers: the M0 has no D-cache, so plain stores reach DDR;
 * only compiler reordering matters, hence the volatile accesses.
 */

#include <stdint.h>

#define SHMEM_BASE	0x1FF00000u
#define MAGIC		0x484D3053u
#define FW_VERSION	1u
#define PAYLOAD_LEN	64u

struct shmem {
	volatile uint32_t magic;
	volatile uint32_t fw_version;
	volatile uint32_t ping_seq;
	volatile uint32_t pong_count;
	volatile uint32_t alive;
	volatile uint32_t last_seq;
	uint8_t _pad[0x40 - 0x18];
	volatile uint8_t req[PAYLOAD_LEN];
	volatile uint8_t echo[PAYLOAD_LEN];
};

#define SHMEM	(*(struct shmem *)SHMEM_BASE)

/* Provided by the linker script. */
extern uint32_t __bss_start__;
extern uint32_t __bss_end__;
extern uint32_t _estack;

void Reset_Handler(void);
int main(void);

__attribute__((section(".isr_vector"), used))
const void *vector_table[] = {
	(void *)&_estack,	/* initial SP (top of TCM) */
	(void *)Reset_Handler,	/* reset */
	0,			/* NMI */
	0,			/* HardFault */
	0, 0, 0, 0,		/* reserved */
	0, 0, 0, 0, 0, 0, 0, 0,	/* SVCall..IRQ0 area unused, we poll */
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

static void memcpy32(uint8_t *dst, const volatile uint8_t *src, unsigned n)
{
	while (n--)
		*dst++ = *src++;
}

int main(void)
{
	uint32_t seen_seq;

	SHMEM.magic = MAGIC;
	SHMEM.fw_version = FW_VERSION;
	SHMEM.pong_count = 0;
	SHMEM.alive = 0;
	SHMEM.last_seq = 0;
	seen_seq = SHMEM.ping_seq;

	while (1) {
		SHMEM.alive++;

		if (SHMEM.ping_seq != seen_seq) {
			seen_seq = SHMEM.ping_seq;
			SHMEM.last_seq = seen_seq;

			memcpy32((uint8_t *)SHMEM.echo, SHMEM.req, PAYLOAD_LEN);

			/* pong first, payload after: Linux reads pong_count
			 * as the completion flag, then the echo buffer */
			SHMEM.pong_count++;
		}
	}
}
