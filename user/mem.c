#include "user/lib.h"

int main(void)
{
    unsigned char* p = allocate(8193);
    if(!p || p[0] || p[8192]) return 1;
    p[0] = 17;
    p[8192] = 42;
    if(p[0]!=17 || release(p+1)!=-1 || release(p+4096)!=-1 || release(arguments)!=-1 ||
       release((void*)USER_BASE)!=-1 || allocate(0xffffffff) || release(p) ||
       release(p)!=-1 || syscall(SYS_WRITE,(unsigned int)p,1,0)!=-1) return 1;
    p = allocate(8193);
    if(!p || p[0] || p[8192] || release(p)) return 1;
    write_text("Memory test passed");
    return 0;
}
