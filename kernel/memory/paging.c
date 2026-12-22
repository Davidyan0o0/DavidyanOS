#include "kernel/memory/paging.h"
#include "kernel/arch/x86/interrupts.h"
#include "kernel/lib/string.h"

#define PRESENT 1U
#define WRITE 2U
#define FRAME 0xFFFFF000U
/* Software PTE bits mark allocation boundaries; never release a partial run. */
#define FIRST 0x200U
#define LAST  0x400U
#define VM_BASE 0xC0000000U
#define VM_TABLES 64U
#define VM_PAGES (VM_TABLES*1024U)

static unsigned int* const directory = (unsigned int*)0xFFFFF000;
static unsigned int* const entries = (unsigned int*)0xFFC00000;
static unsigned short usage[VM_TABLES];
static unsigned int mapped;
static unsigned int master_cr3;
extern char _kernel_start, _data_start, _heap_end;

static void invalidate(unsigned int address)
{
    asm volatile("invlpg (%0)" :: "r"(address) : "memory");
}

int paging_init(void)
{
    unsigned int* pd = (unsigned int*)pmm_alloc();
    unsigned int* low = (unsigned int*)pmm_alloc();
    if(!pd || !low)
    {
        if(pd) pmm_free((unsigned int)pd);
        return 0;
    }
    memset(pd,0,PAGE_SIZE);
    low[0] = 0;
    for(unsigned int i=1;i<BOOTSTRAP_LIMIT/PAGE_SIZE;i++)
    {
        unsigned int address = i*PAGE_SIZE;
        int readonly = address>=(unsigned int)&_kernel_start && address<(unsigned int)&_data_start;
        low[i] = address|PRESENT|(readonly ? 0 : WRITE);
    }
    pd[0] = (unsigned int)low|PRESENT|WRITE;
    /* Recursive PDE: all current PTEs are addressable at 0xFFC00000. */
    pd[1023] = (unsigned int)pd|PRESENT|WRITE;
    unsigned int cr0;
    master_cr3 = (unsigned int)pd;
    asm volatile("mov %0,%%cr3" :: "r"(master_cr3) : "memory");
    asm volatile("mov %%cr0,%0" : "=r"(cr0));
    asm volatile("mov %0,%%cr0" :: "r"(cr0|0x80010000U) : "memory"); /* PG + WP */
    return 1;
}

unsigned int vm_physical(void* pointer)
{
    unsigned int address = (unsigned int)pointer;
    unsigned int flags = irq_save();
    unsigned int pte = directory[address>>22]&PRESENT ? entries[address>>12] : 0;
    irq_restore(flags);
    return pte&PRESENT ? (pte&FRAME)|(address&~FRAME) : 0;
}

static void release(unsigned int start,unsigned int pages)
{
    for(unsigned int i=0;i<pages;i++)
    {
        unsigned int page = start+i;
        unsigned int d = page/1024;
        unsigned int frame = entries[page]&FRAME;
        entries[page] = 0;
        invalidate(page*PAGE_SIZE);
        pmm_free(frame);
        if(--usage[d-(VM_BASE>>22)]==0)
        {
            frame = directory[d]&FRAME;
            directory[d] = 0;
            invalidate((unsigned int)&entries[d*1024]);
            pmm_free(frame);
        }
    }
    mapped -= pages;
}

void* vm_alloc(unsigned int pages)
{
    if(!pages || pages>VM_PAGES) return 0;
    unsigned int flags = irq_save();
    unsigned int start = VM_BASE/PAGE_SIZE;
    unsigned int end = start+VM_PAGES;
    unsigned int page;
    for(page=start;page<end && page-start<pages;page++)
    {
        if((directory[page/1024]&PRESENT) && (entries[page]&PRESENT)) start = page+1;
    }
    if(page-start<pages || pages>pmm_free_pages())
    {
        irq_restore(flags);
        return 0;
    }

    unsigned int i;
    for(i=0;i<pages;i++)
    {
        page = start+i;
        unsigned int d = page/1024;
        unsigned int frame = pmm_alloc();
        if(!frame) break;
        if(!(directory[d]&PRESENT))
        {
            unsigned int table = pmm_alloc();
            if(!table)
            {
                pmm_free(frame);
                break;
            }
            directory[d] = table|PRESENT|WRITE;
            invalidate((unsigned int)&entries[d*1024]);
            memset(&entries[d*1024],0,PAGE_SIZE);
        }
        entries[page] = frame|PRESENT|WRITE|(i==0 ? FIRST : 0)|(i+1==pages ? LAST : 0);
        invalidate(page*PAGE_SIZE);
        usage[d-(VM_BASE>>22)]++;
        mapped++;
    }
    if(i!=pages)
    {
        release(start,i);
        irq_restore(flags);
        return 0;
    }
    irq_restore(flags);
    return memset((void*)(start*PAGE_SIZE),0,pages*PAGE_SIZE);
}

