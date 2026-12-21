#include "kernel/task.h"
#include "kernel/arch/x86/interrupts.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/elf.h"
#include "kernel/fs/diskfs.h"
#include "kernel/console.h"
#include "kernel/arch/x86/gdt.h"
#include "kernel/lib/string.h"

#define TASKS 8
#define STACK_PAGES 4
#define JOB_TICKS (3*TIMER_FREQUENCY)
enum { FREE, READY, SLEEPING, REQUEST, EXITED };
_Static_assert(USER_FILE_MAX==DISKFS_DATA_MAX-1,"user and disk file limits");

typedef struct {
    char name[DISKFS_NAME_MAX];
    void (*entry)(void);
    void* stack;
    unsigned int *frame, wake;
    volatile unsigned int switches, work;
    volatile int state;
    USER_SPACE* space;
    int foreground;
    unsigned int parent, status, fault, error, address, written;
    char output[USER_OUTPUT+1];
    unsigned int sender, size;
    unsigned char message[USER_MESSAGE];
} TASK;

static TASK tasks[TASKS];
static volatile unsigned int current;
static unsigned int min_free;

/* The bootstrap task always remains runnable and handles the idle HLT. */
unsigned int* task_switch(unsigned int* frame)
{
    unsigned int now = timer_get_ticks();
    if(tasks[current].space) vm_user_leave();
    tasks[current].frame = frame;
    for(unsigned int i=1;i<=TASKS;i++)
    {
        unsigned int next = (current+i)%TASKS;
        TASK* t = &tasks[next];
        if(t->state==SLEEPING && (int)(now-t->wake)>=0) t->state = READY;
        if(t->state!=READY) continue;
        if(next!=current) t->switches++;
        current = next;
        if(t->space)
        {
            gdt_set_kernel_stack((unsigned int)t->stack+STACK_PAGES*PAGE_SIZE);
            vm_user_enter(t->space->pd);
        }
        return t->frame;
    }
    return frame;
}

void task_sleep(unsigned int ticks)
{
    unsigned int flags = irq_save();
    if(current && ticks)
    {
        tasks[current].wake = timer_get_ticks()+ticks;
        tasks[current].state = SLEEPING;
    }
    asm volatile("int $0x30" ::: "memory");
    irq_restore(flags);
}

static void task_entry(void)
{
    tasks[current].entry();
    asm volatile("cli" ::: "memory");
    tasks[current].state = EXITED;
    asm volatile("int $0x30" ::: "memory");
    __builtin_unreachable();
}

static void copy_name(char* dest,unsigned int capacity,char* name)
{
    if(!dest || !capacity) return;
    unsigned int n = strlen(name);
    if(n>=capacity) n = capacity-1;
    memcpy(dest,name,n);
    dest[n] = 0;
}

static int launch(char* name,void (*entry)(void),USER_SPACE* space,unsigned int ip,
                  int foreground,unsigned int parent)
{
    unsigned int* stack = vm_alloc(STACK_PAGES);
    if(!stack) return -1;
    /* PUSHAD + IRETD. A privilege transition also pops ESP and SS. */
    unsigned int* frame = stack+STACK_PAGES*PAGE_SIZE/sizeof(*stack)-(space ? 13 : 12);
    frame[8] = space ? ip : (unsigned int)task_entry;
    frame[9] = space ? USER_CS : 0x08;
    frame[10] = 0x202;
    if(space)
    {
        frame[11] = USER_ARGS-4; /* ABI return slot, _start never returns */
        frame[12] = USER_DS;
    }
    unsigned int flags = irq_save();
    for(int i=1;i<TASKS;i++)
    {
        if(tasks[i].state!=FREE) continue;
        tasks[i] = (TASK){ .entry=entry, .stack=stack, .frame=frame, .space=space,
                           .foreground=foreground, .parent=parent, .state=READY };
        copy_name(tasks[i].name,sizeof(tasks[i].name),name);
        irq_restore(flags);
        return i;
    }
    irq_restore(flags);
    vm_free(stack,STACK_PAGES);
    return -1;
}

int task_create(char* name,void (*entry)(void))
{
    return name && entry ? launch(name,entry,0,0,0,0) : -1;
}

static void reclaim(TASK* t)
{
    if(t->space) vm_user_destroy(t->space);
    vm_free(t->stack,STACK_PAGES);
    *t = (TASK){0};
}

static void monitor(void)
{
    for(;;)
    {
        unsigned int flags = irq_save();
        if(pmm_free_pages()<min_free) min_free = pmm_free_pages();
        for(int i=1;i<TASKS;i++)
            if(tasks[i].state==EXITED && !tasks[i].foreground) reclaim(&tasks[i]);
        tasks[current].work++;
        irq_restore(flags);
        task_sleep(TIMER_FREQUENCY);
    }
}

