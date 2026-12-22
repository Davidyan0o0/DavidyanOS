#include "kernel/shell.h"
#include "kernel/ai.h"
#include "ai_key.local.h"
#include "kernel/task.h"

#include "kernel/console.h"
#include "kernel/system.h"
#include "kernel/lib/string.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/arch/x86/rtc.h"
#include "kernel/arch/x86/power.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/physical.h"
#include "kernel/memory/paging.h"
#include "kernel/fs/ramfs.h"
#include "kernel/net/net.h"
#include "kernel/net/tcp.h"
#include "kernel/net/https.h"
#include "kernel/device/device.h"
#include "drivers/video/vga.h"
#include "drivers/video/video.h"
#include "drivers/storage/ramdisk.h"
#include "kernel/graphics/image.h"
#include "kernel/graphics/desktop.h"
#include "kernel/graphics/workspace.h"
#include "drivers/storage/ata.h"
#include "kernel/fs/diskfs.h"
#include "drivers/bus/pci.h"
#include "drivers/usb/usb_storage.h"


#define SHELL_INPUT_MAX 128
#define VM_HANDLES 8


static char input_buffer[SHELL_INPUT_MAX];
static int input_length = 0;
_Static_assert(sizeof(NVIDIA_API_KEY)>7 && sizeof(NVIDIA_API_KEY)<=128,"Invalid " AI_NAME " API key length");
static char api_key[128] = NVIDIA_API_KEY;
static char key_buffer[128];
static int key_length = -1;
static char disk_edit_name[DISKFS_PATH_MAX];
static char* disk_edit_buffer;
static char* disk_read_buffer;
static unsigned int disk_edit_open = 0;
static unsigned int disk_edit_dirty = 0;
static IMAGE* image;
/* A shell handle can release only the pages that the shell allocated. */
static struct { void* base; unsigned int pages; } blocks[VM_HANDLES];


static void shell_prompt()
{

    print("DavidyanOS> ");

}



static void shell_reset_input()
{

    input_length = 0;
    input_buffer[0] = 0;

}



static int shell_parse_uint(char* text,unsigned int* result)
{
    unsigned int value = 0;

    while(*text==' ') text++;
    if(*text<'0' || *text>'9') return 0;
    while(*text>='0' && *text<='9')
    {
        unsigned int digit = *text++-'0';
        if(value>(~0U-digit)/10) return 0;
        value = value*10 + digit;
    }
    while(*text==' ') text++;
    if(*text) return 0;
    *result = value;
    return 1;
}



static char* shell_skip_word(char* text)
{

    while(*text && *text!=' ')
    {

        text++;

    }

    while(*text==' ')
    {

        text++;

    }

    return text;

}



static void shell_copy_text(char* dest,char* src,unsigned int capacity)
{

    unsigned int i;

    if(capacity==0)
    {

        return;

    }

    for(i=0;i<capacity-1 && src[i];i++)
    {

        dest[i] = src[i];

    }

    dest[i] = 0;

}



static int shell_split_two(char* text,char** first,char** second)
{

    char* separator;
    while(*text==' ') text++;
    separator = text;

    while(*separator && *separator!=' ')
    {

        separator++;

    }

    if(*separator!=' ')
    {

        return 0;

    }

    *separator = 0;
    *first = text;
    *second = separator+1;

    while(**second==' ')
    {

        (*second)++;

    }

    return **second!=0;

}



static int shell_split_optional_uint(char* text,char** first,unsigned int* value)
{

    char* separator = text;

    while(*separator && *separator!=' ')
    {

        separator++;

    }

    *first = text;
    *value = 1;

    if(*separator==0)
    {

        return text[0]!=0;

    }

    *separator = 0;
    separator++;

    while(*separator==' ')
    {

        separator++;

    }

    if(*separator!=0)
    {

        if(!shell_parse_uint(separator,value) || *value==0 || *value>VGA_GRAPHICS_WIDTH) return 0;

    }

    return text[0]!=0;

}



static void print_two_digits(unsigned int value)
{

    console_putchar('0'+((value/10)%10));
    console_putchar('0'+(value%10));

}



static void shell_print_help()
{

    println("Commands:");
    println("  help, clear, info, uptime, ticks, video, cn");
    println("  ai key/status/reset/forget, ai [cn] <question> (" AI_NAME " HTTPS)");
    println("  time, date, mem, e820, vmtest, alloc <bytes>, valloc <pages>, vfree <id>");
    println("  ps, spawn, kill <id>, tasktest");
    println("  run <name|path.elf> [args], run mem/ipc, run read/write <path>, usertest");
    println("  devs, disk, disk read <n>, disk write <n> <text>");
    println("  pci, usb, ata, dfs, dfs ls/pwd/space, dfs mkdir/cd/rm <path>");
    println("  dfs write/add <path> <text>, dfs cat <path>, dfs cp <source> <new>");
    println("  dfs open/view/edit/append/save/status/discard for disk files");
    println("  fsinfo, ls, mkdir <dir>, touch <file>, cat/write/append/rm/mv");
    println("  desktop, desktop legacy, color <fg> <bg>, box, rect, theme");
    println("  img <file> [scale], gimg <file> [scale], imgdebug <file>");
    println("  bigimg, text, imginfo <file>, demoimg");
    println("  net, ip <addr>, route <gw>, arp, arp add <ip> <mac>");
    println("  dhcp, dns <name> [server [port]], http/https <host> [port] [/path]");
    println("  link <up|down>, ping <ip>, send <ip> <text>");
    println("  sockets, listen/recv/close <port> (UDP, outgoing source port 40000)");
    println("  netsend <text> sends a real Ethernet frame");
    println("  arpreq <ip>, udp <ip> <port> <text>");
    println("  echo <text>, reboot, shutdown, halt");

}



static void shell_print_fsinfo()
{

    print("Files: ");
    print_uint(ramfs_count()-ramfs_dir_count());
    print(" dirs: ");
    print_uint(ramfs_dir_count());
    print("/");
    print_uint(RAMFS_FILE_MAX);
    print(" inline bytes used: ");
    print_uint(ramfs_used_bytes());
    print(" free: ");
    print_uint(ramfs_free_bytes());
    println("");

}



static void shell_list_files()
{

    unsigned int i;
    RAMFS_NODE* node;


    for(i=0;i<ramfs_count();i++)
    {

        node = ramfs_get(i);
        if(node)
        {

            print(node->name);
            print(node->directory ? "  <DIR>  " : "  <FILE> ");
            print("  ");
            print_uint(node->size);
            println(" bytes");

        }

    }

}



