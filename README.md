# x86-os-kernel

[![CI](https://github.com/tinkerverse-dev/x86-os-kernel/actions/workflows/ci.yml/badge.svg)](https://github.com/tinkerverse-dev/x86-os-kernel/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

A freestanding 32-bit x86 bootloader and protected-mode kernel written in NASM assembly and C11. It boots from a 512-byte Master Boot Record, queries the physical memory map through BIOS `INT 0x15` (`E820`), transitions from 16-bit real mode into 32-bit flat protected mode, installs a 256-entry Interrupt Descriptor Table, and drives the 8259 PIC, 8253 PIT, PS/2 keyboard controller, VGA text buffer, and COM1 serial port.

## Architecture

```
+-------------------------------------------------------------------------+
| Stage 1 MBR (boot/boot.asm, 512 bytes @ 0x7C00, 16-bit real mode)       |
|  1. INT 0x13 CHS read (32 sectors -> 0x0000:0x8000, up to 3 retries)    |
|  2. INT 0x15 E820 probe (count @ 0x0500, 24-byte records @ 0x0504)      |
|  3. Fast A20 gate (port 0x92), flat GDT load, CR0.PE=1, far jmp 0x08    |
+------------------------------------+------------------------------------+
                                     |
                                     v
+-------------------------------------------------------------------------+
| 32-bit Kernel Entry (kernel/entry.asm @ 0x8000)                         |
|  - Zeroes .bss, calls kmain(), provides LIDT helper                     |
|  - 32 CPU exception stubs (vectors 0..31, error-code normalized)        |
|  - Hardware IRQ stubs: IRQ0 (PIT -> INT 32), IRQ1 (PS/2 KBD -> INT 33)  |
+------------------------------------+------------------------------------+
                                     |
                                     v
+-------------------------------------------------------------------------+
| Freestanding C11 Kernel (kernel/kernel.c)                               |
|  +------------------+  +------------------+  +-----------------------+  |
|  | E820 Parser &    |  | IDT + 8259 PIC   |  | Drivers               |  |
|  | 4 KiB Frame Pool |  | #BP Trap + Fault |  | - COM1 UART (0x3F8)   |  |
|  | (bounds-checked) |  | Panic Handler    |  | - VGA Text (0xB8000)  |  |
|  +------------------+  +------------------+  | - 100 Hz PIT (0x40)   |  |
|                                              | - PS/2 KBD (0x60)     |  |
|                                              +-----------------------+  |
+-------------------------------------------------------------------------+
```

## Memory Layout

| Address Range | Purpose |
| --- | --- |
| `0x00000000 - 0x000004FF` | Real-mode IVT and BIOS Data Area |
| `0x00000500 - 0x00000503` | E820 entry count written by MBR |
| `0x00000504 - 0x00000803` | Up to 32 raw 24-byte BIOS E820 descriptors |
| `0x00007C00 - 0x00007DFF` | Stage 1 MBR (`0xAA55` boot signature) |
| `0x00008000 - 0x0000BFFF` | Linked 32-bit kernel flat binary (up to 16 KiB) |
| `0x00090000` (grows down) | Protected-mode kernel stack |
| `0x000B8000 - 0x000B8F9F` | 80x25 VGA text mode framebuffer |
| `0x00100000+` | Usable physical RAM discovered via E820 for 4 KiB frames |

## Requirements

- `nasm`
- `clang` (with `i386-elf` target support) and `ld.lld` / `llvm-objcopy`
- `qemu-system-x86_64`
- `python3` (for disk image packing and automated QEMU test harness)

## Build and Verify

```sh
make clean all
make test-qemu
make clean
```

`tests/verify_qemu.py` boots the generated raw disk image three times under `qemu-system-x86_64` (`-m 64M`, `-m 32M`, and a `#GP` fault test). Across the runs it validates VGA scrolling at `0xB8000`, CPUID probing, E820 entry parsing and RAM scaling, frame allocator alignment and out-of-bounds guards, software breakpoint trapping (`int $0x03`), hardware error-code exception dispatch (`#GP` vector 13 with `err=0x00000028`), 100 Hz PIT timer interrupts, and PS/2 keyboard IRQ1 input injected over the QEMU monitor (`sendkey`, including Shift, Backspace, and `0xE0`-prefixed extended scancodes).

### Sample Verification Output

```text
=== QEMU 64M Boot Output ===
X86_KERNEL_START
VGA_SCROLL_OK
CPUID=AuthenticAMD
E820_ENTRIES=7
E820[0] base=0x0000000000000000 len=0x000000000009FC00 type=1
E820[1] base=0x000000000009FC00 len=0x0000000000000400 type=2
E820[2] base=0x00000000000F0000 len=0x0000000000010000 type=2
E820[3] base=0x0000000000100000 len=0x0000000003EE0000 type=1
E820[4] base=0x0000000003FE0000 len=0x0000000000020000 type=2
E820[5] base=0x00000000FFFC0000 len=0x0000000000040000 type=2
E820[6] base=0x000000FD00000000 len=0x0000000300000000 type=2
E820_USABLE_KB=65023
FRAME_ALLOC_OK base=0x00100000
FRAME_GUARD_OK
EXC_BP_OK vec=3 eip=0x00009337
PIT_TICKS=5
KBD_READY
KBD_IRQ_COUNT=23
KBD_LINE=okA1
KERNEL_BOOT_PASS
...
KERNEL_PANIC vec=13 err=0x00000028 eip=0x00009B28
x86-os-kernel: 3/3 QEMU verification suites passed (64M=65023KB, 32M=32255KB, #GP err=0x28)
```

## Design Trade-offs

- **CHS sector loading vs. LBA extensions**: `INT 0x13` `AH=0x02` fits inside the 512-byte MBR alongside the E820 loop and GDT. A larger multi-stage loader would switch to `INT 0x13` `AH=0x42` LBA packets or a filesystem-aware Stage 2.
- **Flat protected mode without paging**: Keeping identity-mapped flat segments keeps the kernel compact and deterministic while exercising GDT, IDT, and physical frame allocation. Adding a 4 KiB page directory and higher-half mapping is the next natural step.
- **Bump frame allocator**: Frame allocation advances a bounds-checked pointer over the largest usable E820 region above 1 MiB. It is fast and zero-overhead, at the cost of not reclaiming freed frames (which would require a bitmap or buddy allocator).
- **Legacy 8259 PIC vs. APIC**: The dual 8259 PIC requires only a few I/O port writes and works on every x86 QEMU machine type, whereas APIC/IOAPIC setup requires ACPI MADT table parsing.

## License

MIT
