#ifndef GDT_H
#define GDT_H

#define USER_CS 0x1B
#define USER_DS 0x23
void gdt_init(void);
void gdt_set_kernel_stack(unsigned int top);

#endif
