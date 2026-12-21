#ifndef X86_INTERRUPTS_H
#define X86_INTERRUPTS_H

/* Uniprocessor critical sections may also be entered with IF already clear. */
static inline unsigned int irq_save(void)
{
    unsigned int flags;
    asm volatile("pushfl; popl %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static inline void irq_restore(unsigned int flags)
{
    asm volatile("pushl %0; popfl" :: "r"(flags) : "memory", "cc");
}

#endif
