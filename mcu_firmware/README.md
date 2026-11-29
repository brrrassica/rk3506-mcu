# Test Firmware for the Cortex-M0 Core

I include some test firmwares made by my VIHAL library here.
(Currently only for Luckfox Lyra Plus)

* **blinkled.elf**: just blinks the onboard led. At the start it blinks faster, than toggles with 0.5 s.
* **uart.elf**: Does what the blinkled, plus writes to the uart at 1.C2 + 1.C3
  
VIHAL pin initialization code for the UART:
```
  // using the same pins as the MCU Example from Rockchip
  hwpinctrl.PinSetupRmio(1, PINNUM_C2, RMIO_UART4_TX, 0);
  hwpinctrl.PinSetupRmio(1, PINNUM_C3, RMIO_UART4_RX, PINCFG_PULLUP);
  conuart.baudrate = 1500000; // the highest baudrate from the 24 MHz Oscillator
  conuart.Init(4);
```

## shmem_ping (source-built, no VIHAL)

`shmem_ping/` is a dependency-free bare-metal firmware (plain
`arm-none-eabi-gcc`, see the Makefile) that exercises the A7<->M0
shared-memory channel of the OpenWrt HZ-RK3506SP_MiniEVM setup:

- Vector table first in the TCM image, linked at origin 0 (the M0 sees
  its TCM mapped at address 0; the rk3506-rproc driver starts the core
  at the TCM base and loads 0-relative ELF addresses), stack at the
  top of the 32 KiB TCM.
- Polls the DDR carve-out at `0x1FF00000` (1 MiB, `no-map`,
  `m0-shmem@1ff00000` in `HZ-RK3506SP_MiniEVM.dtsi`), which Linux
  reaches as `/dev/m0shmem` (kmod-rk3506-m0-shmem + m0shmem-ctl).

Window layout (offsets):
```
0x00  u32 magic 0x484D3053 ("HSM0")
0x04  u32 fw_version
0x08  u32 ping sequence   (Linux increments)
0x0C  u32 pong count      (M0 increments after echoing)
0x10  u32 alive counter   (M0 main-loop)
0x14  u32 last ping seq seen
0x18  u32 uptime_ticks (SysTick wraps; 1 tick = 2^24 core clocks)
0x40  64B request payload -> echoed to 0x80
```

The core clock is not assumed: `m0shmem-ctl tickrate [secs]` measures
`uptime_ticks` over a known interval and reports the M0 frequency
(~11.92 wraps/s at 200 MHz).

## uart_echo (source-built, no VIHAL)

`uart_echo/` is a register-level DW APB UART firmware for **UART4**
(`0xFF0E0000`, reg-shift 2; `SCLK_UART4`/`PCLK_UART4` are already kept
on by the mcu@fff84000 clocks list).  It echoes every received byte,
counts echoes in the shared window, and re-inits the UART whenever
Linux commits a new config block (offset 0x100..): sclk_hz, baud,
and the RMIO crossbar pads for TX/RX (0xFF = leave pads untouched).
Run it instead of shmem_ping by copying uart_echo.elf to
`/lib/firmware/rk3506-m0.elf` and restarting remoteproc0.

## spi_xfer (source-built, no VIHAL)

`spi_xfer/` drives **SPI1** (`0xFF130000`, DW SSI "rk3066-spi", 2 CS)
as an M0-owned master.  Linux stages a full-duplex transfer through the
shared window (offset 0x140..: commit magic "SPX1", cs, baud divider
of CLK_SPI1, CPHA/CPOL mode, len 1..64, TX at 0x180, RX at 0x1C0,
optional RMIO pads for CLK/MOSI/MISO/CSN at 0x160..), the M0 runs the
transfer and publishes status + xfer_count.  SPI1 clocks were added to
the mcu@fff84000 clocks list so Linux keeps them ungated.  Run instead
of shmem_ping the same way (copy spi_xfer.elf to rk3506-m0.elf).