static void shell_print_devices()
{

    unsigned int i;
    DEVICE* dev;

    for(i=0;i<device_count();i++)
    {

        dev = device_get(i);
        if(dev)
        {

            print_uint(dev->id);
            print("  ");
            print(dev->name);
            print("  ");
            println(dev->type);

        }

    }

}



static void shell_print_disk()
{

    print("rd0 sectors=");
    print_uint(ramdisk_sector_count());
    print(" sector_size=");
    print_uint(RAMDISK_SECTOR_SIZE);
    print(" bytes total=");
    print_uint(ramdisk_size_bytes());
    println("");

}



static void shell_print_diskfs()
{

    unsigned int i;
    DISKFS_ENTRY* entry;

    print("diskfs mounted=");
    println(diskfs_mounted() ? "yes" : "no");
    if(!diskfs_mounted())
    {
        println("Check the disk. Use 'dfs format' only to erase and initialize DiskFS.");
        return;
    }
    print("Path: "); print(diskfs_cwd());
    print("  entries: "); print_uint(diskfs_count());
    print("  bytes per file: "); print_uint(DISKFS_DATA_MAX-1); println("");
    for(i=0;i<diskfs_count();i++)
    {
        entry = diskfs_get(i);
        if(entry)
        {
            print(entry->name);
            if(entry->directory)
            {
                println("/  <DIR>");
                continue;
            }
            print(entry->flags&DISKFS_FLAG_BINARY ? "  <BIN> " : "  ");
            print_uint(entry->size);
            println(" bytes");
        }
    }

}



static void shell_print_diskfs_error()
{
    unsigned int error = diskfs_last_error();
    static char* messages[] = {
        [DISKFS_ERROR_NOT_MOUNTED] = "diskfs not mounted",
        [DISKFS_ERROR_BAD_NAME] = "bad file name",
        [DISKFS_ERROR_NO_SPACE] = "no free disk blocks or entries",
        [DISKFS_ERROR_DATA_WRITE] = "data sector write failed",
        [DISKFS_ERROR_SUPER_WRITE] = "directory sector write failed",
        [DISKFS_ERROR_DATA_READ] = "data sector read failed",
        [DISKFS_ERROR_INVALID_SUPER] = "invalid diskfs metadata",
        [DISKFS_ERROR_NOT_FOUND] = "disk file not found",
        [DISKFS_ERROR_TOO_LARGE] = "disk file too large",
        [DISKFS_ERROR_EXISTS] = "path already exists",
        [DISKFS_ERROR_NOT_DIR] = "not a directory",
        [DISKFS_ERROR_IS_DIR] = "is a directory",
        [DISKFS_ERROR_NOT_EMPTY] = "directory not empty",
        [DISKFS_ERROR_BUSY] = "directory in use",
        [DISKFS_ERROR_BINARY] = "binary file, not text"
    };
    print(error<sizeof(messages)/sizeof(*messages) && messages[error] ? messages[error] : "unknown diskfs error");
    if(error==DISKFS_ERROR_DATA_READ || error==DISKFS_ERROR_DATA_WRITE || error==DISKFS_ERROR_SUPER_WRITE)
    {
        print(" ata=");
        print_hex(ata_last_status());
    }
    println("");

}



static void shell_print_image_error()
{
    unsigned int error = image_last_error();

    if(error==IMAGE_ERROR_NOT_FOUND)
    {
        println("Image load failed: file not found");
    }
    else if(error==IMAGE_ERROR_BAD_MAGIC)
    {
        println("Image load failed: not P3 PPM");
    }
    else if(error==IMAGE_ERROR_BAD_HEADER)
    {
        println("Image load failed: bad PPM header");
    }
    else if(error==IMAGE_ERROR_TOO_LARGE)
    {
        print("Image load failed: max ");
        print_uint(IMAGE_MAX_WIDTH);
        print("x");
        print_uint(IMAGE_MAX_HEIGHT);
        println("");
    }
    else if(error==IMAGE_ERROR_BAD_PIXEL_DATA)
    {
        println("Image load failed: incomplete PPM pixels");
    }
    else
    {
        println("Image load failed");
    }
}



static void shell_print_image_debug(char* name)
{
    RAMFS_NODE* node = ramfs_find(name);
    char* data;
    unsigned int i;

    if(node==0 || node->directory)
    {
        println("imgdebug: file not found");
        return;
    }

    data = node->external ? node->external_data : node->data;
    print("name=");
    print(node->name);
    print(" size=");
    print_uint(node->size);
    print(" external=");
    println(node->external ? "yes" : "no");

    print("head=");
    for(i=0;i<48 && i<node->size && data[i];i++)
    {
        vga_put_char(data[i]);
    }
    println("");
}



static void shell_disk_edit_status()
{

    if(!disk_edit_open)
    {

        println("No disk file open");
        return;

    }

    print("Open: ");
    print(disk_edit_name);
    print(" size=");
    print_uint((unsigned int)strlen(disk_edit_buffer));
    print(" dirty=");
    println(disk_edit_dirty ? "yes" : "no");

}



static void shell_disk_edit_open(char* name)
{

    if(name[0]==0)
    {

        println("Usage: dfs open <file>");
        return;

    }

    if(disk_edit_dirty)
    {
        println("Unsaved changes: dfs save or dfs discard first");
        return;
    }
    char path[DISKFS_PATH_MAX];
    if(!diskfs_resolve_path(name,path))
    {
        shell_print_diskfs_error();
        return;
    }
    if(!diskfs_read(path,disk_read_buffer,DISKFS_DATA_MAX))
    {
        if(diskfs_last_error()!=DISKFS_ERROR_NOT_FOUND)
        {
            shell_print_diskfs_error();
            return;
        }
        disk_edit_buffer[0] = 0;
        println("New disk edit buffer");

    }
    else
    {

        shell_copy_text(disk_edit_buffer,disk_read_buffer,DISKFS_DATA_MAX);
        println("Disk file loaded");

    }

    shell_copy_text(disk_edit_name,path,DISKFS_PATH_MAX);
    disk_edit_open = 1;
    disk_edit_dirty = 0;

}



