#include "mouse.h"

#include "drivers/video/vga.h"
#include "kernel/arch/x86/io.h"
#include "kernel/arch/x86/interrupts.h"
#include "kernel/arch/x86/timer.h"

#define PS2_DATA 0x60
#define PS2_COMMAND 0x64
#define OUTPUT_FULL 0x01
#define INPUT_BUSY 0x02
#define AUX_DATA 0x20
#define RX_ERROR 0xC0
#define WAIT_LIMIT 100000
#define QUEUE_SIZE 32

static int ready;
static unsigned char packet[3];
static unsigned int phase,last_tick;

/* Keep the position at each button edge, but coalesce intervening motion. */
static MOUSE_STATE latest,edges[QUEUE_SIZE];
static unsigned int head,tail;
static int moved;
static int range_width = VGA_GRAPHICS_WIDTH, range_height = VGA_GRAPHICS_HEIGHT;

static int ps2_write(unsigned short port,unsigned char value)
{
    for(int i=0;i<WAIT_LIMIT;i++)
    {
        if(!(inb(PS2_COMMAND)&INPUT_BUSY))
        {
            outb(port,value);
            return 1;
        }
    }
    return 0;
}

static int ps2_reply(int source)
{
    for(int i=0;i<WAIT_LIMIT;i++)
    {
        unsigned char status = inb(PS2_COMMAND);
        if(!(status&OUTPUT_FULL)) continue;
        int data = inb(PS2_DATA);
        if(status&RX_ERROR) return -1;
        if((status&AUX_DATA)==source) return data;
    }
    return -1;
}

static int mouse_command(unsigned char command)
{
    for(int attempt=0;attempt<3;attempt++)
    {
        if(!ps2_write(PS2_COMMAND,0xD4) || !ps2_write(PS2_DATA,command)) return 0;
        int reply = ps2_reply(AUX_DATA);
        if(reply==0xFA) return 1;
        if(reply!=0xFE) break; /* Retry only on RESEND. */
    }
    return 0;
}

int mouse_init(void)
{
    ready = 0;
    /* With IRQs still off, inhibit both ports before reading the command byte.
       Otherwise a pending scancode can be mistaken for the controller reply. */
    if(ps2_write(PS2_COMMAND,0xAD) && ps2_write(PS2_COMMAND,0xA7))
    {
        for(int i=0;i<32 && (inb(PS2_COMMAND)&OUTPUT_FULL);i++) inb(PS2_DATA);
        if(ps2_write(PS2_COMMAND,0x20))
        {
            int config = ps2_reply(0);
            /* Enable IRQ12 AND clear the auxiliary clock inhibit bit. Keep
               keyboard translation and the other controller settings intact. */
            ready = config>=0 && ps2_write(PS2_COMMAND,0xA8) &&
                    ps2_write(PS2_COMMAND,0x60) && ps2_write(PS2_DATA,(config|2)&~0x20) &&
                    mouse_command(0xF6) && mouse_command(0xF4);
        }
    }
    if(!ready) ps2_write(PS2_COMMAND,0xA7);
    if(!ps2_write(PS2_COMMAND,0xAE)) ready = 0;
    return ready;
}

static int clamp(int pos,int extent)
{
    if(pos<0) return 0;
    return pos>=extent ? extent-1 : pos;
}

static void mouse_packet(void)
{
    unsigned char flags = packet[0];
    unsigned int buttons = flags&7;
    /* The sign bits are the ninth bits, not copies of bit 7. Overflow
       invalidates motion but must not strand a pressed button. */
    if(!(flags&0xC0))
    {
        int dx = packet[1] - ((flags&0x10) ? 256 : 0);
        int dy = packet[2] - ((flags&0x20) ? 256 : 0);
        latest.x = clamp(latest.x+dx,range_width);
        latest.y = clamp(latest.y-dy,range_height);
        moved = 1;
    }
    if(buttons!=latest.buttons)
    {
        latest.buttons = buttons;
        edges[head] = latest;
        head = (head+1)%QUEUE_SIZE;
        if(head==tail) tail = (tail+1)%QUEUE_SIZE;
        moved = 0;
    }
}

void mouse_handler(void)
{
    /* Drain an available burst, never wait for the rest of a packet or
       consume bytes belonging to IRQ1. The IRQ stub owns both PIC EOIs. */
    for(int i=0;i<32;i++)
    {
        unsigned char status = inb(PS2_COMMAND);
        if((status&(OUTPUT_FULL|AUX_DATA))!=(OUTPUT_FULL|AUX_DATA)) break;
        unsigned char data = inb(PS2_DATA);
        if(!ready || (status&RX_ERROR))
        {
            phase = 0;
            continue;
        }
        unsigned int now = timer_get_ticks();
        if(now-last_tick>5) phase = 0;
        last_tick = now;
        if(!phase && !(data&8)) continue;
        packet[phase++] = data;
        if(phase==3)
        {
            phase = 0;
            mouse_packet();
        }
    }
}

int mouse_set_range(int width,int height,MOUSE_STATE* state)
{
    if(width<1 || width>65535 || height<1 || height>65535 || !state) return 0;
    unsigned int flags = irq_save();
    range_width = width;
    range_height = height;
    tail = head;
    moved = 0;
    latest.x = width/2;
    latest.y = height/2;
    *state = latest;
    irq_restore(flags);
    return ready;
}

int mouse_center(MOUSE_STATE* state)
{
    return mouse_set_range(VGA_GRAPHICS_WIDTH,VGA_GRAPHICS_HEIGHT,state);
}

int mouse_read(MOUSE_STATE* state)
{
    unsigned int flags = irq_save();
    int available = moved || tail!=head;
    if(tail!=head)
    {
        *state = edges[tail];
        tail = (tail+1)%QUEUE_SIZE;
    }
    else if(moved)
    {
        *state = latest;
        moved = 0;
    }
    irq_restore(flags);
    return available;
}
