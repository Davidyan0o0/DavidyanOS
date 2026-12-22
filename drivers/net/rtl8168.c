#include "drivers/net/nic.h"
#include "kernel/arch/x86/io.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/lib/string.h"

/* RTL8168H/8111H. Older chips sharing PCI ID 8168 use different PHY access. */
enum {
    TX_BASE=0x20, CMD=0x37, TX_POLL=0x38, IMR=0x3C, ISR=0x3E,
    TX_CONFIG=0x40, RX_CONFIG=0x44, CFG9346=0x50, PHY_STATUS=0x6C, PMCH=0x6F,
    MAC_OCP=0xB0, PHY_OCP=0xB8, MCU=0xD3, RX_MAX=0xDA, CPLUS=0xE0,
    MITIGATE=0xE2, RX_BASE=0xE4, TX_MAX=0xEC, MISC=0xF0,
    RX_TX_ENABLE=0x0C, RESET=0x10, RXDV_GATE=1<<19, LINK=2,
    OWN=1U<<31, END_RING=1<<30, FIRST_LAST=3<<28, RX_ERRORS=0x00780000,
    RX_COUNT=32, TX_COUNT=8, BUFFER_SIZE=2048
};

typedef struct {
    volatile unsigned int flags;
    unsigned int options,address,high;
} DESC;

/* Identity-mapped BSS. Each descriptor names a single contiguous buffer. */
static DESC rx[RX_COUNT] __attribute__((aligned(256)));
static DESC tx[TX_COUNT] __attribute__((aligned(256)));
static unsigned char incoming[RX_COUNT][BUFFER_SIZE] __attribute__((aligned(2048)));
static unsigned char outgoing[TX_COUNT][BUFFER_SIZE] __attribute__((aligned(2048)));
static unsigned int head,tail;
static volatile unsigned char* regs;
#define R8(offset)  regs[(offset)]
#define R16(offset) (*(volatile unsigned short*)(regs+(offset)))
#define R32(offset) (*(volatile unsigned int*)(regs+(offset)))

static int carrier(void)
{
    unsigned char status = R8(PHY_STATUS);
    return status!=0xFF && (status&LINK);
}

static int send(unsigned char* data,unsigned int length)
{
    DESC* d = &tx[tail];
    if(length<14 || length>ETH_FRAME_MAX || (d->flags&OWN)) return 0;
    memcpy(outgoing[tail],data,length);
    if(length<60)
    {
        memset(outgoing[tail]+length,0,60-length);
        length = 60;
    }
    d->options = 0;
    dma_barrier();
    d->flags = OWN|FIRST_LAST|length|(tail==TX_COUNT-1 ? END_RING : 0);
    tail = (tail+1)%TX_COUNT;
    dma_barrier();
    R8(TX_POLL) = 0x40;
    unsigned int start = timer_get_ticks();
    while(d->flags&OWN)
    {
        if(timer_get_ticks()-start>=TIMER_FREQUENCY/10) return 0;
        asm volatile("pause");
    }
    return !(d->flags&(1<<23)); /* TX error summary */
}

static void rearm(unsigned int i)
{
    rx[i].options = 0;
    dma_barrier();
    rx[i].flags = OWN|BUFFER_SIZE|(i==RX_COUNT-1 ? END_RING : 0);
}

static int poll(unsigned char* frame,unsigned int* length)
{
    unsigned int status = rx[head].flags;
    if(status&OWN) return 0;
    dma_barrier();
    unsigned int size = status&0x3FFF; /* Includes the four-byte FCS. */
    int ok = (status&(FIRST_LAST|RX_ERRORS))==FIRST_LAST &&
             size>=18 && size<=ETH_FRAME_MAX+4 && size-4<=*length;
    *length = ok ? size-4 : 0;
    if(ok) memcpy(frame,incoming[head],*length);
    rearm(head);
    head = (head+1)%RX_COUNT;
    return ok ? 1 : -1;
}

