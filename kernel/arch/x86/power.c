#include "kernel/arch/x86/power.h"

#include "kernel/arch/x86/interrupts.h"
#include "kernel/arch/x86/io.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/console.h"
#include "kernel/lib/string.h"
#include "kernel/memory/physical.h"
#include <stdint.h>

#define SCI_EN  0x0001
#define GBL_RLS 0x0004
#define SLP_TYP 0x1C00
#define SLP_EN  0x2000

typedef struct {
    char signature[8];
    uint8_t checksum, oem[6], revision;
    uint32_t rsdt, length;
    uint64_t xsdt;
    uint8_t extended_checksum, reserved[3];
} __attribute__((packed)) RSDP;

typedef struct {
    char signature[4];
    uint32_t length;
    uint8_t metadata[28];
} __attribute__((packed)) SDT;

typedef struct {
    uint8_t space, width, offset, access;
    uint64_t address;
} __attribute__((packed)) GAS;

/* Fixed ACPI Description Table, through X_PM1b_CNT_BLK. */
typedef struct {
    SDT header;
    uint32_t facs, dsdt;
    uint8_t profile[4];
    uint32_t smi_cmd;
    uint8_t enable, disable, s4bios, pstate;
    uint32_t pm1a_evt, pm1b_evt, pm1a_cnt, pm1b_cnt;
    uint8_t other_blocks[16], evt_len, cnt_len, reserved[22];
    uint32_t flags;
    uint8_t reset_and_facs[24];
    uint64_t x_dsdt;
    GAS x_pm1a_evt, x_pm1b_evt, x_pm1a_cnt, x_pm1b_cnt;
} __attribute__((packed)) FADT;

/* Only these values survive paging. Do not switch the BIOS to ACPI at boot. */
static uint16_t pm1a, pm1b, smi_cmd;
static uint8_t acpi_enable, acpi_disable, type_a, type_b;
static char* power_error = "ACPI not initialized";

static int checksum_ok(const void* bytes,unsigned int length)
{
    const uint8_t* p = bytes;
    uint8_t sum = 0;
    for(unsigned int i=0;i<length;i++) sum += p[i];
    return sum==0;
}

static const RSDP* scan_rsdp(unsigned int start,unsigned int end)
{
    for(unsigned int addr=start;addr+20<=end;addr+=16)
    {
        const RSDP* r = (const RSDP*)addr;
        if(memcmp(r,"RSD PTR ",8) || !checksum_ok(r,20)) continue;
        if(r->revision<2 || (addr+sizeof(*r)<=end && r->length>=sizeof(*r) &&
           r->length<=end-addr && checksum_ok(r,r->length))) return r;
    }
    return 0;
}

static const SDT* table_at(uint64_t address,const char* signature)
{
    if(address>UINT32_MAX || !pmm_firmware_range(address,sizeof(SDT))) return 0;
    const SDT* t = (const SDT*)(uint32_t)address;
    if(memcmp(t,signature,4) || t->length<sizeof(SDT) || t->length>1024*1024 ||
       !pmm_firmware_range(address,t->length) || !checksum_ok(t,t->length)) return 0;
    return t;
}

static const SDT* next_table(const SDT* root,const char* signature,unsigned int* pos)
{
    unsigned int width = root->signature[0]=='X' ? 8 : 4;
    while(*pos+width<=root->length)
    {
        uint64_t address = 0;
        memcpy(&address,(const uint8_t*)root+*pos,width);
        *pos += width;
        const SDT* t = table_at(address,signature);
        if(t) return t;
    }
    return 0;
}

/* AML Zero/One and Byte, Word, DWord or QWord constants. */
static unsigned int aml_integer(const uint8_t** cursor,const uint8_t* end)
{
    if(*cursor>=end) return UINT32_MAX;
    uint8_t op = *(*cursor)++;
    if(op<=1) return op;
    int size = op==0x0A ? 1 : op==0x0B ? 2 : op==0x0C ? 4 : op==0x0E ? 8 : 0;
    if(!size || end-*cursor<size) return UINT32_MAX;
    uint64_t value = 0;
    memcpy(&value,*cursor,size);
    *cursor += size;
    return value>UINT16_MAX ? UINT32_MAX : (unsigned int)value;
}

/* Recognize only static Name (\_S5, Package (...)) definitions, not references
   or methods. PkgLength includes its own variable-length encoding. */
static int find_s5(const SDT* table)
{
    const uint8_t* end = (const uint8_t*)table+table->length;
    for(const uint8_t* op=(const uint8_t*)(table+1);end-op>=9;op++)
    {
        if(*op!=0x08) continue;
        const uint8_t* name = op+1;
        if(*name=='\\') name++;
        if(memcmp(name,"_S5_",4) || name[4]!=0x12) continue;
        const uint8_t* pkg = name+5;
        unsigned int extra = pkg[0]>>6;
        if((unsigned int)(end-pkg)<=extra) continue;
        unsigned int length = pkg[0] & (extra ? 0x0F : 0x3F);
        for(unsigned int i=0;i<extra;i++) length |= (unsigned int)pkg[i+1]<<(4+8*i);
        if(length<=extra+2 || length>(unsigned int)(end-pkg)) continue;
        const uint8_t* p = pkg+1+extra;
        unsigned int count = *p++;
        if(!count) continue;
        unsigned int a = aml_integer(&p,pkg+length);
        unsigned int b = count==1 ? a>>8 : aml_integer(&p,pkg+length);
        if(count==1) a &= 0xFF; /* Some firmware packs both types in one Word. */
        if(a>7 || b>7) continue;
        type_a = a;
        type_b = b;
        return 1;
    }
    return 0;
}

