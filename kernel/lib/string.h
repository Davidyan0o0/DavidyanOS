#ifndef STRING_H
#define STRING_H


int strlen(const char* text);

int strcmp(const char* left,const char* right);

int strncmp(const char* left,const char* right,int count);

void* memset(void* dest,int value,int count);

void* memcpy(void* dest,const void* src,int count);
void* memmove(void* dest,const void* src,unsigned int count);
int memcmp(const void* left,const void* right,unsigned int count);


#endif
