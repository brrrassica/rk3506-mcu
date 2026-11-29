/* SPDX-License-Identifier: GPL-2.0
 * shmem_layout.h - single source of truth for the A7<->M0 shared window
 *
 * The DDR carve-out is m0-shmem@1ff00000 (1 MiB, no-map) in the OpenWrt
 * LuckFox Core3506 dtsi (core3506.dtsi); Linux reaches it as /dev/m0shmem.
 *
 * This header is committed in both repos:
 *   - rk3506-mcu:      mcu_firmware/shmem_layout.h   (this file)
 *   - rk-3506-openwrt: package/utils/m0shmem-ctl/src/shmem_layout.h
 * Keep the copies byte-identical.  Firmwares _Static_assert their struct
 * offsets against it; the Linux tool uses it directly.
 */

#ifndef SHMEM_LAYOUT_H
#define SHMEM_LAYOUT_H

#define SHMEM_BASE	0x1FF00000u
#define SHMEM_SIZE	0x100000u

/* header block (shmem_ping) */
#define OFF_MAGIC		0x00
#define OFF_FW_VERSION		0x04
#define OFF_PING_SEQ		0x08
#define OFF_PONG_COUNT		0x0C
#define OFF_ALIVE		0x10
#define OFF_LAST_SEQ		0x14
#define OFF_UPTIME_TICKS	0x18

#define SHMEM_MAGIC		0x484D3053u	/* "HSM0" */
#define PAYLOAD_LEN		64u
#define OFF_REQ_PAYLOAD		0x40
#define OFF_ECHO_PAYLOAD	0x80

/* uart_echo config block */
#define OFF_UART_MAGIC		0x100
#define OFF_UART_SCLK_HZ	0x104
#define OFF_UART_BAUD		0x108
#define OFF_UART_RMIOTX		0x10C
#define OFF_UART_RMIORX		0x110
#define OFF_UART_ECHO_COUNT	0x114
#define UART_MAGIC		0x55415231u	/* "UAR1" */

/* spi_xfer config block */
#define OFF_SPI_MAGIC		0x140
#define OFF_SPI_CS		0x144
#define OFF_SPI_BAUDDIV		0x148
#define OFF_SPI_MODE		0x14C
#define OFF_SPI_LEN		0x150
#define OFF_SPI_STATUS		0x154
#define OFF_SPI_XFER_COUNT	0x158
/* 0x15C pad */
#define OFF_SPI_RMIO_CLK	0x160
#define OFF_SPI_RMIO_MOSI	0x164
#define OFF_SPI_RMIO_MISO	0x168
#define OFF_SPI_RMIO_CSN	0x16C
#define OFF_SPI_TX		0x180
#define OFF_SPI_RX		0x1C0
#define SPI_MAGIC		0x53505831u	/* "SPX1" */
#define XFER_MAX		64u

/* gpio doorbell config block (m0rt): the M0 pulses a GPIO on service
 * completions; Linux consumes it as a normal gpio interrupt edge
 * (libgpiod / standard drivers), no mailbox driver required. */
#define OFF_DB_MAGIC		0x200
#define OFF_DB_GPIO_BASE	0x204		/* physical gpio bank base */
#define OFF_DB_PIN		0x208
#define OFF_DB_ACTIVE_HIGH	0x20C		/* idle level = !active */
#define OFF_DB_RING_COUNT	0x210
#define DB_MAGIC		0x44424C31u	/* "DBL1" */
/* legacy rockchip gpio-bank register offsets (0x200-sized banks);
 * verify against TRM if a ring never shows up on the scope */
#define GPIO_SWPORT_DR		0x000u
#define GPIO_SWPORT_DDR		0x004u

/* mailbox RX block (m0rt): the M0 polls the mailbox block's half-0
 * status (the A7->M0 direction: STATUS 0x04 bit1 = RX_DONE, msg at
 * CMD 0x08 / DAT 0x0C) and publishes each message to the window.
 * Linux side talks real mailbox via the rk3506-mbox driver. */
#define OFF_MBOX_MAGIC		0x214
#define OFF_MBOX_BASE		0x218		/* physical block base, 0 = off */
#define OFF_MBOX_RX_CMD		0x21C
#define OFF_MBOX_RX_DATA	0x220
#define OFF_MBOX_RX_COUNT	0x224
#define OFF_MBOX_TX_CMD		0x228		/* M0->A7 send request */
#define OFF_MBOX_TX_DATA	0x22C
#define OFF_MBOX_TX_SEQ		0x230		/* A7 bumps to request a send */
#define OFF_MBOX_TX_COUNT	0x234		/* M0: sends actually written */
#define MBOX_MAGIC		0x4D425831u	/* "MBX1" */
/* block register offsets (as seen by the M0) */
#define MBOX_RX_STATUS		0x04u		/* A7->M0 half */
#define MBOX_RX_CMD		0x08u
#define MBOX_RX_DAT		0x0Cu
#define MBOX_TX_STATUS		0x14u		/* B2A half */
#define MBOX_TX_CMD		0x18u
#define MBOX_TX_DAT		0x1Cu
#define MBOX_ST_TX_DONE	(1u << 0)
#define MBOX_ST_RX_DONE	(1u << 1)

/* M0 NVIC: combined mailbox interrupt (TRM V1.2 Part1, M0 NVIC table:
 * "MAILBOX_8MUX1 22 High level") */
#define MBOX_M0_IRQ		22u
#define NVIC_ISER0		(*(volatile uint32_t *)0xE000E100u)

#endif /* SHMEM_LAYOUT_H */
