#include "kernel/console.h"
#include "kernel/system.h"
#include "kernel/shell.h"
#include "kernel/task.h"
#include "kernel/arch/x86/pic.h"
#include "kernel/arch/x86/idt.h"
#include "kernel/arch/x86/power.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/physical.h"
#include "kernel/memory/paging.h"
#include "kernel/fs/ramfs.h"
#include "kernel/net/net.h"
#include "kernel/device/device.h"
#include "drivers/storage/ramdisk.h"
#include "kernel/graphics/image.h"
#include "drivers/storage/ata.h"
#include "kernel/fs/diskfs.h"
#include "drivers/bus/pci.h"
#include "drivers/usb/usb_storage.h"
#include "drivers/input/keyboard.h"
#include "drivers/input/mouse.h"
#include "drivers/video/video.h"

void kernel_main()
{


    console_init();


    println("================================");

    println("        Davidyan OS");

    println("================================");


    println("");

    println("Kernel Started");

    println("VGA Driver OK");

    println("Console Driver OK");

    pic_init();


    idt_init();

    timer_init();

    heap_init();

    if(!pmm_init())
    {
        println("No usable E820 bootstrap memory");
        while(1) asm volatile("hlt");
    }

    /* The BIOS data area and ACPI tables are not mapped after paging_init. */
    power_init();

    device_init();

    ramdisk_init();

    pci_init();

    ata_init();

    usb_storage_init();

    /* The PCI probe above reads physical MMIO before enabling paging. */
    if(!paging_init())
    {
        println("Cannot allocate initial page tables");
        while(1) asm volatile("hlt");
    }

    video_init();
    system_print_info();
    device_register("rd0","block");

    device_register("hd0","ata");

    device_register("usb0","usb");

    ramfs_init();

    diskfs_init();

    net_init();
    if(net_get_device()->hardware) device_register("net0","network");

    image_init();

    keyboard_init();
    if(mouse_init())
    {
        device_register("mouse0","input");
        pic_enable_mouse();
    }

    if(!task_init())
    {
        println("Failed to allocate monitor stack");
        while(1) asm volatile("hlt");
    }

    println("Try help, ai, run hello, desktop or cn. Esc returns from graphics.");
    shell_init();
    asm volatile("sti" ::: "memory");

    while(1)
    {
        net_service();
        shell_poll();
        asm volatile("cli" ::: "memory");
        char c = keyboard_read();
        if(!c)
        {
            /* STI defers interrupts through HLT, avoiding a lost wakeup. */
            asm volatile("sti; hlt" ::: "memory");
            continue;
        }
        asm volatile("sti" ::: "memory");
        shell_handle_key(c);
    }


}
