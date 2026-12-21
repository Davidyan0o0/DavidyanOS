#ifndef MEMORY_USER_H
#define MEMORY_USER_H

#include "kernel/memory/paging.h"
#include "user/abi.h"

#define USER_STACK (USER_TOP-4*PAGE_SIZE)
#define USER_LIMIT (USER_STACK-PAGE_SIZE) /* Leave the page below the stack unmapped. */

/* Private PDE 1. Kernel aliases let the shell copy between address spaces
   without borrowing a user CR3 or exposing user pointers to drivers. */
typedef struct {
    unsigned int pd[1024], pt[1024];
    unsigned char* alias[1024];
} USER_SPACE;

USER_SPACE* vm_user_create(char* text);
void vm_user_destroy(USER_SPACE* space);
void* vm_user_segment(USER_SPACE* space,unsigned int address,unsigned int length,int writable);
unsigned int vm_user_alloc(USER_SPACE* space,unsigned int bytes);
int vm_user_free(USER_SPACE* space,unsigned int address);
int vm_user_access(USER_SPACE* space,unsigned int address,unsigned int length,int writable);
int vm_user_copy(USER_SPACE* space,unsigned int address,void* buffer,unsigned int length,int to_user);
int vm_user_string(USER_SPACE* space,unsigned int address,char* out,unsigned int capacity);

#endif
