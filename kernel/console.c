#include "console.h"
#include "../drivers/video/vga.h"

static char* capture;
static unsigned int remaining;

CONSOLE_TARGET console_capture(char* output,unsigned int capacity)
{
    CONSOLE_TARGET previous = {capture,remaining};
    capture = output;
    remaining = capacity;
    if(capture && remaining) *capture = 0;
    return previous;
}

void console_putchar(char c)
{
    if(!capture) vga_put_char(c);
    else if(remaining>1)
    {
        *capture++ = c;
        *capture = 0;
        remaining--;
    }
}

void console_init()
{

    vga_init();

}



void print(char* str)
{
    if(!capture) vga_write(str);
    else while(*str && remaining>1) console_putchar(*str++);
}



void println(char* str)
{
    print(str);
    console_putchar('\n');
}



void print_uint(unsigned int value)
{

    char buffer[11];
    int index = 0;


    if(value==0)
    {

        console_putchar('0');
        return;

    }


    while(value>0)
    {

        buffer[index] = '0' + (value%10);
        value = value/10;
        index++;

    }


    while(index>0)
    {

        index--;
        console_putchar(buffer[index]);

    }

}



void print_hex(unsigned int value)
{

    char* digits = "0123456789ABCDEF";
    int shift;


    print("0x");


    for(shift=28;shift>=0;shift-=4)
    {

        console_putchar(digits[(value>>shift)&0xF]);

    }
}
