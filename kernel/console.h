#ifndef CONSOLE_H
#define CONSOLE_H


void console_init();
typedef struct { char* output; unsigned int capacity; } CONSOLE_TARGET;
CONSOLE_TARGET console_capture(char* output,unsigned int capacity);
void console_putchar(char c);

void print(char* str);

void println(char* str);

void print_uint(unsigned int value);

void print_hex(unsigned int value);


#endif
