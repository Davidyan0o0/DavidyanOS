#include "kernel/memory/user.h"
#include "kernel/lib/string.h"

#define PRESENT 1U
#define WRITE 2U
#define USER 4U
/* Software bits in the private PTEs, never copied from an ELF header. */
#define FIRST 0x200U
#define HEAP  0x400U
#define INDEX(addr) (((addr)-USER_BASE)/PAGE_SIZE)

_Static_assert(sizeof(USER_SPACE)==3*PAGE_SIZE,"one page each for PD, PT and aliases");

/* Only modify non-running spaces from the master directory. vm_alloc gives
   zeroed virtual runs; consecutive pages need not be physically adjacent. */
static unsigned char* map_run(USER_SPACE* space,unsigned int first,unsigned int pages,unsigned int flags)
{
    if(first>=1024 || !pages || pages>1024-first) return 0;
    for(unsigned int i=0;i<pages;i++)
        if(space->pt[first+i]&PRESENT) return 0;
    unsigned char* base = vm_alloc(pages);
    if(!base) return 0;
    for(unsigned int i=0;i<pages;i++)
    {
        unsigned char* page = base+i*PAGE_SIZE;
        space->alias[first+i] = page;
        space->pt[first+i] = vm_physical(page)|PRESENT|USER|flags|(i ? 0 : FIRST);
    }
    return base;
}

static void unmap_run(USER_SPACE* space,unsigned int first)
{
    unsigned int end = first+1;
    while(end<1024 && (space->pt[end]&(PRESENT|FIRST))==PRESENT) end++;
    vm_free(space->alias[first],end-first);
    for(unsigned int i=first;i<end;i++)
    {
        space->pt[i] = 0;
        space->alias[i] = 0;
    }
}

USER_SPACE* vm_user_create(char* text)
{
    unsigned int n = strlen(text);
    if(n>=USER_TEXT) return 0;
    USER_SPACE* space = vm_alloc(3);
    if(!space) return 0;
    space->pd[1] = vm_physical(space->pt)|PRESENT|USER|WRITE;
    space->pd[1023] = vm_physical(space->pd)|PRESENT|WRITE;
    unsigned char* stack = map_run(space,INDEX(USER_STACK),(USER_TOP-USER_STACK)/PAGE_SIZE,WRITE);
    if(!stack)
    {
        vm_free(space,3);
        return 0;
    }
    memcpy(stack+(USER_ARGS-USER_STACK),text,n+1);
    return space;
}

void vm_user_destroy(USER_SPACE* space)
{
    for(unsigned int i=0;i<1024;i++)
        if(space->pt[i]&FIRST) unmap_run(space,i);
    vm_free(space,3);
}

void* vm_user_segment(USER_SPACE* space,unsigned int address,unsigned int length,int writable)
{
    if(!length || address<USER_BASE || address>=USER_LIMIT || length>USER_LIMIT-address) return 0;
    unsigned int offset = address%PAGE_SIZE;
    unsigned int pages = (offset+length+PAGE_SIZE-1)/PAGE_SIZE;
    unsigned char* base = map_run(space,INDEX(address),pages,writable ? WRITE : 0);
    return base ? base+offset : 0;
}

unsigned int vm_user_alloc(USER_SPACE* space,unsigned int bytes)
{
    if(!bytes || bytes>USER_LIMIT-USER_BASE) return 0;
    unsigned int pages = (bytes+PAGE_SIZE-1)/PAGE_SIZE;
    unsigned int first = 0;
    for(unsigned int i=0;i<INDEX(USER_LIMIT);i++)
    {
        if(space->pt[i]&PRESENT) first = i+1;
        else if(i+1-first==pages)
            return map_run(space,first,pages,WRITE|HEAP) ? USER_BASE+first*PAGE_SIZE : 0;
    }
    return 0;
}

int vm_user_free(USER_SPACE* space,unsigned int address)
{
    if(address<USER_BASE || address>=USER_LIMIT || address%PAGE_SIZE) return -1;
    unsigned int first = INDEX(address);
    if((space->pt[first]&(FIRST|HEAP))!=(FIRST|HEAP)) return -1;
    unmap_run(space,first);
    return 0;
}

int vm_user_access(USER_SPACE* space,unsigned int address,unsigned int length,int writable)
{
    if(address<USER_BASE || address>=USER_TOP || length>USER_TOP-address) return 0;
    unsigned int mask = USER|PRESENT|(writable ? WRITE : 0);
    unsigned int last = INDEX(length ? address+length-1 : address);
    for(unsigned int i=INDEX(address);i<=last;i++)
        if((space->pt[i]&mask)!=mask) return 0;
    return 1;
}

int vm_user_copy(USER_SPACE* space,unsigned int address,void* buffer,unsigned int length,int to_user)
{
    if(!vm_user_access(space,address,length,to_user)) return 0;
    unsigned char* kernel = buffer;
    while(length)
    {
        unsigned int offset = address%PAGE_SIZE;
        unsigned char* user = space->alias[INDEX(address)]+offset;
        unsigned int n = length<PAGE_SIZE-offset ? length : PAGE_SIZE-offset;
        if(to_user) memcpy(user,kernel,n);
        else memcpy(kernel,user,n);
        address += n;
        kernel += n;
        length -= n;
    }
    return 1;
}

int vm_user_string(USER_SPACE* space,unsigned int address,char* out,unsigned int capacity)
{
    for(unsigned int i=0;i<capacity;i++)
    {
        if(!vm_user_copy(space,address+i,out+i,1,0)) return 0;
        if(!out[i]) return 1;
    }
    return 0;
}
