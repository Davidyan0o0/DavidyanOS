#include "user/lib.h"

int main(void);

__attribute__((section(".start"),noreturn)) void _start(void)
{
    syscall(SYS_EXIT,main(),0,0);
    __builtin_unreachable();
}