void vm_free(void* base,unsigned int pages)
{
    unsigned int addr = (unsigned int)base;
    if(!pages || pages>VM_PAGES || addr%PAGE_SIZE || addr<VM_BASE ||
       addr>VM_BASE+(VM_PAGES-pages)*PAGE_SIZE) return;

    unsigned int flags = irq_save();
    unsigned int start = addr/PAGE_SIZE;
    for(unsigned int i=0;i<pages;i++)
    {
        unsigned int expected = PRESENT|(i==0 ? FIRST : 0)|(i+1==pages ? LAST : 0);
        if(!(directory[(start+i)/1024]&PRESENT) ||
           (entries[start+i]&(PRESENT|FIRST|LAST))!=expected)
        {
            irq_restore(flags);
            return;
        }
    }
    release(start,pages);
    irq_restore(flags);
}

unsigned int vm_used_pages(void) { return mapped; }

/* The framebuffer uses at most 3 MiB. PCI registers share the remaining
   supervisor-only, uncached space outside vm_alloc. */
#define MMIO_BASE 0xE0000000U
static unsigned int mmio_table[1024] __attribute__((aligned(PAGE_SIZE)));

void* vm_map_mmio(unsigned int physical,unsigned int bytes)
{
    static unsigned int used;
    unsigned int offset = physical%PAGE_SIZE;
    if(physical<BOOTSTRAP_LIMIT || !bytes || bytes>1024*PAGE_SIZE-offset ||
       bytes-1>~physical) return 0;
    unsigned int pages = (offset+bytes+PAGE_SIZE-1)/PAGE_SIZE;
    if(pages>1024-used) return 0;
    if(!used)
    {
        if(directory[MMIO_BASE>>22]) return 0;
        directory[MMIO_BASE>>22] = (unsigned int)mmio_table|PRESENT|WRITE;
    }
    unsigned int base = MMIO_BASE+used*PAGE_SIZE;
    for(unsigned int i=0;i<pages;i++)
    {
        mmio_table[used++] = ((physical&FRAME)+i*PAGE_SIZE)|PRESENT|WRITE|0x18;
        invalidate(base+i*PAGE_SIZE);
    }
    return (void*)(base+offset);
}

/* Called with IRQs masked. Only the master directory changes kernel mappings.
   Refresh shared kernel PDEs before resuming a process after a VM allocation. */
void vm_user_enter(unsigned int* space)
{
    space[0] = directory[0];
    memcpy(space+(VM_BASE>>22),&directory[VM_BASE>>22],(1023-(VM_BASE>>22))*sizeof(unsigned int));
    asm volatile("mov %0,%%cr3" :: "r"(space[1023]&FRAME) : "memory");
}

void vm_user_leave(void)
{
    asm volatile("mov %0,%%cr3" :: "r"(master_cr3) : "memory");
}

int vm_selftest(void)
{
    /* Cross both a PDE boundary and the 4 MiB identity-mapped region. */
    unsigned int before = pmm_free_pages();
    unsigned int pages = 1025;
    unsigned char* p = vm_alloc(pages);
    if(!p) return 0;
    unsigned int cr0;
    asm volatile("mov %%cr0,%0" : "=r"(cr0));
    int ok = (cr0&0x80010000U)==0x80010000U && !(entries[0]&PRESENT) &&
             !(entries[(unsigned int)&_kernel_start/PAGE_SIZE]&WRITE) &&
             vm_physical(p)>=(unsigned int)&_heap_end;
    for(unsigned int i=0;i<pages;i++)
    {
        if(p[i*PAGE_SIZE]) ok = 0;
        p[i*PAGE_SIZE] = (unsigned char)(i+1);
    }
    vm_free(p,pages-1);
    for(unsigned int i=0;i<pages;i++)
        if(!vm_physical(p+i*PAGE_SIZE) || p[i*PAGE_SIZE]!=(unsigned char)(i+1)) ok = 0;
    vm_free(p,pages);
    return ok && !vm_physical(p) && before==pmm_free_pages();
}
