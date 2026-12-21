#ifndef MOUSE_H
#define MOUSE_H

#define MOUSE_LEFT 1

typedef struct
{
    int x,y;
    unsigned int buttons;
} MOUSE_STATE;

int mouse_init(void);
void mouse_handler(void);

/* Change bounds, drop stale events and return the new center atomically.
   mouse_center restores the legacy VGA bounds. Both return device status. */
int mouse_set_range(int width,int height,MOUSE_STATE* state);
int mouse_center(MOUSE_STATE* state);
int mouse_read(MOUSE_STATE* state);

#endif
