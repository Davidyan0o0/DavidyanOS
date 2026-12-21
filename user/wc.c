#include "user/lib.h"

int main(void)
{
    unsigned int bytes = 0, words = 0;
    for(;arguments[bytes];bytes++)
        if(arguments[bytes]!=' ' && (!bytes || arguments[bytes-1]==' ')) words++;
    write_text("words="); number(words); write_text(" bytes="); number(bytes);
    return 0;
}