int task_init(void)
{
    gdt_init();
    /* No floating-point context switch: trap untrusted FPU/MMX/SSE use. */
    unsigned int cr0;
    asm volatile("mov %%cr0,%0" : "=r"(cr0));
    asm volatile("mov %0,%%cr0" :: "r"(cr0|8U) : "memory");
    copy_name(tasks[0].name,sizeof(tasks[0].name),"shell");
    tasks[0].state = READY;
    min_free = pmm_free_pages();
    return task_create("monitor",monitor)>0;
}

static void counter(void)
{
    /* No voluntary yield: the only way back to the shell is PIT preemption. */
    for(;;)
    {
        tasks[current].work++;
        asm volatile("hlt");
    }
}

int task_spawn_counter(void) { return task_create("counter",counter); }

int task_stop(unsigned int id)
{
    unsigned int flags = irq_save();
    int ok = id<TASKS && id!=current && !tasks[id].foreground &&
             (tasks[id].state==READY || tasks[id].state==SLEEPING) &&
             (tasks[id].entry==counter || tasks[id].space);
    if(ok) reclaim(&tasks[id]);
    irq_restore(flags);
    return ok;
}

unsigned int task_snapshot(unsigned int id,char* name,unsigned int capacity,unsigned int* work)
{
    unsigned int flags = irq_save();
    TASK* t = id<TASKS && tasks[id].state!=FREE ? &tasks[id] : 0;
    copy_name(name,capacity,t ? t->name : "");
    if(work) *work = t ? t->work : 0;
    unsigned int kind = !t ? 0 : t->space ? 2 : 1;
    irq_restore(flags);
    return kind;
}

void task_print(void)
{
    println("ID  name     ring  state    switches  work");
    for(unsigned int i=0;i<TASKS;i++)
    {
        unsigned int flags = irq_save();
        TASK t = tasks[i];
        irq_restore(flags);
        if(t.state==FREE) continue;
        print_uint(i); print("   "); print(t.name); print(t.space ? "   R3   " : "   R0   ");
        print(i==current ? "running" : t.state==SLEEPING ? "sleep" :
              t.state==REQUEST ? "waiting" : t.state==EXITED ? "exited" : "ready");
        print("   "); print_uint(t.switches); print("   "); print_uint(t.work); println("");
    }
    print("Minimum free frames sampled: "); print_uint(min_free); println("");
}

int task_selftest(void)
{
    unsigned int before = pmm_free_pages();
    int id = task_spawn_counter();
    if(id<0) return 0;
    unsigned int start = timer_get_ticks();
    while((tasks[id].switches<2 || tasks[id].work<2) && timer_get_ticks()-start<TIMER_FREQUENCY)
        asm volatile("hlt" ::: "memory");
    int ran = tasks[id].work>=2 && tasks[id].switches>=2;
    return task_stop(id) && ran && before==pmm_free_pages();
}

unsigned int* task_user_fault(unsigned int vector,unsigned int error,unsigned int address)
{
    TASK* t = &tasks[current];
    t->fault = vector+1;
    t->error = error;
    t->address = address;
    t->state = EXITED;
    return task_switch(0);
}

/* PUSHAD order: EDI, ESI, EBP, ESP, EBX, EDX, ECX, EAX, then EIP and CS. */
unsigned int* task_syscall(unsigned int* frame)
{
    TASK* t = &tasks[current];
    unsigned int call=frame[7], arg=frame[4], n=frame[6];
    frame[7] = call==SYS_ALLOC ? 0 : (unsigned int)-1;
    if(!t->space || frame[9]!=USER_CS) return frame;
    switch(call)
    {
        case SYS_EXIT:
            t->status = arg&255;
            t->state = EXITED;
            return task_switch(0);
        case SYS_PID: frame[7] = current; break;
        case SYS_TICKS: frame[7] = timer_get_ticks(); break;
        case SYS_SLEEP:
            if(arg>60*TIMER_FREQUENCY) break;
            t->work++;
            t->wake = timer_get_ticks()+arg;
            t->state = SLEEPING;
            frame[7] = 0;
            return task_switch(frame);
        case SYS_PARENT:
            if(t->foreground) frame[7] = t->parent;
            break;
        case SYS_WRITE:
        {
            if(!t->foreground) break;
            TASK* root = t->parent ? &tasks[t->parent] : t;
            if(n>USER_OUTPUT-root->written ||
               !vm_user_copy(t->space,arg,root->output+root->written,n,0)) break;
            root->written += n;
            frame[7] = n;
            break;
        }
        case SYS_ALLOC: case SYS_FREE: case SYS_READ_FILE: case SYS_WRITE_FILE:
        case SYS_SPAWN: case SYS_WAIT: case SYS_SEND: case SYS_RECV:
            if(!t->foreground) break;
            /* Park on the original ring-3 frame. No STI, nested scheduler or
               DiskFS access on a syscall stack. The shell completes the call. */
            frame[7] = call;
            t->state = REQUEST;
            return task_switch(frame);
    }
    return frame;
}