static void shell_disk_edit_view(char* name)
{

    if(name[0]!=0)
    {

        if(!diskfs_read(name,disk_read_buffer,DISKFS_DATA_MAX))
        {

            shell_print_diskfs_error();
            return;

        }

        println(disk_read_buffer);
        return;

    }

    if(!disk_edit_open)
    {

        println("Usage: dfs view [file]");
        return;

    }

    println(disk_edit_buffer);

}



static void shell_disk_edit_replace(char* data)
{

    if(!disk_edit_open)
    {

        println("Use dfs open <file> first");
        return;

    }

    shell_copy_text(disk_edit_buffer,data,DISKFS_DATA_MAX);
    disk_edit_dirty = 1;
    println("Disk edit buffer updated");

}



static void shell_disk_edit_append(char* data)
{

    if(!disk_edit_open)
    {

        println("Use dfs open <file> first");
        return;

    }

    int length = strlen(disk_edit_buffer);
    int extra = strlen(data);
    if(length+extra>=DISKFS_DATA_MAX)
    {
        println("disk file too large");
        return;
    }
    memcpy(disk_edit_buffer+length,data,extra+1);
    disk_edit_dirty = 1;
    println("Disk edit buffer appended");

}



static void shell_disk_edit_save()
{

    if(!disk_edit_open)
    {

        println("Use dfs open <file> first");
        return;

    }

    if(!diskfs_write(disk_edit_name,disk_edit_buffer))
    {

        print("disk save failed: ");
        shell_print_diskfs_error();
        return;

    }

    disk_edit_dirty = 0;
    println("Disk file saved");

}

static void shell_disk_modify(char* name,char* data,int append)
{
    char path[DISKFS_PATH_MAX];
    int editing = disk_edit_open && diskfs_resolve_path(name,path) && !strcmp(path,disk_edit_name);
    if(editing && disk_edit_dirty)
    {
        println("Unsaved changes: dfs save or dfs discard first");
        return;
    }
    int ok = !data ? diskfs_delete(name) : append ? diskfs_append(name,data) : diskfs_write(name,data);
    if(!ok)
    {
        shell_print_diskfs_error();
        return;
    }
    if(editing) disk_edit_open = 0;
    println(data ? "disk file written" : "disk file deleted");
}



static void shell_print_arp()
{

    unsigned int i;
    ARP_ENTRY* entry;

    for(i=0;i<net_arp_count();i++)
    {

        entry = net_get_arp(i);
        if(entry)
        {

            net_print_ip(entry->ip);
            print("  ");
            println(entry->mac);

        }

    }

}



static void shell_print_net()
{

    NET_DEVICE* dev = net_get_device();

    print(dev->name);
    print(" link=");
    println(dev->link_up ? "up" : "down");
    print("hardware=");
    println(dev->hardware ? dev->hardware->name : "none");
    if(dev->hardware)
    {
        unsigned int i;
        print("mac=");
        for(i=0;i<6;i++)
        {
            if(i>0)
            {
                print(":");
            }
            char* hex = "0123456789abcdef";
            console_putchar(hex[dev->mac[i]>>4]);
            console_putchar(hex[dev->mac[i]&15]);
        }
        println("");
        if(!dev->enabled) println("Disabled; run link up");
        else if(!dev->link_up) println("No carrier; check cable or VM adapter");
        else if(!dev->ip.a) println("No IPv4 address; run dhcp");
    }
    else
    {
        for(unsigned int i=0;i<pci_device_count();i++)
        {
            PCI_DEVICE* pci = pci_get_device(i);
            if(pci->class_code!=PCI_CLASS_NETWORK) continue;
            print("PCI network vendor="); print_hex(pci->vendor_id);
            print(" device="); print_hex(pci->device_id); println("");
        }
        println("No supported NIC initialized. In VMware select E1000 or E1000E.");
        return;
    }
    print("ip=");
    net_print_ip(dev->ip);
    print(" mask=");
    net_print_ip(dev->netmask);
    print(" gateway=");
    net_print_ip(dev->gateway);
    print(" dns=");
    net_print_ip(dev->dns);
    println("");
    print("tx=");
    print_uint(dev->tx_packets);
    print(" rx=");
    print_uint(dev->rx_packets);
    print(" hwrx=");
    print_uint(dev->hw_rx_packets);
    print(" drop=");
    print_uint(dev->dropped_packets);
    println("");

}



static char* next_field(char** rest)
{
    while(**rest==' ') (*rest)++;
    char* start = *rest;
    while(**rest && **rest!=' ') (*rest)++;
    if(**rest) *(*rest)++ = 0;
    return start;
}

static void shell_dns(char* args)
{
    char* name = next_field(&args);
    char* server = next_field(&args);
    char* service = next_field(&args);
    unsigned int port = 53;
    IPV4_ADDR dns = net_get_device()->dns, ip;
    if(!*name || (*server && !net_parse_ipv4(server,&dns)) || *next_field(&args) ||
       (*service && (!shell_parse_uint(service,&port) || !port || port>65535)))
    {
        println("Usage: dns <name> [server-ip [port]]");
        return;
    }
    if(!*server && net_dns_local(name,&ip)) print("Local alias: ");
    else if(net_dns_query(name,dns,port,&ip)) print("DNS A: ");
    else { println("DNS query failed or no A record"); return; }
    net_print_ip(ip);
    println("");
}

static void response_preview(char* data,int length,int start,int truncated)
{
    int i = start, lines = 0;
    for(;i<length && i<start+800 && lines<10;i++)
    {
        char c = data[i];
        if(c=='\r') continue;
        if(c=='\n') lines++;
        else if(c<' ' || c>'~') c = '.';
        console_putchar(c);
    }
    println("");
    print("HTTP bytes buffered: "); print_uint(length);
    println(i<length || truncated ? " (preview truncated)" : "");
}

