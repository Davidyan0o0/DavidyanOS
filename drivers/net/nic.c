#include "drivers/net/nic.h"
#include "drivers/net/ne2k.h"
#include "drivers/bus/pci.h"
#include "kernel/arch/x86/io.h"
#include "kernel/lib/string.h"
#include "kernel/memory/paging.h"

const NIC ne2k_driver = {"ne2k",0,ne2k_send,ne2k_poll};

/* Legacy BIOS may leave a NIC in D3 after a warm reboot. Follow only
   aligned conventional PCI capabilities and bound malformed lists. */
static int wake(PCI_DEVICE* dev)
{
    unsigned char bus = dev->bus,slot = dev->slot,fn = dev->function;
    if(!(pci_config_read32(bus,slot,fn,4)&(1<<20))) return 1;
    unsigned int pos = pci_config_read32(bus,slot,fn,0x34)&0xFC;
    for(int i=0;i<48 && pos>=0x40;i++)
    {
        unsigned int cap = pci_config_read32(bus,slot,fn,pos);
        if((cap&0xFF)==1 && pos<=0xF8)
        {
            unsigned int pm = pci_config_read32(bus,slot,fn,pos+4);
            if(!(pm&3)) return 1;
            /* Request D0 without acknowledging the PME status bit. */
            pci_config_write32(bus,slot,fn,pos+4,pm&~0x8003U);
            for(int j=0;j<10000;j++) io_wait();
            return !(pci_config_read32(bus,slot,fn,pos+4)&3);
        }
        pos = (cap>>8)&0xFC;
    }
    return 1;
}

static const NIC* pci_nic(PCI_DEVICE* dev,unsigned char* mac)
{
    unsigned int bar,bytes;
    const NIC* (*init)(volatile unsigned char*,unsigned char*);
    if(dev->vendor_id==0x8086 && (dev->device_id==0x100E || dev->device_id==0x100F ||
                                dev->device_id==0x10D3))
    {
        bar = 0;
        bytes = 0x20000;
        init = e1000_init;
    }
    else if(dev->vendor_id==0x10EC && dev->device_id==0x8168)
    {
        bar = 2;
        bytes = PAGE_SIZE;
        init = rtl8168_init;
    }
    else return 0;

    /* Use only BIOS-assigned memory BARs accessible from this 32-bit kernel. */
    unsigned int address = dev->bar[bar];
    if((address&3) || ((address&4) && dev->bar[bar+1]) || !wake(dev)) return 0;
    void* base = vm_map_mmio(address&~15U,bytes);
    if(!base) return 0;

    /* Do not echo write-one-to-clear status bits. Keep bus mastering off
       until the driver has replaced any firmware-owned DMA descriptors. */
    unsigned int command = pci_config_read32(dev->bus,dev->slot,dev->function,4)&0xFFFF;
    pci_config_write32(dev->bus,dev->slot,dev->function,4,(command|2)&~4U);
    const NIC* nic = init(base,mac);
    pci_config_write32(dev->bus,dev->slot,dev->function,4,nic ? command|6 : command);
    return nic;
}

const NIC* nic_init(unsigned char* mac)
{
    PCI_DEVICE dev;
    unsigned int next = 0;
    while((next=pci_find_class(PCI_CLASS_NETWORK,PCI_SUBCLASS_ETHERNET,next,&dev)))
    {
        const NIC* nic = pci_nic(&dev,mac);
        if(nic) return nic;
    }
    ne2k_init();
    if(!ne2k_present()) return 0;
    memcpy(mac,ne2k_mac(),6);
    return &ne2k_driver;
}
