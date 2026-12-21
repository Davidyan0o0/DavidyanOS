#include "user/lib.h"

int main(void)
{
    char* data = allocate(USER_FILE_MAX);
    if(!data) return 1;
    int n = read_file(arguments,data,USER_FILE_MAX);
    if(n<0) write_text("Read failed");
    else if(!n) write_text("Empty file");
    else
    {
        /* The file API is binary. Display only a bounded text preview. */
        unsigned int size = (unsigned int)n>USER_OUTPUT ? USER_OUTPUT-3 : (unsigned int)n;
        for(unsigned int i=0;i<size;i++)
            if(data[i]!='\n' && (data[i]<' ' || data[i]>'~')) data[i] = '.';
        syscall(SYS_WRITE,(unsigned int)data,size,0);
        if(size<(unsigned int)n) write_text("...");
    }
    return release(data) || n<0;
}