/* Before STI: bound all register waits, including missing hardware. */
static int phy_write(unsigned int reg,unsigned short value)
{
    R32(PHY_OCP) = 0x80000000U|((0xA400U+2*reg)<<15)|value;
    for(unsigned int i=0;i<10000;i++)
    {
        io_wait();
        if(!(R32(PHY_OCP)&0x80000000U)) return 1;
    }
    return 0;
}

static void leave_oob(void)
{
    /* Firmware may leave the MAC in out-of-band mode across a warm boot.
       Stop RX before switching the shared packet FIFO back to the host. */
    R32(MISC) |= RXDV_GATE;
    for(unsigned int i=0;i<2000;i++) io_wait();
    R8(CMD) &= ~RX_TX_ENABLE;
    for(unsigned int i=0;i<1000;i++) io_wait();
    R8(MCU) &= ~0x80;
    unsigned int reg = 0xE8DEU<<15;
    R32(MAC_OCP) = reg;
    unsigned int value = R32(MAC_OCP)&0xBFFF;
    for(int i=0;i<2;i++)
    {
        R32(MAC_OCP) = 0x80000000U|reg|value;
        for(unsigned int j=0;j<10000 && !(R8(MCU)&2);j++) io_wait();
        value |= 0x8000;
    }
}

const NIC* rtl8168_init(volatile unsigned char* base,unsigned char* mac)
{
    static const NIC nic = {"rtl8168h",carrier,send,poll};
    regs = base;
    if(((R32(TX_CONFIG)>>20)&0x7CF)!=0x541) return 0;
    for(unsigned int i=0;i<6;i++) mac[i] = R8(i);
    if(!valid_mac(mac)) return 0;

    R16(IMR) = 0;
    R16(ISR) = 0xFFFF;
    leave_oob();
    R8(CMD) = RESET;
    for(unsigned int i=0;R8(CMD)&RESET;i++)
    {
        if(i==100000) return 0;
        io_wait();
    }
    R16(IMR) = 0;
    R8(PMCH) |= 0xC0;
    /* Exit PHY power-down, advertise 10/100 and 1000 full duplex, restart AN. */
    if(!phy_write(0,0x1000)) return 0;
    /* The PHY can still be waking up after the write has completed. */
    for(unsigned int i=0;i<1000;i++)
    {
        R32(PHY_OCP) = 0xA420U<<15;
        for(int j=0;j<100;j++) io_wait();
        if((R32(PHY_OCP)&0x80000007U)==0x80000003U) break;
    }
    if(!phy_write(4,0x01E1) || !phy_write(9,0x0200) || !phy_write(0,0x1200)) return 0;

    head = tail = 0;
    memset(tx,0,sizeof(tx));
    memset(rx,0,sizeof(rx));
    for(unsigned int i=0;i<TX_COUNT;i++) tx[i].address = (unsigned int)outgoing[i];
    for(unsigned int i=0;i<RX_COUNT;i++)
    {
        rx[i].address = (unsigned int)incoming[i];
        rearm(i);
    }
    dma_barrier();
    R8(CFG9346) = 0xC0;
    R16(CPLUS) &= ~0x73; /* No VLAN stripping, checksum offload or DAC. */
    R8(TX_MAX) = 0x27;
    R16(MITIGATE) = 0;
    R16(RX_MAX) = BUFFER_SIZE;
    R32(TX_BASE+4) = 0;
    R32(TX_BASE) = (unsigned int)tx;
    R32(RX_BASE+4) = 0;
    R32(RX_BASE) = (unsigned int)rx;
    R32(MISC) &= ~RXDV_GATE;
    R8(CFG9346) = 0;
    R8(CMD) = RX_TX_ENABLE;
    R32(RX_CONFIG) = 0x0000CF0A; /* Own unicast and broadcast, 128-byte fetch. */
    R32(TX_CONFIG) = 0x03000780;
    R16(ISR) = 0xFFFF;
    return &nic;
}
