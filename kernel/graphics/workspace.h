#ifndef WORKSPACE_H
#define WORKSPACE_H

/* Foreground only. Failure leaves the current video and input modes intact. */
int workspace_open(void);
void workspace_poll(void);
int workspace_key(char c);
int workspace_active(void);

#endif
