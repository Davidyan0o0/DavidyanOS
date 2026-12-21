#ifndef HTTPS_H
#define HTTPS_H

/* Foreground only. GET when body is NULL, otherwise POST JSON. The result is
   the HTTP status or a negative error. response holds the decoded body. */
int https_request(char* host,unsigned short port,char* path,char* token,char* body,
                  char* response,unsigned int capacity);
char* https_error(void);

#endif
