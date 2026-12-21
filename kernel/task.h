#ifndef TASK_H
#define TASK_H

int task_init(void);
int task_create(char* name,void (*entry)(void));
unsigned int* task_switch(unsigned int* frame);
unsigned int* task_syscall(unsigned int* frame);
unsigned int* task_user_fault(unsigned int vector,unsigned int error,unsigned int address);
void task_run_user(char* command);
int task_user_test(void);
void task_sleep(unsigned int ticks);
void task_print(void);
int task_spawn_counter(void);
int task_stop(unsigned int id);
/* Slots 0..7. Copy the name while locked; return 0 free, 1 kernel, 2 user. */
unsigned int task_snapshot(unsigned int id,char* name,unsigned int capacity,unsigned int* work);
int task_selftest(void);

#endif
