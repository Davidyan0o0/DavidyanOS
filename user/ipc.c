#include "user/lib.h"

int main(void)
{
    char reply[5] = {0};
    int child = spawn("/bin/child.elf","");
    if(child<0 || send(child,"ping",4)!=4 || receive(child,reply,4)!=4 ||
       reply[0]!='p' || reply[1]!='o' || reply[2]!='n' || reply[3]!='g') return 1;
    int status = wait_child(child);
    if(status!=42 || wait_child(child)!=-1) return 1;
    write_text("IPC reply: "); write_text(reply); write_text(", child status="); number(status);
    return 0;
}
