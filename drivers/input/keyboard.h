#ifndef KEYBOARD_H
#define KEYBOARD_H


void keyboard_init();


void keyboard_handler();

/* Call with interrupts disabled. Returns zero when there is no pending key. */
char keyboard_read(void);


#endif
