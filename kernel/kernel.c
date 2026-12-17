#include <stddef.h>
#include <stdint.h>

extern void idt_load(const void *idtr_ptr);
extern void isr_default_stub(void);
extern void irq0_pit_stub(void);
extern void irq1_kbd_stub(void);
extern const uint32_t isr_stub_table[32];

#define E820_COUNT_ADDR  0x00000500U
#define E820_TABLE_ADDR  0x00000504U
#define E820_MAX_ENTRIES 32U
#define E820_TYPE_USABLE 1U

#define VGA_BASE         0x000B8000U
#define VGA_COLS         80U
#define VGA_ROWS         25U

#define COM1_BASE        0x03F8U
#define KBD_DATA_PORT    0x0060U
#define KBD_STATUS_PORT  0x0064U
#define KBD_RING_SIZE    64U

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

typedef struct __attribute__((packed)) {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t acpi_attr;
} E820Entry;

typedef struct {
    uint32_t edi;
    uint32_t esi;
    uint32_t ebp;
    uint32_t esp_dummy;
    uint32_t ebx;
    uint32_t edx;
    uint32_t ecx;
    uint32_t eax;
    uint32_t vector;
    uint32_t err_code;
    uint32_t eip;
    uint32_t cs;
    uint32_t eflags;
} InterruptFrame;

static IdtEntry idt[256];
static volatile uint32_t pit_ticks = 0U;
static volatile uint32_t bp_exceptions = 0U;
static volatile uint32_t kbd_irq_count = 0U;
static volatile uint8_t kbd_shift_mask = 0U;
static volatile uint8_t kbd_e0_prefix = 0U;
static volatile char kbd_ring[KBD_RING_SIZE];
static volatile uint32_t kbd_head = 0U;
static volatile uint32_t kbd_tail = 0U;

static uint32_t phys_frame_next = 0x00100000U;
static uint32_t phys_frame_limit = 0x01000000U;
static uint32_t vga_row = 0U;
static uint32_t vga_col = 0U;

static const char scancode_normal[128] = {
    0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,
    '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' '
};

static const char scancode_shift[128] = {
    0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,
    '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' '
};

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static int str_eq(const char *a, const char *b) {
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == b[i];
}

static void serial_init(void) {
    outb(COM1_BASE + 1U, 0x00U);
    outb(COM1_BASE + 3U, 0x80U);
    outb(COM1_BASE + 0U, 0x03U);
    outb(COM1_BASE + 1U, 0x00U);
    outb(COM1_BASE + 3U, 0x03U);
    outb(COM1_BASE + 2U, 0xC7U);
    outb(COM1_BASE + 4U, 0x0BU);
}

static void serial_putc(char c) {
    while ((inb(COM1_BASE + 5U) & 0x20U) == 0U) {
    }
    outb(COM1_BASE, (uint8_t)c);
}

static void serial_puts(const char *s) {
    for (size_t i = 0U; s[i] != '\0'; i++) {
        if (s[i] == '\n') {
            serial_putc('\r');
        }
        serial_putc(s[i]);
    }
}

static void serial_put_u32(uint32_t val) {
    char buf[16];
    size_t idx = 0U;
    if (val == 0U) {
        serial_putc('0');
        return;
    }
    while (val > 0U && idx < sizeof(buf)) {
        buf[idx++] = (char)('0' + (val % 10U));
        val /= 10U;
    }
    while (idx > 0U) {
        serial_putc(buf[--idx]);
    }
}

static void serial_put_hex32(uint32_t val) {
    static const char hex[] = "0123456789ABCDEF";
    serial_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        serial_putc(hex[(val >> (uint32_t)shift) & 0xFU]);
    }
}

static void serial_put_hex64(uint64_t val) {
    static const char hex[] = "0123456789ABCDEF";
    serial_puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        serial_putc(hex[(uint32_t)((val >> (uint32_t)shift) & 0xFULL)]);
    }
}

static void vga_clear(void) {
    volatile uint16_t *vga = (volatile uint16_t *)VGA_BASE;
    for (size_t i = 0U; i < VGA_COLS * VGA_ROWS; i++) {
        vga[i] = (uint16_t)0x0F20U;
    }
    vga_row = 0U;
    vga_col = 0U;
}