static int start_user(char* path,char* text,int foreground,unsigned int parent)
{
    unsigned char* image = vm_alloc(USER_FILE_MAX/PAGE_SIZE);
    if(image)
    {
        int size = diskfs_read_bytes(path,image,USER_FILE_MAX);
        USER_SPACE* space = size<0 ? 0 : vm_user_create(text);
        unsigned int ip;
        int result = space ? elf_load(space,image,size,&ip) : ELF_NO_MEMORY;
        vm_free(image,USER_FILE_MAX/PAGE_SIZE);
        if(size<0 || result==ELF_INVALID)
        {
            if(space) vm_user_destroy(space);
            if(!parent) { print(size<0 ? "Cannot read ELF: " : "Invalid ELF: "); println(path); }
            return -1;
        }
        if(result==ELF_OK)
        {
            char* base = path;
            for(char* p=path;*p;p++) if(*p=='/') base = p+1;
            char name[DISKFS_NAME_MAX];
            copy_name(name,sizeof(name),base);
            int len = strlen(name);
            if(len>4 && !strcmp(name+len-4,".elf")) name[len-4] = 0;
            int id = launch(name,0,space,ip,foreground,parent);
            if(id>0) return id;
        }
        if(space) vm_user_destroy(space);
    }
    if(!parent) println("No free task slot or memory");
    return -1;
}

static int file_request(TASK* t,char* grant,unsigned int path,unsigned int buffer,unsigned int n,int write)
{
    char name[DISKFS_PATH_MAX];
    if(n>USER_FILE_MAX || !vm_user_access(t->space,buffer,n,!write) ||
       !vm_user_string(t->space,path,name,sizeof(name))) return -1;
    if(write)
    {
        char canonical[DISKFS_PATH_MAX];
        if(t->parent || !grant || !*grant || !diskfs_resolve_path(name,canonical) ||
           strcmp(grant,canonical)) return -1;
    }
    unsigned int pages = n ? (n+PAGE_SIZE-1)/PAGE_SIZE : 1;
    void* data = vm_alloc(pages);
    if(!data) return -1;
    int result = -1;
    if(write)
    {
        if(vm_user_copy(t->space,buffer,data,n,0) && diskfs_write_bytes(grant,data,n))
            result = n;
    }
    else
    {
        int bytes = diskfs_read_bytes(name,data,n);
        if(bytes>=0 && (unsigned int)bytes<=n && vm_user_copy(t->space,buffer,data,bytes,1))
            result = bytes;
    }
    vm_free(data,pages);
    return result;
}

/* Only the waiting shell runs this code, on master CR3 with interrupts enabled.
   A REQUEST task cannot change its frame or mappings. A blocked wait/receive
   stays parked until the next pass. Only the job root can spawn direct children. */
static void service(unsigned int id,char* grant)
{
    TASK* t = &tasks[id];
    unsigned int* f = t->frame;
    unsigned int call=f[7], a=f[4], b=f[6], c=f[5];
    TASK* peer = a && a<TASKS && tasks[a].foreground ? &tasks[a] : 0;
    int result = -1;
    switch(call)
    {
        case SYS_ALLOC: result = vm_user_alloc(t->space,a); break;
        case SYS_FREE: result = vm_user_free(t->space,a); break;
        case SYS_READ_FILE: case SYS_WRITE_FILE:
            result = file_request(t,grant,a,b,c,call==SYS_WRITE_FILE);
            break;
        case SYS_SPAWN:
        {
            char path[DISKFS_PATH_MAX], text[USER_TEXT];
            if(!t->parent && vm_user_string(t->space,a,path,sizeof(path)) &&
               vm_user_string(t->space,b,text,sizeof(text))) result = start_user(path,text,1,id);
            break;
        }
        case SYS_WAIT:
        {
            if(!peer || peer->parent!=id) break;
            if(peer->state!=EXITED) return;
            result = peer->fault ? -2 : (int)peer->status;
            if(t->sender==a) t->sender = 0; /* No stale messages after PID reuse. */
            unsigned int flags = irq_save();
            reclaim(peer);
            irq_restore(flags);
            break;
        }
        case SYS_SEND: case SYS_RECV:
            if(!peer || (peer->parent!=id && t->parent!=a) || !c || c>USER_MESSAGE) break;
            if(call==SYS_SEND)
            {
                if(peer->state==EXITED || peer->sender ||
                   !vm_user_copy(t->space,b,peer->message,c,0)) break;
                peer->sender = id;
                peer->size = c;
                result = c;
            }
            else
            {
                if(!vm_user_access(t->space,b,c,1)) break;
                if(!t->sender && peer->state!=EXITED) return;
                if(t->sender!=a || t->size>c || !vm_user_copy(t->space,b,t->message,t->size,1)) break;
                result = t->size;
                t->sender = 0;
            }
            break;
    }
    unsigned int flags = irq_save();
    f[7] = result;
    t->state = READY;
    irq_restore(flags);
}

