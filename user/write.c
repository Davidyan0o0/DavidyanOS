#include "user/lib.h"

int main(void)
{
    char* data = arguments;
    while(*data && *data!=' ') data++;
    if(!*data) { write_text("Usage: run write <path> <text>"); return 1; }
    *data++ = 0;
    int n = write_file(arguments,data,length(data));
    if(n<0) { write_text("Write failed"); return 1; }
    write_text("Wrote "); number(n); write_text(" bytes");
    return 0;
}
