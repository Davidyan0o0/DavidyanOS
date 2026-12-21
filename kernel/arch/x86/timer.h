#ifndef TIMER_H
#define TIMER_H

#define TIMER_FREQUENCY 100U


void timer_init();

void timer_handler();

unsigned int timer_get_ticks();

unsigned int timer_get_seconds();


#endif