static void vga_scroll_if_needed(void) {
    if (vga_row < VGA_ROWS) {
        return;
    }
    volatile uint16_t *vga = (volatile uint16_t *)VGA_BASE;
    for (size_t r = 1U; r < VGA_ROWS; r++) {
        for (size_t c = 0U; c < VGA_COLS; c++) {
            vga[(r - 1U) * VGA_COLS + c] = vga[r * VGA_COLS + c];
        }
    }
    for (size_t c = 0U; c < VGA_COLS; c++) {
        vga[(VGA_ROWS - 1U) * VGA_COLS + c] = (uint16_t)0x0F20U;
    }
    vga_row = VGA_ROWS - 1U;
}

static void vga_putc(char c) {
    volatile uint16_t *vga = (volatile uint16_t *)VGA_BASE;
    if (c == '\n') {
        vga_col = 0U;
        vga_row++;
        vga_scroll_if_needed();
        return;
    }
    if (c == '\b') {
        if (vga_col > 0U) {
            vga_col--;
            vga[vga_row * VGA_COLS + vga_col] = (uint16_t)0x0F20U;
        }
        return;
    }
    vga[vga_row * VGA_COLS + vga_col] = (uint16_t)((uint16_t)0x0F00U | (uint8_t)c);
    vga_col++;
    if (vga_col >= VGA_COLS) {
        vga_col = 0U;
        vga_row++;
        vga_scroll_if_needed();
    }
}

static void vga_puts(const char *s) {
    for (size_t i = 0U; s[i] != '\0'; i++) {
        vga_putc(s[i]);
    }
}

static int vga_self_test_scroll(void) {
    volatile uint16_t *vga = (volatile uint16_t *)VGA_BASE;
    vga_clear();
    vga_puts("ROW0\n");
    vga_puts("ROW1\n");
    for (size_t r = 2U; r < VGA_ROWS; r++) {
        vga_putc('\n');
    }
    /* After 25 newlines, ROW1 must have scrolled up into row 0 and last row is blank */
    int scrolled_ok =
        (vga[0] == (uint16_t)(0x0F00U | (uint8_t)'R')) &&
        (vga[3] == (uint16_t)(0x0F00U | (uint8_t)'1')) &&
        (vga[(VGA_ROWS - 1U) * VGA_COLS] == (uint16_t)0x0F20U) &&
        (vga_row == VGA_ROWS - 1U);
    vga_clear();
    vga_puts("TinkerVerse x86 Kernel Booted\n");
    return scrolled_ok && (vga[0] == (uint16_t)(0x0F00U | (uint8_t)'T'));
}

static void parse_e820_memory_map(void) {
    uint32_t count = *(const volatile uint32_t *)E820_COUNT_ADDR;
    if (count > E820_MAX_ENTRIES) {
        count = E820_MAX_ENTRIES;
    }
    const volatile E820Entry *entries = (const volatile E820Entry *)E820_TABLE_ADDR;

    serial_puts("E820_ENTRIES=");
    serial_put_u32(count);
    serial_puts("\n");

    uint64_t usable_bytes = 0ULL;
    uint32_t best_base = 0x00100000U;
    uint32_t best_limit = 0x01000000U;
    uint64_t best_len = 0ULL;

    for (uint32_t i = 0U; i < count; i++) {
        uint64_t base = entries[i].base;
        uint64_t len = entries[i].length;
        uint32_t type = entries[i].type;

        serial_puts("E820[");
        serial_put_u32(i);
        serial_puts("] base=");
        serial_put_hex64(base);
        serial_puts(" len=");
        serial_put_hex64(len);
        serial_puts(" type=");
        serial_put_u32(type);
        serial_puts("\n");

        if (type == E820_TYPE_USABLE) {
            if (len <= UINT64_MAX - usable_bytes) {
                usable_bytes += len;
            }
            if (base < 0x100000000ULL) {
                uint64_t end = (len > UINT64_MAX - base) ? UINT64_MAX : (base + len);
                if (end > 0xFFFFF000ULL) {
                    end = 0xFFFFF000ULL;
                }
                uint64_t start = (base < 0x00100000ULL) ? 0x00100000ULL : base;
                start = (start + 4095ULL) & ~4095ULL;
                end = end & ~4095ULL;
                if (end > start && (end - start) > best_len) {
                    best_len = end - start;
                    best_base = (uint32_t)start;
                    best_limit = (uint32_t)end;
                }
            }
        }
    }

    phys_frame_next = best_base;
    phys_frame_limit = best_limit;

    serial_puts("E820_USABLE_KB=");
    serial_put_u32((uint32_t)(usable_bytes >> 10));
    serial_puts("\n");
}