## m0rt (combined runtime — recommended)

`m0rt/` merges shmem_ping + uart_echo + spi_xfer into **one** image:
a single cooperative main loop runs the ping/pong protocol, the
SysTick uptime, the UART4 echo and the SPI1 master simultaneously
(all window regions are disjoint; every offset is _Static_assert-
checked against shmem_layout.h).  fw_version 6.  Install once:

```
make -C mcu_firmware/m0rt
cp mcu_firmware/m0rt/m0rt.elf /lib/firmware/rk3506-m0.elf
echo start > /sys/class/remoteproc/remoteproc0/state
```

Then all m0shmem-ctl commands work against it (ping, tickrate,
uart config via raw pokes at 0x100.., spi transfers, mailbox RX/TX
via `m0shmem-ctl mbox <block-base>` / `mboxtx <cmd> <data>`) with no
firmware swapping.  The single-image shmem_ping/uart_echo/spi_xfer
builds remain as isolated reference implementations / debug aids.

### Mailbox RX/TX (m0rt, fw_version 6)

m0rt services real mailbox messages in both directions.  RX is
interrupt-driven: the A7 side (rk3506-mbox driver, mailbox1@ff291000)
writes `data<<32|cmd` to the block's A2B_CMD/DAT pair, which sets
RX_DONE (status bit1) in that half and raises the combined mailbox
interrupt into the M0's NVIC — IRQ 22, "MAILBOX_8MUX1" per the RK3506
TRM V1.2 Part1 M0 NVIC table (handlers at vector index 16 + 22 = 38;
the poll path remains as a fallback doing the same work).  The handler
acks by writing RX_DONE back, publishes the
message to the window (rx_cmd 0x21C, rx_data 0x220, rx_count 0x224)
and pulses the doorbell so Linux knows a message landed.  TX: the A7
fills tx_cmd (0x228) / tx_data (0x22C) and bumps tx_seq (0x230); the
M0 mirrors the A7 send protocol into the B2A half (CMD 0x18 then DAT
0x1C last to trigger) once the previous send has been acked (RX_DONE
in B2A_STATUS cleared by the A7 IRQ), counting sends at 0x234.
Enable with the `MBX1` commit magic at 0x214 and the physical block
base at 0x218 (0 = off); on the target:

```
m0shmem-ctl mbox 0xff291000 10 &    # listen, 10 s
m0shmem-ctl mboxtx 0x5754 0x06e5    # request an M0->A7 send
```

A7->M0 messages can also be sent via /dev/m0mbox (rk3506-mbox-client:
write 8 bytes {u32 cmd, u32 data}; read gets M0-published messages).

### GPIO doorbell (m0rt)

m0rt can pulse a GPIO when a service completes (pong or SPI transfer),
giving Linux a genuine wake-up interrupt without a mailbox driver:
configure via window offsets 0x200.. (`DBL1` commit magic, physical
gpio bank base, pin, active level; ring_count at 0x210).  Notes:

* The GPIO bank must be clocked: add `PCLK_GPIOx` (+ `DBCLK_GPIOx`) for
  the chosen bank to the mcu@fff84000 clocks list in the OpenWrt dtsi.
* The pin must NOT be claimed by Linux (no gpio-hog, no other DT
  consumer) — the M0 programs the bank's SWPORT DR/DDR directly
  (legacy rockchip offsets 0x000/0x004; verify against the TRM).
* Linux watches the edge with the standard gpio stack, e.g.
  `gpiomon <gpiochip> <pin>` or a gpio interrupt consumer in DT.

Smoke test on the target:
```
insmod rk3506_rproc.ko         # loads /lib/firmware/rk3506-m0.elf
insmod rk3506_m0_shmem.ko
m0shmem-ctl dump 6             # magic + fw_version + counters live
m0shmem-ctl ping hello-world   # full round trip, verifies the echo
```


