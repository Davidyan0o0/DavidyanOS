#ifndef DESKTOP_H
#define DESKTOP_H

int desktop_open(void);
void desktop_poll(void);
/* An unconsumed Esc belongs to the shell, including in other VGA viewers. */
int desktop_key(char c);
void desktop_close(void);

#endif
