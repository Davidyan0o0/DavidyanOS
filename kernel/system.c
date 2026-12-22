#include "kernel/system.h"

#include "kernel/ai.h"
#include "kernel/console.h"
#include "kernel/fs/diskfs.h"
#include "drivers/video/video.h"

void system_print_info()
{
    println("");
    println("[System Info]");
    println("Kernel: DavidyanOS 0.8");
    println("Architecture: x86 protected mode");
    println("Loader: BIOS LBA/CHS, kernel at 0x100000");
    println("IRQ: timer IRQ0, keyboard IRQ1, PS/2 mouse IRQ12");
    println("Memory: BIOS E820, 4 KiB paging, kernel virtual memory");
    println("Tasks: PIT 100 Hz, Ring 3 ELF, IPC and process wait");
    println("RTC: CMOS date/time reader");
    println("Power: reboot, shutdown, and halt commands");
    println("FS: ramfs with ls, cat, write, rm, fsinfo");
    println("Block: rd0 RAM disk, 32 sectors, 512 bytes each");
    print("Disk: ATA PIO hd0, DiskFS v3 dynamic blocks at LBA ");
    print_uint(DISKFS_BASE_LBA);
    println("");
    println("USB: PCI USB controller scan and mass-storage diagnostics");
    println("Devices: kernel device registry with devs command");
    if(video_width())
    {
        print("Video: VBE "); print_uint(video_width()); print("x"); print_uint(video_height());
        println("x32, UTF-8, desktop and applications");
    }
    else println("Video: VGA text, PPM and legacy desktop");
    println("Network: NE2000, E1000, RTL8168H, IPv4, ICMP, DHCP, DNS, TCP/UDP, HTTP/HTTPS");
    println("Shell: help, devs, dfs, mem, ps, run, desktop, net, ai (" AI_NAME ")");
    println("Author: Davidyan");
    println("");
}
