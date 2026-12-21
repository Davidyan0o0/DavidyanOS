#include "user/lib.h"

int main(void)
{
    for(;;) syscall(SYS_SLEEP,100,0,0);
}
