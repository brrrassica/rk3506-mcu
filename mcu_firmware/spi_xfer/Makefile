CROSS  ?= arm-none-eabi-
CFLAGS ?= -mcpu=cortex-m0 -mthumb -Os -g -Wall -Wextra -ffreestanding \
          -fdata-sections -ffunction-sections -fno-builtin
LDFLAGS := -T linker.ld -nostdlib -lgcc -Wl,--gc-sections \
           -Wl,-Map=spi_xfer.map

spi_xfer.elf: spi_xfer.c linker.ld ../shmem_layout.h
	$(CROSS)gcc $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -f spi_xfer.elf spi_xfer.map

.PHONY: clean
