#ifndef USER_LIB_H
#define USER_LIB_H

#include "user/abi.h"

#define arguments ((char*)USER_ARGS)

static inline int syscall(unsigned int call,unsigned int a,unsigned int b,unsigned int c)
{
    int result;
    asm volatile("int $0x80" : "=a"(result) : "a"(call),"b"(a),"c"(b),"d"(c) : "memory","cc");
    return result;
}

static inline unsigned int length(const char* text)
{
    unsigned int n = 0;
    while(text[n]) n++;
    return n;
}

static inline int write_text(const char* text)
{
    return syscall(SYS_WRITE,(unsigned int)text,length(text),0);
}

static inline void number(unsigned int value)
{
    char buf[11];
    char* p = buf+10;
    *p = 0;
    do { *--p = '0'+value%10; } while((value/=10));
    write_text(p);
}

static inline int read_file(const char* path,void* data,unsigned int capacity)
{
    return syscall(SYS_READ_FILE,(unsigned int)path,(unsigned int)data,capacity);
}

/* The shell grants writes to one explicit destination outside /bin only:
   run write /file text   or   run /my.elf +/file args (the + is stripped). */
static inline int write_file(const char* path,const void* data,unsigned int size)
{
    return syscall(SYS_WRITE_FILE,(unsigned int)path,(unsigned int)data,size);
}

static inline void* allocate(unsigned int bytes)
{
    return (void*)syscall(SYS_ALLOC,bytes,0,0);
}

static inline int release(void* base)
{
    return syscall(SYS_FREE,(unsigned int)base,0,0);
}

static inline int spawn(const char* path,const char* text)
{
    return syscall(SYS_SPAWN,(unsigned int)path,(unsigned int)text,0);
}

static inline int wait_child(unsigned int pid)
{
    return syscall(SYS_WAIT,pid,0,0);
}

/* One message per inbox. Send fails on a full inbox; receive blocks until
   delivery or peer exit. Receive before reaping the child with wait_child. */
static inline int send(unsigned int peer,const void* data,unsigned int length)
{
    return syscall(SYS_SEND,peer,(unsigned int)data,length);
}

static inline int receive(unsigned int peer,void* data,unsigned int capacity)
{
    return syscall(SYS_RECV,peer,(unsigned int)data,capacity);
}

#endif
