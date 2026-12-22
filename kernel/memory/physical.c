#include "kernel/memory/physical.h"
#include "kernel/arch/x86/interrupts.h"
#include "kernel/lib/string.h"
#include "kernel/console.h"

typedef unsigned long long U64;
typedef struct {
    U64 base, length;
    unsigned int type, attributes;
} __attribute__((packed)) E820_ENTRY;

static const E820_ENTRY* const map = (const E820_ENTRY*)0x5004;
static unsigned int count;

/* One bit per 4 KiB frame in the non-PAE physical address space. */
#define LIMIT (1ULL<<32)
#define WORDS (1U<<15)
#define MAP_BYTES (WORDS * sizeof(unsigned int))
static unsigned int *usable, *available;
static unsigned int total, remaining, hint;
extern char _heap_end;

static U64 end_of(const E820_ENTRY* e)
{
    if(e->base>=LIMIT || e->length>LIMIT-e->base) return LIMIT;
    return e->base+e->length;
}

/* Validate firmware table spans before following physical pointers at boot.
   Legacy BIOS ROM need not have its own E820 record. */
int pmm_firmware_range(unsigned int address,unsigned int bytes)
{
    U64 end = (U64)address+bytes;
    if(address<PAGE_SIZE || !bytes || end>LIMIT) return 0;
    if(address>=0xE0000 && end<=0x100000) return 1;
    for(unsigned int i=0;i<count;i++)
    {
        const E820_ENTRY* e = map+i;
        if((e->attributes&1) && e->type>=1 && e->type<=4 &&
           e->base<=address && end_of(e)>=end) return 1;
    }
    return 0;
}

static int can_store_maps(unsigned int base)
{
    unsigned int end = base+2*MAP_BYTES;
    int found = 0;
    for(unsigned int i=0;i<count;i++)
    {
        const E820_ENTRY* e = map+i;
        if(!(e->attributes&1) || !e->length || e->base>=end || end_of(e)<=base) continue;
        if(e->type!=1) return 0;
        if(e->base<=base && end_of(e)>=end) found = 1;
    }
    return found;
}

int pmm_init(void)
{
    count = *(const unsigned int*)0x5000;
    if(!count || count>128) return 0;

    /* The linked kernel, BSS and small heap are now above the 1 MiB line. */
    unsigned int first = (unsigned int)&_heap_end;
    unsigned int base = first;
    while(base+2*MAP_BYTES<=BOOTSTRAP_LIMIT && !can_store_maps(base)) base += PAGE_SIZE;
    if(base+2*MAP_BYTES>BOOTSTRAP_LIMIT) return 0;
    usable = (unsigned int*)base;
    available = usable+WORDS;
    memset(usable,0,MAP_BYTES);

    /* Add whole RAM pages first. Any overlap with reserved bytes wins. */
    for(int pass=0;pass<2;pass++)
    {
        for(unsigned int i=0;i<count;i++)
        {
            const E820_ENTRY* e = map+i;
            if(!(e->attributes&1) || !e->length || e->base>=LIMIT || (e->type!=1)!=pass) continue;
            unsigned int start = (e->base+(pass ? 0 : PAGE_SIZE-1))>>12;
            unsigned int end = (end_of(e)+(pass ? PAGE_SIZE-1 : 0))>>12;
            if(start<first/PAGE_SIZE) start = first/PAGE_SIZE;
            for(unsigned int p=start;p<end;p++)
            {
                unsigned int bit = 1U<<(p%32);
                if(pass) usable[p/32] &= ~bit;
                else usable[p/32] |= bit;
            }
        }
    }
    for(unsigned int addr=base;addr<base+2*MAP_BYTES;addr+=PAGE_SIZE)
    {
        unsigned int p = addr/PAGE_SIZE;
        usable[p/32] &= ~(1U<<(p%32));
    }
    memcpy(available,usable,MAP_BYTES);
    for(unsigned int i=0;i<WORDS;i++)
        for(unsigned int bits=usable[i];bits;bits&=bits-1) total++;
    remaining = total;
    return total!=0;
}

unsigned int pmm_alloc(void)
{
    unsigned int flags = irq_save();
    if(!remaining)
    {
        irq_restore(flags);
        return 0;
    }
    while(!available[hint]) hint++;
    unsigned int bit = __builtin_ctz(available[hint]);
    unsigned int address = (hint*32+bit)*PAGE_SIZE;
    available[hint] &= ~(1U<<bit);
    remaining--;
    irq_restore(flags);
    return address;
}

int pmm_free(unsigned int address)
{
    if(address%PAGE_SIZE) return 0;
    unsigned int word = address/PAGE_SIZE/32;
    unsigned int bit = 1U<<((address/PAGE_SIZE)%32);
    unsigned int flags = irq_save();
    int allocated = (usable[word]&bit) && !(available[word]&bit);
    if(allocated)
    {
        available[word] |= bit;
        remaining++;
        if(word<hint) hint = word;
    }
    irq_restore(flags);
    return allocated;
}

unsigned int pmm_total_pages(void) { return total; }
unsigned int pmm_free_pages(void) { return remaining; }

void pmm_print_map(void)
{
    println("BIOS E820: base (high:low), length (high:low), type");
    for(unsigned int i=0;i<count;i++)
    {
        const E820_ENTRY* e = map+i;
        print_hex(e->base>>32); print(":"); print_hex(e->base);
        print("  "); print_hex(e->length>>32); print(":"); print_hex(e->length);
        print("  "); print_uint(e->type);
        println(!(e->attributes&1) ? " disabled" : e->type==1 ? " RAM" : " reserved");
    }
}
