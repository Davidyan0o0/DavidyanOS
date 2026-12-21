#include "drivers/net/ne2k.h"

#include "kernel/arch/x86/io.h"
#include "kernel/lib/string.h"

#define NE2K_BASE 0x300
#define NE2K_CMD 0x00
#define NE2K_PSTART 0x01
#define NE2K_PSTOP 0x02
#define NE2K_BNRY 0x03
#define NE2K_TPSR 0x04
#define NE2K_TBCR0 0x05
#define NE2K_TBCR1 0x06
#define NE2K_ISR 0x07
#define NE2K_RSAR0 0x08
#define NE2K_RSAR1 0x09
#define NE2K_RBCR0 0x0A
#define NE2K_RBCR1 0x0B
#define NE2K_RCR 0x0C
#define NE2K_TCR 0x0D
#define NE2K_DCR 0x0E
#define NE2K_IMR 0x0F
#define NE2K_DATA 0x10
#define NE2K_RESET 0x1F

#define NE2K_PAR0 0x01
#define NE2K_CURR 0x07
#define NE2K_MAR0 0x08

#define ISR_RX 0x01
#define ISR_TX 0x02
#define ISR_RX_ERR 0x04
#define ISR_TX_ERR 0x08
#define ISR_OVERFLOW 0x10
#define ISR_DMA_DONE 0x40
#define ISR_RESET 0x80

#define NE2K_PAGE_TX 0x40
#define NE2K_PAGE_RX_START 0x46
#define NE2K_PAGE_RX_STOP 0x80
#define RX_PAGES (NE2K_PAGE_RX_STOP-NE2K_PAGE_RX_START)

static unsigned int present = 0;
static unsigned int tx_packets = 0;
static unsigned int rx_packets = 0;
static unsigned int last_status = 0;
static unsigned char mac_addr[6];

static int wait_status(unsigned char mask)
{
    unsigned int i;

    /* Initialization runs before timer interrupts are enabled. */
    for(i=0;i<10000;i++)
    {
        last_status = inb(NE2K_BASE+NE2K_ISR);
        if(last_status==0xFF)
        {
            break;
        }
        if(last_status&mask)
        {
            return 1;
        }
    }
    return 0;
}

static void start_dma(unsigned int address,unsigned int length,unsigned char command)
{
    /* The NIC transfers words, even for odd-sized frames. */
    length = (length+1)&~1U;
    outb(NE2K_BASE+NE2K_CMD,0x22);
    outb(NE2K_BASE+NE2K_ISR,ISR_DMA_DONE);
    outb(NE2K_BASE+NE2K_RBCR0,(unsigned char)(length&0xFF));
    outb(NE2K_BASE+NE2K_RBCR1,(unsigned char)(length>>8));
    outb(NE2K_BASE+NE2K_RSAR0,(unsigned char)(address&0xFF));
    outb(NE2K_BASE+NE2K_RSAR1,(unsigned char)(address>>8));
    outb(NE2K_BASE+NE2K_CMD,command);
}

static int remote_read(unsigned int address,unsigned int length,unsigned char* out)
{
    start_dma(address,length,0x0A);
    insw(NE2K_BASE+NE2K_DATA,out,length/2);
    if(length&1)
    {
        out[length-1] = (unsigned char)inw(NE2K_BASE+NE2K_DATA);
    }
    return wait_status(ISR_DMA_DONE);
}

/* After an overwrite or corrupt header, discard the entire ring rather
   than following an untrusted next page. TX is synchronous. */
static void restart_ring(void)
{
    unsigned int i;

    outb(NE2K_BASE+NE2K_CMD,0x21);
    outb(NE2K_BASE+NE2K_RBCR0,0);
    outb(NE2K_BASE+NE2K_RBCR1,0);
    outb(NE2K_BASE+NE2K_RCR,0x20);
    outb(NE2K_BASE+NE2K_TCR,0x02);
    outb(NE2K_BASE+NE2K_PSTART,NE2K_PAGE_RX_START);
    outb(NE2K_BASE+NE2K_PSTOP,NE2K_PAGE_RX_STOP);
    outb(NE2K_BASE+NE2K_BNRY,NE2K_PAGE_RX_START);
    outb(NE2K_BASE+NE2K_CMD,0x61);
    for(i=0;i<6;i++)
    {
        outb(NE2K_BASE+NE2K_PAR0+i,mac_addr[i]);
    }
    for(i=0;i<8;i++)
    {
        outb(NE2K_BASE+NE2K_MAR0+i,0);
    }
    outb(NE2K_BASE+NE2K_CURR,NE2K_PAGE_RX_START+1);

    outb(NE2K_BASE+NE2K_CMD,0x21);
    outb(NE2K_BASE+NE2K_ISR,0xFF);
    outb(NE2K_BASE+NE2K_CMD,0x22);
    outb(NE2K_BASE+NE2K_RCR,0x04);
    outb(NE2K_BASE+NE2K_TCR,0x00);
}

