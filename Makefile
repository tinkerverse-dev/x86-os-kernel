NASM ?= nasm
CLANG ?= $(shell if [ -x /opt/homebrew/opt/llvm/bin/clang ]; then echo /opt/homebrew/opt/llvm/bin/clang; else echo clang; fi)
LD_LLD ?= $(shell if [ -x /opt/homebrew/bin/ld.lld ]; then echo /opt/homebrew/bin/ld.lld; else echo ld.lld; fi)
OBJCOPY ?= $(shell if [ -x /opt/homebrew/opt/llvm/bin/llvm-objcopy ]; then echo /opt/homebrew/opt/llvm/bin/llvm-objcopy; else echo llvm-objcopy; fi)
PYTHON ?= python3

CFLAGS = --target=i386-elf -ffreestanding -nostdlib -fno-pie -fno-stack-protector -mno-sse -std=c11 -Wall -Wextra -Werror -O2

.PHONY: all test-qemu clean

all: build/os-image.bin

build/boot.bin: boot/boot.asm
	@mkdir -p build
	$(NASM) -f bin boot/boot.asm -o build/boot.bin

build/entry.o: kernel/entry.asm
	@mkdir -p build
	$(NASM) -f elf32 kernel/entry.asm -o build/entry.o

build/kernel.o: kernel/kernel.c
	@mkdir -p build
	$(CLANG) $(CFLAGS) -c kernel/kernel.c -o build/kernel.o

build/kernel.elf: build/entry.o build/kernel.o linker.ld
	$(LD_LLD) -m elf_i386 -T linker.ld build/entry.o build/kernel.o -o build/kernel.elf

build/kernel.bin: build/kernel.elf
	$(OBJCOPY) -O binary build/kernel.elf build/kernel.bin

build/os-image.bin: build/boot.bin build/kernel.bin
	$(PYTHON) -c "import pathlib, sys; b = pathlib.Path('build/boot.bin').read_bytes(); k = pathlib.Path('build/kernel.bin').read_bytes(); assert len(b) == 512 and len(k) <= 24 * 512, f'boot={len(b)} kern={len(k)}'; img = (b + k).ljust(64 * 512, b'\x00'); pathlib.Path('build/os-image.bin').write_bytes(img)"

test-qemu: build/os-image.bin
	$(PYTHON) tests/verify_qemu.py build/os-image.bin

clean:
	rm -rf build *.o *.elf *.bin
