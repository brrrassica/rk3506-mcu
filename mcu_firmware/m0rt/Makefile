CROSS  ?= arm-none-eabi-
CFLAGS ?= -mcpu=cortex-m0 -mthumb -Os -g -Wall -Wextra -ffreestanding \
          -fdata-sections -ffunction-sections -fno-builtin
LDFLAGS := -T linker.ld -nostdlib -lgcc -Wl,--gc-sections \
           -Wl,-Map=m0rt.map

m0rt.elf: m0rt.c linker.ld ../shmem_layout.h
	$(CROSS)gcc $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -f m0rt.elf m0rt.map

.PHONY: clean
