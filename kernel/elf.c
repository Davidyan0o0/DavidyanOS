#include "kernel/elf.h"
#include "kernel/lib/string.h"

typedef struct {
    unsigned char ident[16];
    unsigned short type, machine;
    unsigned int version, entry, phoff, shoff, flags;
    unsigned short ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} ELF_HEADER;

typedef struct {
    unsigned int type, offset, vaddr, paddr, filesz, memsz, flags, align;
} PROGRAM_HEADER;

_Static_assert(sizeof(ELF_HEADER)==52 && sizeof(PROGRAM_HEADER)==32,"ELF32 header layout");

enum { PT_NULL=0, PT_LOAD=1, PT_NOTE=4, PT_PHDR=6, PT_GNU_STACK=0x6474e551 };
enum { PF_X=1, PF_W=2, PF_R=4 };

/* Static ELF32/i386 only. Do not consult section headers or physical addresses.
   Require ascending, page-disjoint PT_LOADs: the 386 has no subpage permissions
   or NX. Check the complete load plan before allocating any segment. */
int elf_load(USER_SPACE* space,unsigned char* image,unsigned int size,unsigned int* entry)
{
    ELF_HEADER h;
    if(size<sizeof(h) || size>USER_FILE_MAX) return ELF_INVALID;
    memcpy(&h,image,sizeof(h));
    if(h.ident[0]!=0x7f || h.ident[1]!='E' || h.ident[2]!='L' || h.ident[3]!='F' ||
       h.ident[4]!=1 || h.ident[5]!=1 || h.ident[6]!=1 || h.type!=2 || h.machine!=3 ||
       h.version!=1 || h.flags || h.ehsize!=sizeof(h) || h.phentsize!=sizeof(PROGRAM_HEADER) ||
       !h.phnum || h.phnum>32 || h.phoff<sizeof(h) || h.phoff>size ||
       h.phnum>(size-h.phoff)/sizeof(PROGRAM_HEADER)) return ELF_INVALID;

    int executable = 0;
    unsigned int next = USER_BASE;
    PROGRAM_HEADER plan[32];
    memcpy(plan,image+h.phoff,h.phnum*sizeof(PROGRAM_HEADER));
    for(unsigned int i=0;i<h.phnum;i++)
    {
        PROGRAM_HEADER* p = &plan[i];
        if(p->type==PT_NULL || p->type==PT_NOTE || p->type==PT_PHDR) continue;
        if(p->type==PT_GNU_STACK && !(p->flags&PF_X)) continue;
        /* In particular reject PT_INTERP, PT_DYNAMIC and TLS. */
        if(p->type!=PT_LOAD || p->filesz>p->memsz || p->offset>size || p->filesz>size-p->offset ||
           !(p->flags&PF_R) || (p->flags&~7U) || (p->flags&(PF_W|PF_X))==(PF_W|PF_X) ||
           p->vaddr%PAGE_SIZE!=p->offset%PAGE_SIZE || (p->align &&
           ((p->align&(p->align-1)) || (p->vaddr%p->align!=p->offset%p->align)))) return ELF_INVALID;
        if(!p->memsz) continue;
        if(p->vaddr<next || p->vaddr>=USER_LIMIT || p->memsz>USER_LIMIT-p->vaddr) return ELF_INVALID;
        next = (p->vaddr+p->memsz+PAGE_SIZE-1)&~(PAGE_SIZE-1);
        if((p->flags&PF_X) && h.entry>=p->vaddr && h.entry-p->vaddr<p->filesz) executable = 1;
    }
    if(!executable) return ELF_INVALID;

    for(unsigned int i=0;i<h.phnum;i++)
    {
        PROGRAM_HEADER* p = &plan[i];
        if(p->type!=PT_LOAD || !p->memsz) continue;
        void* dest = vm_user_segment(space,p->vaddr,p->memsz,p->flags&PF_W);
        if(!dest) return ELF_NO_MEMORY;
        /* Fresh pages are zeroed, including BSS and partial-page padding. */
        memcpy(dest,image+p->offset,p->filesz);
    }
    *entry = h.entry;
    return ELF_OK;
}
