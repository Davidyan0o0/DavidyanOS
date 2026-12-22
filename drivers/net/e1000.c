#include "drivers/net/nic.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/lib/string.h"

/* 82540EM, 82545EM and 82574L: queue 0, legacy 16-byte descriptors. */
enum {
    CTRL=0x0000, STATUS=0x0008, IMC=0x00D8, RCTL=0x0100, TCTL=0x0400, TIPG=0x0410,
    RDBAL=0x2800, RDBAH=0x2804, RDLEN=0x2808, RDH=0x2810, RDT=0x2818,
    TDBAL=0x3800, TDBAH=0x3804, TDLEN=0x3808, TDH=0x3810, TDT=0x3818,
    RAL=0x5400, RAH=0x5404,
    CTRL_SLU=1<<6, CTRL_RST=1<<26, STATUS_LU=2,
    RX_ENABLE=2, RX_BROADCAST=1<<15, RX_STRIP_CRC=1<<26,
    TX_ENABLE=2, TX_PAD=8, TX_EOP=1<<24, TX_IFCS=1<<25, TX_REPORT=1<<27,
    DD=1, RX_EOP=2, RX_COUNT=32, TX_COUNT=8
};

typedef struct {
    unsigned int address,high;
    unsigned short length,checksum;
    volatile unsigned char status;
    unsigned char errors;
    unsigned short special;
} RX_DESC;

typedef struct {
    unsigned int address,high,command;
    volatile unsigned int status;
} TX_DESC;

/* Permanent identity-mapped kernel BSS, never stack or vm_alloc addresses. */
static RX_DESC rx[RX_COUNT] __attribute__((aligned(4096)));
static TX_DESC tx[TX_COUNT] __attribute__((aligned(4096)));
static unsigned char incoming[RX_COUNT][2048] __attribute__((aligned(2048)));
static unsigned char outgoing[TX_COUNT][2048] __attribute__((aligned(2048)));
static unsigned int head,tail;
static volatile unsigned int* regs;
#define REG(offset) regs[(offset)/4]

static int carrier(void)
{
    unsigned int status = REG(STATUS);
    return status!=~0U && (status&STATUS_LU);
}

static int send(unsigned char* data,unsigned int length)
{
    TX_DESC* d = &tx[tail];
    if(length<14 || length>ETH_FRAME_MAX || !(d->status&DD)) return 0;
    memcpy(outgoing[tail],data,length);
    d->command = TX_EOP|TX_IFCS|TX_REPORT|length;
    d->status = 0;
    dma_barrier();
    tail = (tail+1)%TX_COUNT;
    REG(TDT) = tail;
    unsigned int start = timer_get_ticks();
    while(!(d->status&DD))
    {
        if(timer_get_ticks()-start>=TIMER_FREQUENCY/10) return 0;
        asm volatile("pause");
    }
    return !(d->status&0x0E);
}

static int poll(unsigned char* frame,unsigned int* length)
{
    RX_DESC* d = &rx[head];
    unsigned char status = d->status;
    if(!(status&DD)) return 0;
    dma_barrier();
    unsigned int size = d->length;
    int ok = (status&RX_EOP) && !(d->errors&0x97) && size>=14 && size<=*length && size<=ETH_FRAME_MAX;
    if(ok) memcpy(frame,incoming[head],size);
    *length = ok ? size : 0;
    d->status = 0;
    dma_barrier();
    REG(RDT) = head;
    head = (head+1)%RX_COUNT;
    return ok ? 1 : -1;
}

const NIC* e1000_init(volatile unsigned char* base,unsigned char* mac)
{
    static const NIC nic = {"e1000",carrier,send,poll};
    regs = (volatile unsigned int*)base;
    unsigned int low = REG(RAL),high = REG(RAH)&0xFFFF;
    memcpy(mac,&low,4);
    memcpy(mac+4,&high,2);
    if(!valid_mac(mac)) return 0;

    REG(IMC) = ~0U;
    REG(RCTL) = REG(TCTL) = 0;
    REG(CTRL) |= CTRL_RST;
    /* The PIT cannot wake us yet. Bound the wait for a self-clearing reset. */
    for(unsigned int i=0;REG(CTRL)&CTRL_RST;i++) if(i==100000) return 0;
    REG(IMC) = ~0U;
    REG(CTRL) |= CTRL_SLU;
    REG(RAL) = low;
    REG(RAH) = high|0x80000000U;

    head = tail = 0;
    memset(rx,0,sizeof(rx));
    memset(tx,0,sizeof(tx));
    for(unsigned int i=0;i<RX_COUNT;i++) rx[i].address = (unsigned int)incoming[i];
    for(unsigned int i=0;i<TX_COUNT;i++)
    {
        tx[i].address = (unsigned int)outgoing[i];
        tx[i].status = DD;
    }
    dma_barrier();
    REG(RDBAL) = (unsigned int)rx;
    REG(RDBAH) = 0;
    REG(RDLEN) = sizeof(rx);
    REG(RDH) = 0;
    REG(RDT) = RX_COUNT-1;
    REG(TDBAL) = (unsigned int)tx;
    REG(TDBAH) = 0;
    REG(TDLEN) = sizeof(tx);
    REG(TDH) = REG(TDT) = 0;
    REG(TIPG) = 10|(8<<10)|(6<<20);
    REG(TCTL) = TX_ENABLE|TX_PAD|(16<<4)|(64<<12);
    REG(RCTL) = RX_ENABLE|RX_BROADCAST|RX_STRIP_CRC;
    return &nic;
}
