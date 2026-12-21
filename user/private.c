#include "user/lib.h"

/* Both processes must observe the data initializer and a zeroed BSS, even
   across page boundaries, at precisely the same virtual addresses. */
static volatile unsigned int value = 12345;
static volatile unsigned char bss[5000];

int main(void)
{
    unsigned int pid = syscall(SYS_PID,0,0,0);
    if(value!=12345 || bss[0] || bss[4999]) return 1;
    value = bss[4999] = pid;
    if(!syscall(SYS_PARENT,0,0,0))
    {
        int child = spawn("/bin/private.elf","");
        if(child<0 || wait_child(child)!=0) return 1;
    }
    syscall(SYS_SLEEP,5,0,0);
    return value!=pid || bss[4999]!=pid || syscall(SYS_WRITE,0x100000,1,0)!=-1 ||
           syscall(SYS_WRITE,USER_TOP-1,2,0)!=-1 || syscall(SYS_WRITE,0xffffffff,8,0)!=-1 ||
           read_file("/bin/private.elf",(void*)USER_BASE,8192)!=-1 ||
           spawn((char*)0x100000,"")!=-1;
}
