/* Native, offline: clang -ffreestanding -Wno-pointer-to-int-cast -I.
   scripts/test_rtl8168.c kernel/lib/string.c -o test_rtl8168
   Simulates register completion and descriptor ownership, not the PHY. */
#include "drivers/net/rtl8168.c"

#define CHECK(condition) do { if(!(condition)) return __LINE__; } while(0)

static unsigned int mmio[1024];
static int stalled;

void io_wait(void)
{
    if(stalled) return;
    R8(CMD) &= ~RESET;
    if(R32(PHY_OCP)==(0xA420U<<15)) R32(PHY_OCP) = 0x80000003U;
    else if(R32(PHY_OCP)!=0x80000003U) R32(PHY_OCP) &= ~0x80000000U;
}

unsigned int timer_get_ticks(void)
{
    static unsigned int ticks;
    if(!stalled && R8(TX_POLL)==0x40)
    {
        tx[(tail+TX_COUNT-1)%TX_COUNT].flags &= ~OWN;
        R8(TX_POLL) = 0;
    }
    return ++ticks;
}

int main(void)
{
    unsigned char mac[6],frame[ETH_FRAME_MAX] = {0x12};
    regs = (volatile unsigned char*)mmio;
    R8(0) = 2;
    R8(MCU) = 2;
    CHECK(!rtl8168_init(regs,mac)); /* Wrong XID. */
    R32(TX_CONFIG) = 0x54100000;
    stalled = 1;
    CHECK(!rtl8168_init(regs,mac)); /* Reset timed out. */
    stalled = 0;
    const NIC* nic = rtl8168_init(regs,mac);
    CHECK(nic && mac[0]==2 && !(R32(MISC)&RXDV_GATE) && R8(CMD)==RX_TX_ENABLE);
    CHECK(!nic->carrier());
    R8(PHY_STATUS) = LINK;
    CHECK(nic->carrier());

    for(unsigned int i=0;i<2*RX_COUNT;i++)
    {
        unsigned int n = i%RX_COUNT, length = sizeof(frame);
        CHECK(nic->poll(frame,&length)==0);
        incoming[n][0] = i;
        rx[n].flags = FIRST_LAST|64;
        CHECK(nic->poll(frame,&length)==1 && length==60 && frame[0]==i);
        unsigned int expected = OWN|BUFFER_SIZE|(n==RX_COUNT-1 ? END_RING : 0);
        CHECK(rx[n].flags==expected);
    }
    unsigned int invalid[] = {FIRST_LAST|3, FIRST_LAST|1519, FIRST_LAST|RX_ERRORS|64, 64};
    for(unsigned int i=0;i<sizeof(invalid)/sizeof(*invalid);i++)
    {
        unsigned int length = sizeof(frame);
        rx[head].flags = invalid[i];
        CHECK(nic->poll(frame,&length)==-1 && !length);
    }
    for(unsigned int i=0;i<2*TX_COUNT;i++)
    {
        unsigned int n = i%TX_COUNT;
        memset(outgoing[n],0xFF,60);
        CHECK(nic->send(frame,42));
        CHECK(tx[n].flags==(FIRST_LAST|60|(n==TX_COUNT-1 ? END_RING : 0)));
        CHECK(!memcmp(outgoing[n],frame,42) && !outgoing[n][42] && !outgoing[n][59]);
    }
    stalled = 1;
    CHECK(!nic->send(frame,60) && (tx[0].flags&OWN));
    return 0;
}