void ne2k_init()
{
    unsigned char prom[32];
    unsigned int i;
    unsigned int nonzero = 0;

    present = 0;
    tx_packets = 0;
    rx_packets = 0;
    memset(mac_addr,0,sizeof(mac_addr));

    outb(NE2K_BASE+NE2K_RESET,inb(NE2K_BASE+NE2K_RESET));
    outb(NE2K_BASE+NE2K_CMD,0x21);
    if(!wait_status(ISR_RESET))
    {
        return;
    }
    outb(NE2K_BASE+NE2K_IMR,0);
    outb(NE2K_BASE+NE2K_DCR,0x49);
    outb(NE2K_BASE+NE2K_RCR,0x20);
    outb(NE2K_BASE+NE2K_TCR,0x02);
    if(!remote_read(0,sizeof(prom),prom))
    {
        return;
    }
    for(i=0;i<6;i++)
    {
        mac_addr[i] = prom[i*2];
        nonzero |= mac_addr[i];
    }
    if(!nonzero || (mac_addr[0]&1))
    {
        return;
    }

    restart_ring();
    present = 1;
}

unsigned int ne2k_present()
{
    return present;
}

unsigned char* ne2k_mac()
{
    return mac_addr;
}

unsigned int ne2k_tx_count()
{
    return tx_packets;
}

unsigned int ne2k_rx_count()
{
    return rx_packets;
}

unsigned int ne2k_last_status()
{
    return last_status;
}

int ne2k_send(unsigned char* data,unsigned int length)
{
    unsigned int bytes = length<60 ? 60 : length;
    unsigned int i;

    if(!present || !data || length<14 || length>NE2K_PACKET_MAX)
    {
        return 0;
    }

    outb(NE2K_BASE+NE2K_ISR,ISR_TX|ISR_TX_ERR);
    start_dma(NE2K_PAGE_TX*256,bytes,0x12);
    outsw(NE2K_BASE+NE2K_DATA,data,length/2);
    if(length&1)
    {
        outw(NE2K_BASE+NE2K_DATA,data[length-1]);
    }
    for(i=length+(length&1);i<bytes;i+=2)
    {
        outw(NE2K_BASE+NE2K_DATA,0);
    }
    if(!wait_status(ISR_DMA_DONE))
    {
        restart_ring();
        return 0;
    }

    outb(NE2K_BASE+NE2K_TPSR,NE2K_PAGE_TX);
    outb(NE2K_BASE+NE2K_TBCR0,(unsigned char)bytes);
    outb(NE2K_BASE+NE2K_TBCR1,(unsigned char)(bytes>>8));
    outb(NE2K_BASE+NE2K_CMD,0x26);
    if(!wait_status(ISR_TX|ISR_TX_ERR) || (last_status&ISR_TX_ERR))
    {
        restart_ring();
        return 0;
    }
    tx_packets++;
    return 1;
}

int ne2k_poll(unsigned char* buffer,unsigned int* length)
{
    unsigned char header[4];
    unsigned int capacity,page,current,count,pages,next,address,first;
    int received = 0;

    if(!present || !buffer || !length)
    {
        return 0;
    }
    capacity = *length;
    *length = 0;
    last_status = inb(NE2K_BASE+NE2K_ISR);
    if(last_status&ISR_OVERFLOW)
    {
        goto reset;
    }
    outb(NE2K_BASE+NE2K_ISR,ISR_RX|ISR_RX_ERR);

    /* BNRY names the last released page, CURR the NIC's next write page.
       Always compare them: several packets may share one RX status bit. */
    page = inb(NE2K_BASE+NE2K_BNRY);
    outb(NE2K_BASE+NE2K_CMD,0x62);
    current = inb(NE2K_BASE+NE2K_CURR);
    outb(NE2K_BASE+NE2K_CMD,0x22);
    if(page<NE2K_PAGE_RX_START || page>=NE2K_PAGE_RX_STOP ||
       current<NE2K_PAGE_RX_START || current>=NE2K_PAGE_RX_STOP)
    {
        goto reset;
    }
    if(++page==NE2K_PAGE_RX_STOP)
    {
        page = NE2K_PAGE_RX_START;
    }
    if(page==current)
    {
        return 0;
    }
    if(!remote_read(page*256,sizeof(header),header))
    {
        goto reset;
    }

    /* The little-endian count includes four FCS bytes, not the ring header. */
    count = header[2] + ((unsigned int)header[3]<<8);
    if(count<64 || count>NE2K_PACKET_MAX+4)
    {
        goto reset;
    }
    pages = (count+sizeof(header)+255)/256;
    if(current<page)
    {
        current += RX_PAGES;
    }
    next = page+pages;
    if(next>current)
    {
        goto reset;
    }
    if(next>=NE2K_PAGE_RX_STOP)
    {
        next -= RX_PAGES;
    }
    if(header[1]!=next)
    {
        goto reset;
    }

    count -= 4;
    if((header[0]&0x1F)==1 && count<=capacity)
    {
        address = page*256+sizeof(header);
        first = NE2K_PAGE_RX_STOP*256-address;
        if(first>count)
        {
            first = count;
        }
        if(!remote_read(address,first,buffer) ||
           (first<count && !remote_read(NE2K_PAGE_RX_START*256,count-first,buffer+first)) ||
           (last_status&ISR_OVERFLOW))
        {
            goto reset;
        }
        *length = count;
        rx_packets++;
        received = 1;
    }
    outb(NE2K_BASE+NE2K_BNRY,next==NE2K_PAGE_RX_START ? NE2K_PAGE_RX_STOP-1 : next-1);
    return received ? 1 : -1;

reset:
    restart_ring();
    return -1;
}
