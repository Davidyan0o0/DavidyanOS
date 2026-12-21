#ifndef KERNEL_ELF_H
#define KERNEL_ELF_H

#include "kernel/memory/user.h"

enum { ELF_INVALID = -1, ELF_NO_MEMORY, ELF_OK };

/* Load into a fresh, inactive space. Caller destroys it on any failure. */
int elf_load(USER_SPACE* space,unsigned char* image,unsigned int size,unsigned int* entry);

#endif
