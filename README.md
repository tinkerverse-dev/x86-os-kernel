# x86-os-kernel

A 32-bit protected-mode x86 bootloader and freestanding C11 kernel written in NASM assembly and C. The 512-byte MBR stage loads the kernel via BIOS `INT 0x13`, enables A20, installs a flat 32-bit GDT, switches `CR0.PE`, initializes 8259 PIC IRQ remapping and a 256-entry IDT, starts a 100 Hz PIT timer interrupt, allocates 4 KiB physical page frames, and drives both VGA text memory (`0xB8000`) and COM1 serial (`0x3F8`).

## Features

- Stage 1 512-byte MBR bootloader (`boot/boot.asm`) with BIOS disk load retry and A20 unlock
- Real mode to 32-bit protected mode transition and far jump to `kmain`
- 256-entry IDT with ISR stubs (`kernel/entry.asm`) and 8259 PIC IRQ remapping (INT 32..47)
- Programmable Interval Timer (`IRQ0`) tick counter and CPUID vendor detection
- COM1 serial output (`0x3F8`), VGA text buffer output (`0xB8000`), and bump frame allocator
- Automated headless boot verification on `qemu-system-x86_64`

## Build and Verify

```sh
make all
make test-qemu
make clean
```

## License

MIT
