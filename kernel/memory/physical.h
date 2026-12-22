#ifndef PHYSICAL_H
#define PHYSICAL_H

#define PAGE_SIZE 4096U
#define BOOTSTRAP_LIMIT 0x400000U

int pmm_init(void);
int pmm_firmware_range(unsigned int address,unsigned int bytes);
unsigned int pmm_alloc(void);
int pmm_free(unsigned int address);
unsigned int pmm_total_pages(void);
unsigned int pmm_free_pages(void);
void pmm_print_map(void);

#endif
