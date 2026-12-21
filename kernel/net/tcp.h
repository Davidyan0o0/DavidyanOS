#ifndef TCP_H
#define TCP_H

#include <stddef.h>
#include "kernel/net/net.h"

/* Called by net_poll for validated IPv4 protocol 6. Returns 1 if handled,
   0 if dropped. Never sends, waits or polls from the receive path. */
int tcp_receive(IPV4_ADDR src,IPV4_ADDR dst,unsigned char* segment,unsigned int length);

#define HTTP_REQUEST_MAX 536
#define HTTP_ERR_INVALID (-1)  /* Invalid arguments or request too long. */
#define HTTP_ERR_NETWORK (-2)  /* Link, ARP or transmit failure. */
#define HTTP_ERR_TIMEOUT (-3)  /* No progress or overall deadline reached. */
#define HTTP_ERR_RESET   (-4)  /* Connection refused or reset by peer. */
#define HTTP_ERR_EMPTY   (-5)  /* Stream EOF or empty HTTP response. */
#define HTTP_ERR_CANCELLED (-6) /* Esc during a stream operation. */

/* One blocking stream, shared with http_get. Requires timer interrupts.
   Connect returns 1 or a negative HTTP_ERR_*. Stream callbacks ignore ctx
   and return a positive byte count (possibly short) or a negative error.
   Call tcp_close even after failure; it preserves the error for inspection. */
int tcp_connect(IPV4_ADDR target,unsigned short port);
int tcp_read(void* ctx,unsigned char* data,size_t length);
int tcp_write(void* ctx,const unsigned char* data,size_t length);
void tcp_close(void);
int tcp_last_error(void); /* Negative stream error, or 0 if none. */

/* One foreground caller, timer interrupts enabled. Plain HTTP/1.0 only.
   Pass a bare hostname or IPv4 literal (port added automatically), and a
   visible ASCII path starting with '/'. Entire request <= HTTP_REQUEST_MAX.
   Reads through peer FIN even when clipped (3 s idle, 8 s overall deadline).
   Returns raw bytes copied including headers (any HTTP status), or a negative
   error above. With capacity >= 1, out is NUL terminated and empty on error. */
int http_get(IPV4_ADDR target,unsigned short port,char* host,char* path,
             char* out,unsigned int capacity);

/* After success, true iff response bytes beyond capacity-1 were discarded. */
int http_was_truncated(void);

#endif
