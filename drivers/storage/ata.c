#include "drivers/storage/ata.h"

#include "kernel/arch/x86/io.h"
#include "kernel/arch/x86/timer.h"

#define ATA_PRIMARY_IO 0x1F0
#define ATA_PRIMARY_CTRL 0x3F6
#define ATA_REG_DATA 0
#define ATA_REG_ERROR 1
#define ATA_REG_SECCOUNT 2
#define ATA_REG_LBA0 3
#define ATA_REG_LBA1 4
#define ATA_REG_LBA2 5
#define ATA_REG_HDDEVSEL 6
#define ATA_REG_STATUS 7
#define ATA_REG_COMMAND 7

#define ATA_SR_ERR 0x01
#define ATA_SR_DRQ 0x08
#define ATA_SR_DF 0x20
#define ATA_SR_BSY 0x80

#define ATA_CMD_READ 0x20
#define ATA_CMD_WRITE 0x30
#define ATA_CMD_FLUSH 0xE7
#define ATA_CMD_IDENTIFY 0xEC

static unsigned int last_status = 0;

static void ata_delay()
{
    inb(ATA_PRIMARY_CTRL);
    inb(ATA_PRIMARY_CTRL);
    inb(ATA_PRIMARY_CTRL);
    inb(ATA_PRIMARY_CTRL);
}

static int ata_wait(int require_data)
{
    unsigned int flags;
    asm volatile("pushfl; popl %0" : "=r"(flags));
    unsigned int start = timer_get_ticks();
    for(unsigned int i=0;;i++)
    {
        last_status = inb(ATA_PRIMARY_IO+ATA_REG_STATUS);
        if(!last_status || last_status==0xFF) return 0;
        if(!(last_status&ATA_SR_BSY))
        {
            if(!require_data) return 1;
            if(last_status&(ATA_SR_ERR|ATA_SR_DF)) return 0;
            if(last_status&ATA_SR_DRQ) return 1;
        }
        /* No ticks during early boot. With IRQs enabled, give slow cache
           flushes five seconds rather than timing out at a CPU-dependent rate. */
        if(!(flags&0x200))
        {
            if(i>=1000000) return 0;
        }
        else if((i&1023)==1023)
        {
            if(timer_get_ticks()-start>=5*TIMER_FREQUENCY) return 0;
            asm volatile("hlt" ::: "memory");
        }
    }
}

static void ata_select_lba(unsigned int lba)
{
    outb(ATA_PRIMARY_IO+ATA_REG_HDDEVSEL,(unsigned char)(0xE0|((lba>>24)&0x0F)));
    ata_delay();
    outb(ATA_PRIMARY_IO+ATA_REG_SECCOUNT,1);
    outb(ATA_PRIMARY_IO+ATA_REG_LBA0,(unsigned char)(lba&0xFF));
    outb(ATA_PRIMARY_IO+ATA_REG_LBA1,(unsigned char)((lba>>8)&0xFF));
    outb(ATA_PRIMARY_IO+ATA_REG_LBA2,(unsigned char)((lba>>16)&0xFF));
}

void ata_init()
{
    outb(ATA_PRIMARY_CTRL,0x02);
    ata_identify();
}

int ata_identify()
{
    unsigned short data[256];

    outb(ATA_PRIMARY_IO+ATA_REG_HDDEVSEL,0xA0);
    ata_delay();
    outb(ATA_PRIMARY_IO+ATA_REG_SECCOUNT,0);
    outb(ATA_PRIMARY_IO+ATA_REG_LBA0,0);
    outb(ATA_PRIMARY_IO+ATA_REG_LBA1,0);
    outb(ATA_PRIMARY_IO+ATA_REG_LBA2,0);
    outb(ATA_PRIMARY_IO+ATA_REG_COMMAND,ATA_CMD_IDENTIFY);

    last_status = inb(ATA_PRIMARY_IO+ATA_REG_STATUS);
    if(last_status==0)
    {
        return 0;
    }

    if(!ata_wait(1))
    {
        return 0;
    }

    insw(ATA_PRIMARY_IO+ATA_REG_DATA,data,256);
    return 1;
}

int ata_read_sector(unsigned int lba,unsigned char* buffer)
{
    if(!ata_wait(0))
    {
        return 0;
    }

    ata_select_lba(lba);
    outb(ATA_PRIMARY_IO+ATA_REG_COMMAND,ATA_CMD_READ);

    ata_delay();
    if(!ata_wait(1))
    {
        return 0;
    }

    insw(ATA_PRIMARY_IO+ATA_REG_DATA,buffer,256);
    return 1;
}

int ata_write_sector(unsigned int lba,unsigned char* buffer)
{
    if(!ata_wait(0))
    {
        return 0;
    }

    ata_select_lba(lba);
    outb(ATA_PRIMARY_IO+ATA_REG_COMMAND,ATA_CMD_WRITE);

    ata_delay();
    if(!ata_wait(1))
    {
        return 0;
    }
    outsw(ATA_PRIMARY_IO+ATA_REG_DATA,buffer,256);
    ata_delay();
    if(!ata_wait(0) || (last_status&(ATA_SR_ERR|ATA_SR_DF|ATA_SR_DRQ)))
    {
        return 0;
    }
    outb(ATA_PRIMARY_IO+ATA_REG_COMMAND,ATA_CMD_FLUSH);
    ata_delay();
    return ata_wait(0) && !(last_status&(ATA_SR_ERR|ATA_SR_DF));
}

unsigned int ata_last_status()
{
    return last_status;
}