static void shell_http(char* args,int secure)
{
    char* host = next_field(&args);
    char* path = next_field(&args);
    unsigned int port = secure ? 443 : 80;
    if(*path && *path!='/')
    {
        if(!shell_parse_uint(path,&port) || !port || port>65535) { println("Bad port"); return; }
        path = next_field(&args);
    }
    if(!*path) path = "/";
    if(!*host || *path!='/' || *next_field(&args))
    {
        println(secure ? "Usage: https <hostname> [port] [/path]" : "Usage: http <host> [port] [/path]");
        return;
    }
    if(secure)
    {
        char* response = vm_alloc(16);
        if(!response) { println("Not enough memory for HTTPS"); return; }
        println("HTTPS: connecting (Esc cancels TCP)...");
        int status = https_request(host,port,path,0,0,response,16*PAGE_SIZE);
        if(status<0) println(https_error());
        else
        {
            print("TLS 1.2 verified | HTTP "); print_uint(status); println("");
            response_preview(response,strlen(response),0,0);
        }
        vm_free(response,16);
        return;
    }
    IPV4_ADDR target;
    if(!net_parse_ipv4(host,&target) && !net_dns_resolve(host,&target))
    {
        println("Host lookup failed");
        return;
    }
    char* response = vm_alloc(1);
    if(!response) { println("Not enough memory for HTTP"); return; }
    int n = http_get(target,port,host,path,response,PAGE_SIZE);
    if(n<0)
    {
        switch(n)
        {
            case HTTP_ERR_TIMEOUT: println("HTTP timeout"); break;
            case HTTP_ERR_RESET: println("TCP connection refused or reset"); break;
            case HTTP_ERR_EMPTY: println("Empty HTTP response"); break;
            case HTTP_ERR_INVALID: println("Invalid HTTP request"); break;
            default: println("HTTP network unavailable"); break;
        }
    }
    else
    {
        int body = 0;
        while(body+4<=n && strncmp(response+body,"\r\n\r\n",4)) body++;
        if(body+4>n || strncmp(response,"HTTP/1.",7)) println("Invalid or incomplete HTTP headers");
        else
        {
            /* Only printable status and body text reaches the VGA console. */
            for(int i=0;i<body && i<76 && response[i]!='\r';i++)
                vga_put_char(response[i]>=' ' && response[i]<='~' ? response[i] : '.');
            println("");
            response_preview(response,n,body+4,http_was_truncated());
        }
    }
    vm_free(response,1);
}

static void shell_draw_theme()
{

    unsigned char old_color = vga_get_color();

    vga_clear();
    vga_draw_box(1,1,78,23,0x0A);
    vga_draw_box(4,3,32,8,0x0B);
    vga_draw_box(40,3,35,8,0x0E);
    vga_fill_rect(5,13,70,5,' ',0x1F);
    vga_set_color(15,0);
    print("DavidyanOS graphics surface");
    vga_put_at(6,5,'F',0x0B);
    vga_put_at(8,5,'S',0x0B);
    vga_put_at(42,5,'N',0x0E);
    vga_put_at(44,5,'E',0x0E);
    vga_put_at(46,5,'T',0x0E);
    vga_set_color(old_color&0x0F,old_color>>4);

}



static void shell_print_time()
{

    RTC_TIME time;


    rtc_read_time(&time);
    print_two_digits(time.hour);
    console_putchar(':');
    print_two_digits(time.minute);
    console_putchar(':');
    print_two_digits(time.second);
    println("");

}



static void shell_print_date()
{

    RTC_TIME time;


    rtc_read_time(&time);
    print_uint(time.year);
    console_putchar('-');
    print_two_digits(time.month);
    console_putchar('-');
    print_two_digits(time.day);
    println("");

}



int shell_key_length(void) { return key_length; }

char* shell_key_input(char c)
{
    if(key_length<0) return 0;
    if(c=='\n' || c==27)
    {
        char* result = "Key entry cancelled.";
        if(c=='\n')
        {
            if(key_length<=6 || key_length>=(int)sizeof(key_buffer) || strncmp(key_buffer,"nvapi-",6))
                result = "Invalid " AI_NAME " key. Previous key unchanged.";
            else
            {
                ai_reset();
                memset(api_key,0,sizeof(api_key));
                memcpy(api_key,key_buffer,key_length);
                result = "Key updated for this boot only.";
            }
        }
        memset(key_buffer,0,sizeof(key_buffer));
        key_length = -1;
        return result;
    }
    if(c=='\b' && key_length) key_buffer[--key_length] = 0;
    if(c>='!' && c<='~' && key_length<(int)sizeof(key_buffer)) key_buffer[key_length++] = c;
    return 0;
}

static void shell_ai(char* text)
{
    while(*text==' ') text++;
    if(!*text || !strcmp(text,"help") || !strncmp(text,"key ",4))
    {
        println(AI_NAME " | " AI_MODEL_NAME);
        println("ai key    Temporarily replace the embedded key using hidden input.");
        println("ai status | ai reset (chat) | ai forget (chat and key)");
        println("ai how much memory is free  |  ai cn explain disk space");
        println("Questions, recent chat and read-only diagnostics go to an external AI service.");
    }
    else if(!strcmp(text,"key"))
    {
        key_length = 0;
        println(AI_NAME " API key (hidden, Enter to confirm or Esc to cancel):");
    }
    else if(!strcmp(text,"status"))
    {
        println(AI_NAME " | " AI_MODEL_NAME " | TLS 1.2");
        println(api_key[0] ? "Key configured (not verified)." : "No key. Use ai key.");
        println("Reboot restores the embedded key.");
    }
    else if(!strcmp(text,"reset") || !strcmp(text,"forget"))
    {
        ai_reset();
        if(*text=='f') memset(api_key,0,sizeof(api_key));
        println(*text=='f' ? "Conversation and key cleared for this boot." : "Conversation cleared.");
    }
    else if(!api_key[0]) println("No key. Run ai key first.");
    else if(!video_width() && !strncmp(text,"cn ",3)) println("Chinese text requires VBE. Omit cn for English.");
    else
    {
        println("[AI] " AI_NAME " via HTTPS (Esc cancels TCP)...");
        ai_ask(text,api_key);
    }
}

