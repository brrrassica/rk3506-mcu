CROSS  ?= arm-none-eabi-
CFLAGS ?= -mcpu=cortex-m0 -mthumb -Os -g -Wall -Wextra -ffreestanding \
          -fdata-sections -ffunction-sections -fno-builtin
LDFLAGS := -T linker.ld -nostdlib -lgcc -Wl,--gc-sections \
           -Wl,-Map=uart_echo.map

uart_echo.elf: uart_echo.c linker.ld ../shmem_layout.h
	$(CROSS)gcc $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -f uart_echo.elf uart_echo.map

.PHONY: clean
