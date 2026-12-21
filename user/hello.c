#include "user/lib.h"

int main(void)
{
    write_text("Hello from Ring 3, pid="); number(syscall(SYS_PID,0,0,0));
    write_text(" ticks="); number(syscall(SYS_TICKS,0,0,0));
    if(*arguments) { write_text(" "); write_text(arguments); }
    return 0;
}