static void shell_execute(char* command)
{
    if(strcmp(command,"")==0)
    {

        return;

    }


    if(!strcmp(command,"ai") || !strncmp(command,"ai ",3))
    {
        shell_ai(command+2);
        return;
    }

    if(strcmp(command,"help")==0)
    {

        shell_print_help();
        return;

    }


    if(strcmp(command,"clear")==0)
    {

        vga_clear();
        return;

    }


    if(strcmp(command,"info")==0)
    {

        system_print_info();
        return;

    }


    if(strcmp(command,"uptime")==0)
    {

        print("Uptime: ");
        print_uint(timer_get_seconds());
        print("s (");
        print_uint(timer_get_ticks());
        println(" ticks)");
        return;

    }


    if(strcmp(command,"ticks")==0)
    {

        print("Ticks: ");
        print_uint(timer_get_ticks());
        println("");
        return;

    }


    if(strcmp(command,"time")==0)
    {

        shell_print_time();
        return;

    }


    if(strcmp(command,"date")==0)
    {

        shell_print_date();
        return;

    }


    if(strncmp(command,"run ",4)==0)
    {
        if(disk_edit_dirty)
        {
            println("Unsaved changes: dfs save or dfs discard first");
            return;
        }
        disk_edit_open = 0;
        task_run_user(command+4);
        return;
    }

    if(strcmp(command,"usertest")==0)
    {
        println(task_user_test() ? "Ring 3 isolation passed: private data, fault, reclaim" : "User isolation failed");
        return;
    }

    if(strcmp(command,"ps")==0)
    {
        task_print();
        return;
    }

    if(strcmp(command,"spawn")==0)
    {
        int id = task_spawn_counter();
        if(id<0) println("No free task slot or memory");
        else { print("Started counter task "); print_uint(id); println(""); }
        return;
    }

    if(strncmp(command,"kill ",5)==0)
    {
        unsigned int id;
        println(shell_parse_uint(command+5,&id) && task_stop(id) ? "Task stopped" : "Not a stoppable task");
        return;
    }

    if(strcmp(command,"tasktest")==0)
    {
        println(task_selftest() ? "PIT preemption passed" : "PIT preemption failed");
        return;
    }

    if(strcmp(command,"e820")==0)
    {
        pmm_print_map();
        return;
    }

    if(strcmp(command,"vmtest")==0)
    {
        println(vm_selftest() ? "VM test passed: 1025 pages reclaimed" : "VM test failed");
        return;
    }

    if(strncmp(command,"valloc ",7)==0)
    {
        unsigned int pages,id;
        for(id=0;id<VM_HANDLES && blocks[id].base;id++) {}
        if(id==VM_HANDLES || !shell_parse_uint(command+7,&pages) || !(blocks[id].base=vm_alloc(pages)))
        {
            println("Virtual allocation failed");
            return;
        }
        blocks[id].pages = pages;
        print("VM block "); print_uint(id); print(" at "); print_hex((unsigned int)blocks[id].base);
        print(" first frame "); print_hex(vm_physical(blocks[id].base)); println("");
        return;
    }

    if(strncmp(command,"vfree ",6)==0)
    {
        unsigned int id;
        if(!shell_parse_uint(command+6,&id) || id>=VM_HANDLES || !blocks[id].base)
        {
            println("Unknown VM block");
            return;
        }
        vm_free(blocks[id].base,blocks[id].pages);
        blocks[id].base = 0;
        println("VM block released");
        return;
    }

    if(strcmp(command,"mem")==0)
    {
        print("Paging: enabled, mapped kernel pages: ");
        print_uint(vm_used_pages());
        println("");
        for(unsigned int id=0;id<VM_HANDLES;id++)
        {
            if(!blocks[id].base) continue;
            print("VM block "); print_uint(id); print(": "); print_uint(blocks[id].pages); println(" pages");
        }
        print("Physical pages (4 KiB) total: ");
        print_uint(pmm_total_pages());
        print(" free: ");
        print_uint(pmm_free_pages());
        println("");

        print("Heap start: ");
        print_hex(heap_get_start());
        print(" end: ");
        print_hex(heap_get_end());
        print(" used: ");
        print_uint(heap_get_used());
        print(" free: ");
        print_uint(heap_get_free());
        println(" bytes");
        return;

    }


    if(strcmp(command,"devs")==0)
    {

        shell_print_devices();
        return;

    }


    if(strcmp(command,"disk")==0)
    {

        shell_print_disk();
        return;

    }


    if(strcmp(command,"pci")==0)
    {

        pci_print_devices();
        return;

    }


    if(strcmp(command,"usb")==0)
    {

        usb_storage_print_status();
        return;

    }


    if(strcmp(command,"ata")==0)
    {

        print("ATA status=");
        print_hex(ata_last_status());
        print(" identify=");
        println(ata_identify() ? "ok" : "fail");
        return;

    }


    if(strcmp(command,"dfs")==0 || strcmp(command,"dfs ls")==0)
    {

        shell_print_diskfs();
        return;

    }


    if(strcmp(command,"dfs space")==0)
    {
        if(!diskfs_mounted()) { println("diskfs not mounted"); return; }
        print("DiskFS v3 free bytes: "); print_uint(diskfs_free_bytes());
        print("  entries max: "); print_uint(DISKFS_MAX_FILES);
        print("  file max: "); print_uint(DISKFS_DATA_MAX-1); println("");
        return;
    }

    if(strncmp(command,"dfs cp ",7)==0)
    {
        char *source,*dest,probe;
        if(!shell_split_two(command+7,&source,&dest)) { println("Usage: dfs cp <source> <new>"); return; }
        if(disk_edit_dirty) { println("Unsaved changes: dfs save or dfs discard first"); return; }
        if(diskfs_read(dest,&probe,1)) { println("path already exists"); return; }
        if(diskfs_last_error()!=DISKFS_ERROR_NOT_FOUND) { shell_print_diskfs_error(); return; }
        int size = diskfs_read_bytes(source,disk_read_buffer,DISKFS_DATA_MAX-1);
        if(size<0 || !diskfs_write_bytes(dest,disk_read_buffer,size)) shell_print_diskfs_error();
        else
        {
            disk_edit_open = 0;
            print("Copied "); print_uint(size); println(" bytes");
        }
        return;
    }

    if(strcmp(command,"dfs pwd")==0)
    {
        println(diskfs_mounted() ? diskfs_cwd() : "diskfs not mounted");
        return;
    }

    if(strncmp(command,"dfs mkdir ",10)==0)
    {
        if(diskfs_mkdir(command+10)) println("Disk directory created");
        else shell_print_diskfs_error();
        return;
    }

    if(strncmp(command,"dfs cd ",7)==0)
    {
        if(diskfs_chdir(command+7)) println(diskfs_cwd());
        else shell_print_diskfs_error();
        return;
    }

    if(strcmp(command,"dfs discard")==0)
    {
        disk_edit_dirty = disk_edit_open = 0;
        println("Disk edit buffer closed");
        return;
    }

    if(strcmp(command,"dfs format")==0)
    {
        println("Erases all DiskFS files including /bin. Use 'dfs format erase' to confirm.");
        return;
    }

    if(strcmp(command,"dfs format erase")==0)
    {
        if(disk_edit_dirty) { println("Unsaved changes: dfs save or dfs discard first"); return; }

        if(!diskfs_format())
        {

            print("format failed: ");
            shell_print_diskfs_error();
            return;

        }
        println("diskfs formatted");
        disk_edit_open = 0;
        disk_edit_dirty = 0;
        disk_edit_name[0] = 0;
        disk_edit_buffer[0] = 0;
        return;

    }


    if(strcmp(command,"dfs status")==0)
    {

        shell_disk_edit_status();
        return;

    }


    if(strncmp(command,"dfs open ",9)==0)
    {

        shell_disk_edit_open(command+9);
        return;

    }


    if(strcmp(command,"dfs view")==0)
    {

        shell_disk_edit_view("");
        return;

    }


    if(strncmp(command,"dfs view ",9)==0)
    {

        shell_disk_edit_view(command+9);
        return;

    }


    if(strncmp(command,"dfs edit ",9)==0)
    {

        shell_disk_edit_replace(command+9);
        return;

    }


    if(strncmp(command,"dfs append ",11)==0)
    {

        shell_disk_edit_append(command+11);
        return;

    }


    if(strcmp(command,"dfs save")==0)
    {

        shell_disk_edit_save();
        return;

    }


    if(strncmp(command,"dfs write ",10)==0 || strncmp(command,"dfs add ",8)==0)
    {

        int append = command[4]=='a';
        char* name;
        char* data;

        if(!shell_split_two(command+(append ? 8 : 10),&name,&data))
        {
            println("Usage: dfs write/add <file> <text>");
            return;
        }
        shell_disk_modify(name,data,append);
        return;

    }


    if(strncmp(command,"dfs cat ",8)==0)
    {

        shell_disk_edit_view(command+8);
        return;

    }


    if(strncmp(command,"dfs rm ",7)==0)
    {

        shell_disk_modify(command+7,0,0);
        return;

    }


    if(strncmp(command,"disk read ",10)==0)
    {

        char sector[RAMDISK_SECTOR_SIZE];
        unsigned int index;
        if(!shell_parse_uint(command+10,&index) || !ramdisk_read(index,sector))
        {

            println("Bad sector");
            return;

        }

        println(sector);
        return;

    }


    if(strncmp(command,"disk write ",11)==0)
    {

        unsigned int index;
        char* sector;
        char* data;

        if(!shell_split_two(command+11,&sector,&data) || !shell_parse_uint(sector,&index) || !ramdisk_write(index,data))
        {

            println("Usage: disk write <sector> <text>");
            return;

        }

        println("Sector written");
        return;

    }


    if(strcmp(command,"fsinfo")==0)
    {

        shell_print_fsinfo();
        return;

    }


    if(strcmp(command,"ls")==0)
    {

        shell_list_files();
        return;

    }


    if(strncmp(command,"cat ",4)==0)
    {

        RAMFS_NODE* node = ramfs_find(command+4);
        if(node==0)
        {

            println("File not found");
            return;

        }

        if(node->directory)
        {

            println("Is a directory");
            return;

        }

        println(node->external ? node->external_data : node->data);
        return;

    }


    if(strncmp(command,"mkdir ",6)==0)
    {

        println(ramfs_mkdir(command+6) ? "Directory created" : "mkdir failed");
        return;

    }


    if(strncmp(command,"touch ",6)==0)
    {

        println(ramfs_touch(command+6) ? "File ready" : "touch failed");
        return;

    }


    if(strncmp(command,"write ",6)==0)
    {

        char* name;
        char* data;
        if(!shell_split_two(command+6,&name,&data))
        {

            println("Usage: write <file> <text>");
            return;

        }

        println(ramfs_write(name,data) ? "File written" : "write failed");
        return;

    }


    if(strncmp(command,"append ",7)==0)
    {

        char* name;
        char* data;

        if(!shell_split_two(command+7,&name,&data))
        {

            println("Usage: append <file> <text>");
            return;

        }

        println(ramfs_append(name,data) ? "File appended" : "append failed");
        return;

    }


    if(strncmp(command,"mv ",3)==0)
    {

        char* first;
        char* second;

        if(!shell_split_two(command+3,&first,&second) || !ramfs_rename(first,second))
        {

            println("Usage: mv <old> <new>");
            return;

        }

        println("Renamed");
        return;

    }


    if(strncmp(command,"rm ",3)==0)
    {

        println(ramfs_delete(command+3) ? "File deleted" : "File not found");
        return;

    }


    if(strncmp(command,"color ",6)==0)
    {

        unsigned int fg,bg;
        char *first,*second;
        if(!shell_split_two(command+6,&first,&second) || !shell_parse_uint(first,&fg) ||
           !shell_parse_uint(second,&bg) || fg>15 || bg>15)
        {
            println("Usage: color <fg> <bg> (0-15)");
            return;
        }
        vga_set_color((unsigned char)fg,(unsigned char)bg);
        println("Color changed");
        return;

    }


    if(strcmp(command,"box")==0)
    {

        vga_draw_box(10,5,60,12,0x0B);
        return;

    }


    if(strcmp(command,"rect")==0)
    {

        vga_fill_rect(18,8,44,7,' ',0x2F);
        return;

    }


    if(strcmp(command,"theme")==0)
    {

        shell_draw_theme();
        return;

    }


    if(strncmp(command,"imginfo ",8)==0)
    {

        if(!image_load_file(command+8,image))
        {
            shell_print_image_error();
            return;
        }

        image_print_info(image);
        return;

    }


    if(strncmp(command,"imgdebug ",9)==0)
    {

        shell_print_image_debug(command+9);
        return;

    }


    if(strncmp(command,"img ",4)==0)
    {

        char* file;
        unsigned int scale;

        if(!shell_split_optional_uint(command+4,&file,&scale))
        {
            println("Usage: img <file> [scale]");
            return;
        }

        if(!image_load_file(file,image))
        {
            shell_print_image_error();
            return;
        }

        vga_clear();
        image_display(image,2,2,(int)scale);
        return;

    }


    if(strncmp(command,"gimg ",5)==0)
    {

        char* file;
        unsigned int scale;

        if(!shell_split_optional_uint(command+5,&file,&scale))
        {
            println("Usage: gimg <file> [scale]");
            return;
        }

        if(!image_load_file(file,image))
        {
            shell_print_image_error();
            return;
        }

        image_display_graphics(image,0,0,(int)scale);
        return;

    }


    if(strcmp(command,"bigimg")==0)
    {

        image_display_big_demo();
        return;

    }


    if(strcmp(command,"video")==0)
    {
        if(!video_width()) println("VGA 80x25 / 320x200 fallback");
        else
        {
            print("VBE "); print_uint(video_width()); print("x"); print_uint(video_height());
            println("x32 UTF-8");
        }
        return;
    }

    if(strcmp(command,"cn")==0)
    {
        if(!video_width()) println("Chinese display needs VBE. Build with --video 800 or 1024.");
        else println("UTF-8: \u4f60\u597d\uff0c\u4e16\u754c\uff01\u6b22\u8fce\u4f7f\u7528\u4e2d\u6587\u7cfb\u7edf\u3002");
        return;
    }

    if(strcmp(command,"desktop")==0 || strcmp(command,"desktop legacy")==0)
    {
        if(disk_edit_dirty) { println("Unsaved changes: dfs save or dfs discard first"); return; }
        int native = video_width() && !strcmp(command,"desktop");
        if(native ? workspace_open() : desktop_open()) disk_edit_open = 0;
        else println("Desktop buffer unavailable. Try desktop legacy.");
        return;
    }

    if(strcmp(command,"text")==0)
    {

        vga_set_text_mode();
        return;

    }


    if(strcmp(command,"demoimg")==0)
    {

        image_make_demo(image);
        vga_clear();
        image_display(image,2,2,2);
        return;

    }


    if(strcmp(command,"net")==0)
    {

        shell_print_net();
        return;

    }


    if(strcmp(command,"sockets")==0)
    {

        unsigned int i;
        NET_SOCKET* socket;

        for(i=0;i<net_socket_count();i++)
        {
            socket = net_get_socket(i);
            if(socket)
            {
                print_uint(socket->port);
                print("  ");
                print(socket->protocol);
                print("  ");
                println(socket->state);
            }
        }

        return;

    }


    if(strncmp(command,"listen ",7)==0)
    {

        unsigned int port;
        if(!shell_parse_uint(command+7,&port) || !port || port>65535)
        {
            println("Bad port");
            return;
        }
        println(net_socket_open((unsigned short)port,"udp") ? "UDP socket bound" : "Listen failed");
        return;

    }


    if(strncmp(command,"recv ",5)==0)
    {
        unsigned int port;
        if(!shell_parse_uint(command+5,&port) || !port || port>65535)
        {
            println("Bad port");
            return;
        }
        char payload[NET_UDP_MAX+1];
        int n = net_udp_read(port,payload,sizeof(payload));
        if(n<0) println(n==-1 ? "No datagram available" : "UDP port not bound");
        else
        {
            for(int i=0;i<n;i++) if(payload[i]<' ' || payload[i]>'~') payload[i]='.';
            print("UDP "); print_uint(n); print(" bytes: "); println(payload);
        }
        return;
    }

    if(strncmp(command,"close ",6)==0)
    {

        unsigned int port;
        if(!shell_parse_uint(command+6,&port) || !port || port>65535)
        {
            println("Bad port");
            return;
        }
        println(net_socket_close((unsigned short)port) ? "Socket closed" : "Socket not found");
        return;

    }


    if(strncmp(command,"dns ",4)==0)
    {
        shell_dns(command+4);
        return;
    }

    if(!strncmp(command,"http ",5) || !strncmp(command,"https ",6))
    {
        int secure = command[4]=='s';
        shell_http(command+5+secure,secure);
        return;
    }

    if(strcmp(command,"dhcp")==0)
    {
        if(net_dhcp_refresh())
        {
            print("DHCP ACK: "); net_print_ip(net_get_device()->ip); println("");
        }
        else println("DHCP failed; settings unchanged");
        return;
    }


    if(strncmp(command,"ip ",3)==0)
    {

        IPV4_ADDR ip;
        if(!net_parse_ipv4(command+3,&ip))
        {

            println("Bad IPv4 address");
            return;

        }

        net_set_ip(ip);
        println("IP updated");
        return;

    }


    if(strncmp(command,"route ",6)==0)
    {

        IPV4_ADDR ip;
        if(!net_parse_ipv4(command+6,&ip))
        {

            println("Bad gateway address");
            return;

        }

        net_set_gateway(ip);
        println("Gateway updated");
        return;

    }


    if(strcmp(command,"arp")==0)
    {

        shell_print_arp();
        return;

    }


    if(strncmp(command,"arp add ",8)==0)
    {

        IPV4_ADDR ip;
        char* first;
        char* second;

        if(!shell_split_two(command+8,&first,&second) || !net_parse_ipv4(first,&ip) || !net_arp_add(ip,second))
        {

            println("Usage: arp add <ip> <mac>");
            return;

        }

        println("ARP entry saved");
        return;

    }


    if(strcmp(command,"link up")==0)
    {

        net_set_link(1);
        NET_DEVICE* dev = net_get_device();
        if(!dev->hardware) println("No supported NIC; run net");
        else println(dev->link_up ? "net0 link up" : "net0 enabled; no carrier");
        return;

    }


    if(strcmp(command,"link down")==0)
    {

        net_set_link(0);
        println("net0 link down");
        return;

    }


    if(strncmp(command,"ping ",5)==0)
    {

        IPV4_ADDR ip;
        if(!net_parse_ipv4(command+5,&ip))
        {

            println("Bad IPv4 address");
            return;

        }

        if(!net_ping(ip))
        {

            println("ICMP timeout or network unavailable");

        }

        return;

    }


    if(strncmp(command,"send ",5)==0)
    {

        IPV4_ADDR ip;
        char* address = command+5;
        char* payload = shell_skip_word(address);
        char* separator = address;

        while(*separator && *separator!=' ')
        {

            separator++;

        }

        if(*separator!=' ')
        {

            println("Usage: send <ip> <text>");
            return;

        }

        *separator = 0;
        if(!net_parse_ipv4(address,&ip))
        {

            println("Bad IPv4 address");
            return;

        }

        if(!net_send(ip,payload))
        {

            println("Send failed");

        }

        return;

    }


    if(strncmp(command,"netsend ",8)==0)
    {

        println(net_send_raw_demo(command+8) ? "ethernet frame sent" : "hardware send failed");
        return;

    }


    if(strncmp(command,"arpreq ",7)==0)
    {

        IPV4_ADDR ip;
        if(!net_parse_ipv4(command+7,&ip))
        {
            println("Bad IPv4 address");
            return;
        }

        println(net_send_arp_request(ip) ? "arp request sent" : "arp send failed");
        return;

    }


    if(strncmp(command,"udp ",4)==0)
    {

        IPV4_ADDR ip;
        char *address,*args,*port_text,*payload;
        unsigned int port;

        if(!shell_split_two(command+4,&address,&args) || !shell_split_two(args,&port_text,&payload))
        {
            println("Usage: udp <ip> <port> <text>");
            return;
        }

        if(!shell_parse_uint(port_text,&port) || !port || port>65535)
        {
            println("Bad port");
            return;
        }
        if(!net_parse_ipv4(address,&ip))
        {
            println("Bad IPv4 address");
            return;
        }

        println(net_send_udp(ip,(unsigned short)port,payload) ? "udp packet sent" : "udp send failed");
        return;

    }


    if(strncmp(command,"rx ",3)==0)
    {

        net_receive_demo(command+3);
        return;

    }


    if(strncmp(command,"alloc ",6)==0)
    {
        unsigned int size;
        void* address = shell_parse_uint(command+6,&size) ? kmalloc(size) : 0;


        if(address==0)
        {

            println("Allocation failed");
            return;

        }


        print("Allocated ");
        print_uint(size);
        print(" bytes at ");
        print_hex((unsigned int)address);
        println("");
        return;

    }


    if(strncmp(command,"echo ",5)==0)
    {

        println(command+5);
        return;

    }


    if(strcmp(command,"reboot")==0)
    {

        println("Rebooting...");
        system_reboot();
        return;

    }


    if(strcmp(command,"shutdown")==0)
    {

        println("Shutting down...");
        system_shutdown();
        return;

    }


    if(strcmp(command,"halt")==0)
    {

        println("System halted");
        system_halt();
        return;

    }


    print("Unknown command: ");
    println(command);

}