static uint32_t alloc_phys_frames(uint32_t count) {
    if (count == 0U || count > (0xFFFFFFFFU >> 12)) {
        return 0U;
    }
    uint32_t bytes = count << 12;
    if (phys_frame_next > phys_frame_limit || bytes > (phys_frame_limit - phys_frame_next)) {
        return 0U;
    }
    uint32_t addr = phys_frame_next;
    phys_frame_next += bytes;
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
    /* Unmask IRQ0 (PIT timer) and IRQ1 (PS/2 keyboard) on master PIC */
    outb(0x21U, 0xFCU);
    outb(0xA1U, 0xFFU);
}

static void pit_init_100hz(void) {
    uint16_t div = 11932U;
    outb(0x43U, 0x36U);
    outb(0x40U, (uint8_t)(div & 0xFFU));
    outb(0x40U, (uint8_t)((div >> 8) & 0xFFU));
}

void isr_exception_handler(const InterruptFrame *frame) {
    if (frame->vector == 3U) {
        bp_exceptions++;
        serial_puts("EXC_BP_OK vec=3 eip=");
        serial_put_hex32(frame->eip);
        serial_puts("\n");
        return;
    }
    serial_puts("KERNEL_PANIC vec=");
    serial_put_u32(frame->vector);
    serial_puts(" err=");
    serial_put_hex32(frame->err_code);
    serial_puts(" eip=");
    serial_put_hex32(frame->eip);
    serial_puts("\n");
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

void pit_irq_handler(void) {
    pit_ticks++;
    outb(0x20U, 0x20U);
}

static void kbd_ring_push(char c) {
    uint32_t next = (kbd_head + 1U) % KBD_RING_SIZE;
    if (next != kbd_tail) {
        kbd_ring[kbd_head] = c;
        kbd_head = next;
    }
}

static int kbd_ring_pop(char *out) {
    if (kbd_head == kbd_tail) {
        return 0;
    }
    *out = kbd_ring[kbd_tail];
    kbd_tail = (kbd_tail + 1U) % KBD_RING_SIZE;
    return 1;
}

void kbd_irq_handler(void) {
    uint8_t sc = inb(KBD_DATA_PORT);
    kbd_irq_count++;

    if (sc == 0xE0U) {
        kbd_e0_prefix = 1U;
        outb(0x20U, 0x20U);
        return;
    }

    if (kbd_e0_prefix != 0U) {
        kbd_e0_prefix = 0U;
        if (sc == 0x1CU) {
            kbd_ring_push('\n');
        } else if (sc == 0x35U) {
            kbd_ring_push('/');
        }
        outb(0x20U, 0x20U);
        return;
    }

    if (sc == 0x2AU) {
        kbd_shift_mask |= 0x01U;
    } else if (sc == 0x36U) {
        kbd_shift_mask |= 0x02U;
    } else if (sc == 0xAAU) {
        kbd_shift_mask &= (uint8_t)~0x01U;
    } else if (sc == 0xB6U) {
        kbd_shift_mask &= (uint8_t)~0x02U;
    } else if ((sc & 0x80U) == 0U && sc < 128U) {
        char ch = (kbd_shift_mask != 0U) ? scancode_shift[sc] : scancode_normal[sc];
        if (ch != 0) {
            kbd_ring_push(ch);
        }
    }
    outb(0x20U, 0x20U);
}

static void kbd_drain_controller(void) {
    while ((inb(KBD_STATUS_PORT) & 0x01U) != 0U) {
        (void)inb(KBD_DATA_PORT);
    }
}

static void store_u32_chars(char *dst, uint32_t reg) {
    dst[0] = (char)(reg & 0xFFU);
    dst[1] = (char)((reg >> 8) & 0xFFU);
    dst[2] = (char)((reg >> 16) & 0xFFU);
    dst[3] = (char)((reg >> 24) & 0xFFU);
}

static void read_cpuid_vendor(char out[13]) {
    uint32_t eax = 0U, ebx = 0U, ecx = 0U, edx = 0U;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0));
    store_u32_chars(out + 0, ebx);
    store_u32_chars(out + 4, edx);
    store_u32_chars(out + 8, ecx);
    out[12] = '\0';
}

