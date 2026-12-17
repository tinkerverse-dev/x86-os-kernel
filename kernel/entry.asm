[bits 32]
section .text.entry
global _start
global idt_load
global isr_default_stub
global irq0_pit_stub
extern kmain
extern pit_irq_handler

_start:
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

irq0_pit_stub:
    pusha
    call pit_irq_handler
    popa
    iretd
