#ifndef SHELL_H
#define SHELL_H


void shell_init();

void shell_handle_key(char c);
void shell_poll(void);
void shell_terminal(char* line,char* output,unsigned int capacity);
int shell_inspect(char* command,char* output,unsigned int capacity);
/* Hidden entry is separate from command history in both terminals. */
int shell_key_length(void);
char* shell_key_input(char c);


#endif
