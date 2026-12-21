#include "user/lib.h"

int main(void)
{
    for(char* p=arguments;*p;p++)
        if(*p>='a' && *p<='z') *p -= 'a'-'A';
    return write_text(arguments)<0;
}