static int wait_user(int id,int expect_fault,char* grant)
{
    if(id<0) return 0;
    TASK* root = &tasks[id];
    unsigned int start = timer_get_ticks();
    while(root->state!=EXITED && timer_get_ticks()-start<JOB_TICKS)
    {
        for(int i=1;i<TASKS;i++)
        {
            if(root->state==EXITED || timer_get_ticks()-start>=JOB_TICKS) break;
            if(tasks[i].state==REQUEST && (i==id || tasks[i].parent==(unsigned int)id))
                service(i,grant);
        }
        if(root->state!=EXITED) asm volatile("hlt" ::: "memory");
    }
    /* A fault, timeout or early parent exit also cancels sleeping/blocked
       children. No foreground task or pending disk work outlives this call. */
    unsigned int flags = irq_save();
    TASK result = *root;
    for(int i=1;i<TASKS;i++)
        if(tasks[i].parent==(unsigned int)id) reclaim(&tasks[i]);
    reclaim(root);
    irq_restore(flags);

    if(result.written) println(result.output);
    if(result.state!=EXITED) { println("User program timed out"); return 0; }
    if(expect_fault) return result.fault==15 && (result.error&7)==5 && result.address==0x100000;
    if(result.fault)
    {
        print("User exception "); print_uint(result.fault-1); print(" at "); print_hex(result.address); println("");
    }
    return !result.fault && !result.status;
}

static int shell_context(void)
{
    unsigned int flags = irq_save();
    irq_restore(flags);
    return current==0 && (flags&0x200);
}

void task_run_user(char* command)
{
    if(!shell_context()) return;
    while(*command==' ') command++;
    char* text = command;
    int explicit = 0;
    while(*text && *text!=' ')
    {
        if(*text=='/') explicit = 1;
        text++;
    }
    if(*text) *text++ = 0;
    while(*text==' ') text++;
    char alias[DISKFS_PATH_MAX] = "/bin/";
    int n = strlen(command);
    if(!n || n>=DISKFS_PATH_MAX || strlen(text)>=(int)USER_TEXT)
    {
        println("Usage: run <name or ELF path> [text]");
        return;
    }
    char* path = command;
    if(!explicit && (n<4 || strcmp(command+n-4,".elf")))
    {
        if(n+4>=DISKFS_NAME_MAX) { println("Invalid program name"); return; }
        memcpy(alias+5,command,n);
        memcpy(alias+5+n,".elf",5);
        path = alias;
    }

    /* Grant one canonical write destination, never the managed app tree. A
       shell alias other than write cannot grant access through its text. */
    char grant[DISKFS_PATH_MAX] = {0};
    int write = !strcmp(path,"/bin/write.elf");
    if(!write && explicit && !strncmp(text,"+/",2)) { text++; write = 1; }
    if(write && *text)
    {
        char target[DISKFS_PATH_MAX];
        int len = 0;
        while(text[len] && text[len]!=' ') len++;
        if(len>=DISKFS_PATH_MAX) { println("Invalid write path"); return; }
        memcpy(target,text,len);
        target[len] = 0;
        if(!diskfs_resolve_path(target,grant) || !strcmp(grant,"/bin") || !strncmp(grant,"/bin/",5))
        {
            println("Write denied");
            return;
        }
    }
    int clock = !strcmp(path,"/bin/clock.elf");
    int id = start_user(path,text,!clock,0);
    if(id<0) return;
    if(clock) { print("Started Ring 3 clock task "); print_uint(id); println(""); }
    else if(!wait_user(id,0,grant)) println("User program stopped");
}

int task_user_test(void)
{
    if(!shell_context()) return 0;
    unsigned int before = pmm_free_pages();
    /* Like run, both fixtures live on DiskFS. Formatting removes them until
       the image builder provisions /bin again. There is no embedded fallback. */
    return wait_user(start_user("/bin/private.elf","",1,0),0,0) &&
           wait_user(start_user("/bin/fault.elf","",1,0),1,0) &&
           before==pmm_free_pages();
}
