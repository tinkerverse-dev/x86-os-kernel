[bits 32]
section .text.entry
global _start
global idt_load
global isr_default_stub
global isr_stub_table
global irq0_pit_stub
global irq1_kbd_stub
extern kmain
extern isr_exception_handler
extern pit_irq_handler
extern kbd_irq_handler
extern __bss_start
extern __bss_end

_start:
    cld
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    shr ecx, 2
    xor eax, eax
    rep stosd
    call kmain
.hang:
    cli
    hlt
    jmp .hang

idt_load:
    mov eax, [esp + 4]
    lidt [eax]
    ret

isr_default_stub:
    iretd

%macro ISR_NOERR 1
isr_stub_%1:
    push dword 0
    push dword %1
    jmp isr_common_stub
%endmacro

%macro ISR_ERR 1
isr_stub_%1:
    push dword %1
    jmp isr_common_stub
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_NOERR 29
ISR_NOERR 30
ISR_NOERR 31

isr_common_stub:
    pusha
    cld
    push esp
    call isr_exception_handler
    add esp, 4
    popa
    add esp, 8
    iretd

irq0_pit_stub:
    pusha
    cld
    call pit_irq_handler
    popa
    iretd

irq1_kbd_stub:
    pusha
    cld
    call kbd_irq_handler
    popa
    iretd

section .rodata
isr_stub_table:
%assign i 0
%rep 32
    dd isr_stub_%+i
%assign i i+1
%endrep
