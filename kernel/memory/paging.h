#ifndef PAGING_H
#define PAGING_H

#include "kernel/memory/physical.h"

int paging_init(void);
/* Permanent, uncached device mappings during boot, before STI. */
void* vm_map_mmio(unsigned int physical,unsigned int bytes);
void* vm_alloc(unsigned int pages);
void vm_free(void* base,unsigned int pages);
unsigned int vm_physical(void* pointer);
unsigned int vm_used_pages(void);
int vm_selftest(void);

void vm_user_enter(unsigned int* space);
void vm_user_leave(void);

#endif
