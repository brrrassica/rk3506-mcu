CROSS  ?= arm-none-eabi-
CFLAGS ?= -mcpu=cortex-m0 -mthumb -Os -g -Wall -Wextra -ffreestanding \
          -fdata-sections -ffunction-sections -fno-builtin
LDFLAGS := -T linker.ld -nostdlib -Wl,--gc-sections \
           -Wl,-Map=shmem_ping.map

shmem_ping.elf: shmem_ping.c linker.ld ../shmem_layout.h
	$(CROSS)gcc $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -f shmem_ping.elf shmem_ping.map

.PHONY: clean