static unsigned int control_port(const GAS* reg,unsigned int legacy)
{
    if(!reg->address) return legacy;
    if(reg->space!=1 || reg->offset || reg->width<16 || reg->address>0xFFFE)
        return UINT32_MAX;
    return reg->address;
}

static char* probe_power(void)
{
    unsigned int ebda = *(volatile uint16_t*)0x40E<<4;
    const RSDP* r = 0;
    if(ebda>=0x80000 && ebda<=0x9FC00) r = scan_rsdp(ebda,ebda+1024);
    if(!r) r = scan_rsdp(0xE0000,0x100000);
    if(!r) return "no valid ACPI RSDP";

    const SDT* root = r->revision>=2 ? table_at(r->xsdt,"XSDT") : 0;
    if(!root) root = table_at(r->rsdt,"RSDT");
    if(!root) return "no valid ACPI root table";
    unsigned int pos = sizeof(SDT);
    const FADT* f = (const FADT*)next_table(root,"FACP",&pos);
    if(!f || f->header.length<116) return "no valid ACPI FADT";
    if((f->flags&(1U<<20)) || f->cnt_len<2) return "unsupported ACPI sleep registers";

    unsigned int a = f->pm1a_cnt, b = f->pm1b_cnt;
    if(f->header.length>=sizeof(FADT))
    {
        a = control_port(&f->x_pm1a_cnt,a);
        b = control_port(&f->x_pm1b_cnt,b);
    }
    if(!a || a>0xFFFE || b>0xFFFE) return "unsupported ACPI PM1 control ports";
    pm1a = a;
    pm1b = b;
    if(f->smi_cmd>UINT16_MAX) return "invalid ACPI SMI command port";
    smi_cmd = f->smi_cmd;
    acpi_enable = f->enable;
    acpi_disable = f->disable;

    const SDT* aml = f->header.length>=148 ? table_at(f->x_dsdt,"DSDT") : 0;
    if(!aml) aml = table_at(f->dsdt,"DSDT");
    if(!aml) return "no valid ACPI DSDT";
    if(find_s5(aml)) return 0;
    pos = sizeof(SDT);
    while((aml=next_table(root,"SSDT",&pos)))
        if(find_s5(aml)) return 0;
    return "no supported ACPI _S5 package";
}

void power_init(void)
{
    power_error = probe_power();
}


void system_reboot()
{

    unsigned char status;


    asm volatile("cli");


    do
    {

        status = inb(0x64);

    } while(status&0x02);


    outb(0x64,0xFE);


    while(1)
    {

        asm volatile("hlt");

    }
}



void system_shutdown(void)
{
    if(power_error)
    {
        print("Shutdown failed: ");
        println(power_error);
        return;
    }

    /* A zero SMI_CMD means there is no legacy-to-ACPI mode switch. */
    int switch_mode = smi_cmd && !(inw(pm1a)&SCI_EN);
    if(switch_mode)
    {
        if(!acpi_enable)
        {
            println("Shutdown failed: cannot enable ACPI");
            return;
        }
        outb(smi_cmd,acpi_enable);
        unsigned int start = timer_get_ticks();
        for(unsigned int i=0;!(inw(pm1a)&SCI_EN);i++)
        {
            if(i>=3000000 || timer_get_ticks()-start>=3*TIMER_FREQUENCY)
            {
                println("Shutdown failed: ACPI enable timed out");
                return;
            }
            asm volatile("pause");
        }
    }

    uint16_t a = inw(pm1a);
    uint16_t b = pm1b ? inw(pm1b) : 0;
    if(a==UINT16_MAX || b==UINT16_MAX)
    {
        if(switch_mode && acpi_disable) outb(smi_cmd,acpi_disable);
        println("Shutdown failed: ACPI PM1 port not responding");
        return;
    }

    /* Program both sleep types before asserting SLP_EN. Do not replay the
       write-only global lock release bit or overwrite unrelated control bits. */
    uint16_t keep = ~(SLP_TYP|SLP_EN|GBL_RLS);
    a = (a&keep) | (type_a<<10);
    b = (b&keep) | (type_b<<10);
    unsigned int flags = irq_save();
    outw(pm1a,a);
    if(pm1b) outw(pm1b,b);
    outw(pm1a,a|SLP_EN);
    if(pm1b) outw(pm1b,b|SLP_EN);
    irq_restore(flags);

    /* A rejected request must not turn shutdown into an irreversible halt. */
    unsigned int start = timer_get_ticks();
    for(unsigned int i=0;i<100000000 && timer_get_ticks()-start<TIMER_FREQUENCY;i++)
        asm volatile("pause");
    if(switch_mode && acpi_disable) outb(smi_cmd,acpi_disable);
    println("Shutdown failed: ACPI S5 did not power off");
}



void system_halt()
{

    asm volatile("cli");


    while(1)
    {

        asm volatile("hlt");

    }
}