/* The model never gets the terminal's wider permissions, even inside the UI.
   Execute the matched literal, never the remote input or a command prefix. */
int shell_inspect(char* command,char* output,unsigned int capacity)
{
    static char* const allowed[] = {AI_DIAGNOSTICS};
    if(!command || !output || !capacity) return 0;
    for(unsigned int i=0;i<sizeof(allowed)/sizeof(*allowed);i++)
    {
        if(strcmp(command,allowed[i])) continue;
        CONSOLE_TARGET saved = console_capture(output,capacity);
        shell_execute(allowed[i]);
        console_capture(saved.output,saved.capacity);
        return 1;
    }
    return 0;
}

/* The terminal shares the shell's implementations, but must not change video
   modes, working directory or a file being edited in a separate window. */
void shell_terminal(char* line,char* output,unsigned int capacity)
{
    static char* allowed[] = {
        "info", "mem", "e820", "ps", "ticks", "date", "time", "uptime", "spawn", "devs",
        "ls", "fsinfo", "dfs", "dfs pwd", "dfs ls", "dfs space", "net", "arp", "cn", "video",
        "run hello", "run mem", "run ipc", "run clock", "ai"
    };
    static char* with_args[] = { "echo ", "kill ", "dfs cat ", "run upper ", "run wc ", "run read ", "ai ", "https " };
    if(!output || !capacity) return;
    char command[SHELL_INPUT_MAX];
    shell_copy_text(command,line,sizeof(command));
    int ok = 0;
    for(unsigned int i=0;i<sizeof(allowed)/sizeof(*allowed);i++)
        if(!strcmp(command,allowed[i])) ok = 1;
    for(unsigned int i=0;i<sizeof(with_args)/sizeof(*with_args);i++)
        if(!strncmp(command,with_args[i],strlen(with_args[i]))) ok = 1;
    console_capture(output,capacity);
    if(!strcmp(command,"help"))
    {
        println("info mem e820 ps ticks date time uptime spawn kill devs echo");
        println("ls fsinfo dfs ls/pwd/space/cat net arp cn video");
        println("ai key/status/reset/forget | ai [cn] <question> | https <host> [/path]");
        println("run hello/mem/ipc/clock/upper/wc/read");
    }
    else if(ok) shell_execute(command);
    else println("Unavailable in desktop. Type help or return to the shell.");
    console_capture(0,0);
}

