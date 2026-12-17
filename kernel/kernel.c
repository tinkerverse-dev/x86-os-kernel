#include <stddef.h>
#include <stdint.h>

extern void idt_load(const void *idtr_ptr);
extern void isr_default_stub(void);
extern void irq0_pit_stub(void);

typedef struct __attribute__((packed)) {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t zero;
    uint8_t type_attr;
    uint16_t offset_high;
} IdtEntry;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint32_t base;
} IdtPtr;

static IdtEntry idt[256];
static volatile uint32_t pit_ticks = 0U;
static uint32_t next_phys_frame = 0x00100000U;

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static void serial_init(void) {
    outb(0x3F8U + 1U, 0x00U);
    outb(0x3F8U + 3U, 0x80U);
    outb(0x3F8U + 0U, 0x03U);
    outb(0x3F8U + 1U, 0x00U);
    outb(0x3F8U + 3U, 0x03U);
    outb(0x3F8U + 2U, 0xC7U);
    outb(0x3F8U + 4U, 0x0BU);
}

static void serial_putc(char c) {
    while ((inb(0x3F8U + 5U) & 0x20U) == 0U) {
    }
    outb(0x3F8U, (uint8_t)c);
}

static void serial_puts(const char *s) {
    for (size_t i = 0U; s[i] != '\0'; i++) {
        if (s[i] == '\n') {
            serial_putc('\r');
        }
        serial_putc(s[i]);
    }
}

static void vga_write_banner(const char *msg) {
    volatile uint16_t *vga = (volatile uint16_t *)0x000B8000U;
    for (size_t i = 0U; msg[i] != '\0' && i < 80U; i++) {
        vga[i] = (uint16_t)((uint16_t)0x0F00U | (uint8_t)msg[i]);
    }
}

static uint32_t alloc_phys_frames(uint32_t count) {
    uint32_t addr = next_phys_frame;
    next_phys_frame += count * 4096U;
    return addr;
}

static void idt_set_gate(uint8_t vec, uint32_t handler) {
    idt[vec].offset_low = (uint16_t)(handler & 0xFFFFU);
    idt[vec].selector = 0x08U;
    idt[vec].zero = 0U;
    idt[vec].type_attr = 0x8EU;
    idt[vec].offset_high = (uint16_t)((handler >> 16) & 0xFFFFU);
}

static void pic_remap(void) {
    outb(0x20U, 0x11U);
    outb(0xA0U, 0x11U);
    outb(0x21U, 0x20U);
    outb(0xA1U, 0x28U);
    outb(0x21U, 0x04U);
    outb(0xA1U, 0x02U);
    outb(0x21U, 0x01U);
    outb(0xA1U, 0x01U);
    /* Unmask IRQ0 (PIT timer) on master PIC, mask slave */
    outb(0x21U, 0xFEU);
    outb(0xA1U, 0xFFU);
}

static void pit_init_100hz(void) {
    uint16_t div = 11932U;
    outb(0x43U, 0x36U);
    outb(0x40U, (uint8_t)(div & 0xFFU));
    outb(0x40U, (uint8_t)((div >> 8) & 0xFFU));
}

void pit_irq_handler(void) {
    pit_ticks++;
    outb(0x20U, 0x20U);
}

static void read_cpuid_vendor(char out[13]) {
    uint32_t eax = 0U, ebx = 0U, ecx = 0U, edx = 0U;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0));
    ((uint32_t *)out)[0] = ebx;
    ((uint32_t *)out)[1] = edx;
    ((uint32_t *)out)[2] = ecx;
    out[12] = '\0';
}

void kmain(void) {
    serial_init();
    vga_write_banner("TinkerVerse x86 Kernel Booted");
    serial_puts("X86_KERNEL_START\n");

    char vendor[13];
    read_cpuid_vendor(vendor);
    serial_puts("CPUID=");
    serial_puts(vendor);
    serial_puts("\n");

    uint32_t f1 = alloc_phys_frames(1U);
    uint32_t f2 = alloc_phys_frames(1U);
    if (f2 - f1 == 4096U) {
        serial_puts("FRAME_ALLOC_OK\n");
    }

    for (size_t i = 0U; i < 256U; i++) {
        idt_set_gate((uint8_t)i, (uint32_t)(uintptr_t)isr_default_stub);
    }
    pic_remap();
    idt_set_gate(32U, (uint32_t)(uintptr_t)irq0_pit_stub);

    IdtPtr idtr;
    idtr.limit = (uint16_t)(sizeof(idt) - 1U);
    idtr.base = (uint32_t)(uintptr_t)&idt[0];
    idt_load(&idtr);

    pit_init_100hz();
    __asm__ volatile("sti");

    while (pit_ticks < 5U) {
        __asm__ volatile("hlt");
    }

    serial_puts("PIT_TICKS=5\n");
    serial_puts("KERNEL_BOOT_PASS\n");
    for (;;) {
        __asm__ volatile("hlt");
    }
}
