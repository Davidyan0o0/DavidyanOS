#include "kernel/lib/string.h"
#include <stdint.h>


int strlen(const char* text)
{

    int length = 0;


    while(text[length])
    {

        length++;

    }


    return length;

}



int strcmp(const char* left,const char* right)
{

    while(*left && *right && *left==*right)
    {

        left++;
        right++;

    }


    return (unsigned char)*left-(unsigned char)*right;

}



int strncmp(const char* left,const char* right,int count)
{

    int i;


    for(i=0;i<count;i++)
    {

        if(left[i]!=right[i] || left[i]==0 || right[i]==0)
        {

            return (unsigned char)left[i]-(unsigned char)right[i];

        }

    }


    return 0;

}



void* memset(void* dest,int value,int count)
{

    unsigned char* bytes = (unsigned char*)dest;
    int i;


    for(i=0;i<count;i++)
    {

        bytes[i] = (unsigned char)value;

    }


    return dest;

}



void* memcpy(void* dest,const void* src,int count)
{

    unsigned char* dest_bytes = (unsigned char*)dest;
    const unsigned char* src_bytes = src;
    int i;


    for(i=0;i<count;i++)
    {

        dest_bytes[i] = src_bytes[i];

    }


    return dest;

}

void* memmove(void* dest,const void* src,unsigned int count)
{
    unsigned char* out = dest;
    const unsigned char* in = src;
    if((uintptr_t)out<=(uintptr_t)in) return memcpy(dest,src,count);
    while(count) { count--; out[count] = in[count]; }
    return dest;
}

int memcmp(const void* left,const void* right,unsigned int count)
{
    const unsigned char *a = left,*b = right;
    for(unsigned int i=0;i<count;i++) if(a[i]!=b[i]) return a[i]-b[i];
    return 0;
}