void shell_poll(void)
{
    if(!workspace_active()) { desktop_poll(); return; }
    workspace_poll();
    if(!workspace_active()) shell_prompt();
}

void shell_init()
{
    image = vm_alloc((sizeof(IMAGE)+PAGE_SIZE-1)/PAGE_SIZE);
    disk_edit_buffer = vm_alloc((2*DISKFS_DATA_MAX+PAGE_SIZE-1)/PAGE_SIZE);
    if(!image || !disk_edit_buffer)
    {
        println("Not enough RAM for shell buffers");
        system_halt();
    }
    disk_read_buffer = disk_edit_buffer+DISKFS_DATA_MAX;

    shell_reset_input();
    shell_prompt();

}



void shell_handle_key(char c)
{
    if(workspace_active())
    {
        workspace_key(c);
        if(!workspace_active()) shell_prompt();
        return;
    }

    if(key_length>=0)
    {
        int previous = key_length;
        char* result = shell_key_input(c);
        if(result) { println(""); println(result); shell_prompt(); }
        else if(previous<key_length) vga_put_char('*');
        else if(previous>key_length) vga_backspace();
        return;
    }

    if(vga_is_graphics_mode())
    {
        if(desktop_key(c)) return;
        if(c==27)
        {
            desktop_close();
            if(vga_is_graphics_mode()) vga_set_text_mode();
            shell_reset_input();
            shell_prompt();
        }

        return;
    }


    if(c=='\n')
    {

        vga_put_char('\n');
        input_buffer[input_length] = 0;
        shell_execute(input_buffer);
        shell_reset_input();
        if(!vga_is_graphics_mode() && key_length<0) shell_prompt();
        return;

    }


    if(c=='\b')
    {

        if(input_length>0)
        {

            input_length--;
            input_buffer[input_length] = 0;
            vga_backspace();

        }


        return;

    }


    if(input_length>=SHELL_INPUT_MAX-1)
    {

        return;

    }


    input_buffer[input_length] = c;
    input_length++;
    input_buffer[input_length] = 0;
    vga_put_char(c);

}