static void trigger_gp_fault(void) {
    /* Load out-of-range GDT selector 0x28 into FS to trigger #GP (vec=13, err=0x28) */
    __asm__ volatile("mov $0x28, %%ax; mov %%ax, %%fs" : : : "eax");
}

void kmain(void) {
    serial_init();
    serial_puts("X86_KERNEL_START\n");
    if (vga_self_test_scroll()) {
        serial_puts("VGA_SCROLL_OK\n");
    }

    char vendor[13];
    read_cpuid_vendor(vendor);
    serial_puts("CPUID=");
    serial_puts(vendor);
    serial_puts("\n");

    parse_e820_memory_map();

    uint32_t f1 = alloc_phys_frames(1U);
    uint32_t f2 = alloc_phys_frames(1U);
    if (f1 != 0U && f2 - f1 == 4096U) {
        serial_puts("FRAME_ALLOC_OK base=");
        serial_put_hex32(f1);
        serial_puts("\n");
    }
    if (alloc_phys_frames(0U) == 0U && alloc_phys_frames(0x00400000U) == 0U) {
        serial_puts("FRAME_GUARD_OK\n");
    }

    for (size_t i = 0U; i < 256U; i++) {
        idt_set_gate((uint8_t)i, (uint32_t)(uintptr_t)isr_default_stub);
    }
    for (size_t i = 0U; i < 32U; i++) {
        idt_set_gate((uint8_t)i, isr_stub_table[i]);
    }
    pic_remap();
    idt_set_gate(32U, (uint32_t)(uintptr_t)irq0_pit_stub);
    idt_set_gate(33U, (uint32_t)(uintptr_t)irq1_kbd_stub);

    IdtPtr idtr;
    idtr.limit = (uint16_t)(sizeof(idt) - 1U);
    idtr.base = (uint32_t)(uintptr_t)&idt[0];
    idt_load(&idtr);

    __asm__ volatile("int $0x03");
    if (bp_exceptions != 1U) {
        serial_puts("EXC_BP_FAIL\n");
        for (;;) {
            __asm__ volatile("cli; hlt");
        }
    }

    kbd_drain_controller();
    pit_init_100hz();
    __asm__ volatile("sti");

    while (pit_ticks < 5U) {
        __asm__ volatile("hlt");
    }
    serial_puts("PIT_TICKS=5\n");

    serial_puts("KBD_READY\n");
    vga_puts("kbd> ");
    char line[64];
    size_t len = 0U;
    for (;;) {
        char ch = 0;
        if (!kbd_ring_pop(&ch)) {
            __asm__ volatile("hlt");
            continue;
        }
        if (ch == '\n') {
            vga_putc('\n');
            line[len] = '\0';
            break;
        }
        if (ch == '\b') {
            if (len > 0U) {
                len--;
                vga_putc('\b');
            }
            continue;
        }
        if (len + 1U < sizeof(line)) {
            line[len++] = ch;
            vga_putc(ch);
        }
    }

    if (str_eq(line, "gp")) {
        trigger_gp_fault();
    }

    serial_puts("KBD_IRQ_COUNT=");
    serial_put_u32(kbd_irq_count);
    serial_puts("\n");
    serial_puts("KBD_LINE=");
    serial_puts(line);
    serial_puts("\n");
    serial_puts("KERNEL_BOOT_PASS\n");
    for (;;) {
        __asm__ volatile("hlt");
    }
}
