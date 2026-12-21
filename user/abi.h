#ifndef USER_ABI_H
#define USER_ABI_H

#define USER_BASE  0x00400000U
#define USER_TOP   0x00800000U
#define USER_TEXT  128U
#define USER_ARGS  (USER_TOP-USER_TEXT)
#define USER_OUTPUT 512U
#define USER_MESSAGE 128U
#define USER_FILE_MAX 65536U

/* int 0x80: EAX = call/result, EBX/ECX/EDX = arguments. Negative on error
   except ALLOC (null). The stack ends in a writable NUL-terminated argument
   string at USER_ARGS. Background tasks can only exit, query PID/ticks or sleep. */
enum {
    SYS_EXIT, SYS_WRITE, SYS_PID, SYS_SLEEP, SYS_TICKS,
    SYS_READ_FILE, SYS_WRITE_FILE, /* path, buffer, capacity/length -> byte count */
    SYS_ALLOC, SYS_FREE,           /* bytes -> zeroed pages; exact base -> 0 */
    SYS_SPAWN, SYS_WAIT,           /* path, text -> child PID; PID -> 0..255 or -2 on fault */
    SYS_PARENT,
    SYS_SEND, SYS_RECV             /* peer PID, buffer, length/capacity -> byte count */
};

#endif
