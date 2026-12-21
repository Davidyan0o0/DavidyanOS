#include "user/lib.h"

int main(void)
{
    int parent = syscall(SYS_PARENT,0,0,0);
    char request[4];
    if(!parent || receive(parent,request,sizeof(request))!=4 || request[0]!='p' ||
       request[1]!='i' || request[2]!='n' || request[3]!='g') return 1;
    if(send(parent,"pong",4)!=4) return 1;
    syscall(SYS_SLEEP,5,0,0);
    return 42;
}
