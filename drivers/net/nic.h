#ifndef NIC_H
#define NIC_H

/* Ethernet header and MTU, without the FCS. */
#define ETH_FRAME_MAX 1514

typedef struct
{
    char* name;
    int (*carrier)(void); /* NULL for ISA cards without link sensing. */
    int (*send)(unsigned char* data,unsigned int length);
    /* *length is capacity on entry, byte count on success.
       Returns 1 for a frame, 0 if empty, -1 for a dropped frame. */
    int (*poll)(unsigned char* buffer,unsigned int* length);
} NIC;

static inline int valid_mac(unsigned char* mac)
{
    return !(mac[0]&1) && (mac[0]|mac[1]|mac[2]|mac[3]|mac[4]|mac[5]);
}

/* Coherent x86 DMA, write-back buffers and uncached device registers. */
static inline void dma_barrier(void) { asm volatile("" ::: "memory"); }

extern const NIC ne2k_driver;
const NIC* nic_init(unsigned char* mac);
const NIC* e1000_init(volatile unsigned char* base,unsigned char* mac);
const NIC* rtl8168_init(volatile unsigned char* base,unsigned char* mac);

#endif
