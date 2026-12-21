#include "kernel/arch/x86/gdt.h"

/* Flat kernel and user segments. The last descriptor is the CPU's single TSS. */
static unsigned long long gdt[] = {
    0, 0x00CF9A000000FFFFULL, 0x00CF92000000FFFFULL,
    0x00CFFA000000FFFFULL, 0x00CFF2000000FFFFULL, 0
};

static struct {
    unsigned int previous, esp0, ss0, unused[22];
    unsigned short trap, io_map;
} tss;
_Static_assert(sizeof(tss)==104,"32-bit TSS layout");

void gdt_init(void)
{
    unsigned int base = (unsigned int)&tss;
    tss.ss0 = 0x10;
    tss.io_map = sizeof(tss); /* No user access to I/O ports. */
    gdt[5] = (sizeof(tss)-1) | ((unsigned long long)(base&0xFFFFFF)<<16) |
             (0x89ULL<<40) | ((unsigned long long)(base>>24)<<56);
    struct {
        unsigned short limit;
        unsigned int address;
    } __attribute__((packed)) gdtr = { sizeof(gdt)-1,(unsigned int)gdt };
    /* Selectors 0x08/0x10 match the loader's live CS and data segments. */
    asm volatile("lgdt %0; ltr %w1" :: "m"(gdtr),"r"(0x28) : "memory");
}

void gdt_set_kernel_stack(unsigned int top)
{
    tss.esp0 = top;
}
