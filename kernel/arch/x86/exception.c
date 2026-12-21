#include "kernel/arch/x86/exception.h"

#include "kernel/console.h"
#include "kernel/task.h"
#include "drivers/video/vga.h"


unsigned int* exception_handler(unsigned int vector,unsigned int error_code,unsigned int ip,unsigned int cs)
{

    asm volatile("cli");
    unsigned int address;
    asm volatile("mov %%cr2,%0" : "=r"(address));
    if((cs&3)==3 && vector!=2 && vector!=8 && vector!=18)
        return task_user_fault(vector,error_code,vector==14 ? address : ip);
    console_capture(0,0);
    if(vga_is_graphics_mode()) vga_set_text_mode();

    println("");
    println("CPU Exception");
    print("  Vector: ");
    print_uint(vector);
    println("");
    print("  Error Code: ");
    print_uint(error_code);
    println("");
    print("  Instruction: "); print_hex(ip); println("");
    if(vector==14)
    {
        print("  Page fault at: ");
        print_hex(address);
        println("");
    }
    println("System halted");

    while(1)
    {

        asm volatile("hlt");

    }
}
