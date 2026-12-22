#include "workspace_ui.h"

#include "kernel/ai.h"
#include "kernel/lib/string.h"
#include "kernel/memory/paging.h"
#include "kernel/shell.h"
#include "kernel/task.h"

/* Immediate-execution pocket calculator. No floating point or compiler
   runtime division helpers in the kernel. */
static struct
{
    int left,value,op,entering;
    const char* error;
} calc;

static char* decimal(int value,char buf[12])
{
    unsigned int n = value<0 ? 0U-(unsigned int)value : (unsigned int)value;
    int i = 11;
    buf[i] = 0;
    do { buf[--i] = '0'+n%10; n /= 10; } while(n);
    if(value<0) buf[--i] = '-';
    return buf+i;
}

static void calculate(void)
{
    int a = calc.left, b = calc.value, overflow = 0;
    switch(calc.op)
    {
        case '+': overflow = __builtin_add_overflow(a,b,&calc.value); break;
        case '-': overflow = __builtin_sub_overflow(a,b,&calc.value); break;
        case '*': overflow = __builtin_mul_overflow(a,b,&calc.value); break;
        case '/': case '%':
            if(!b) calc.error = "Division by zero";
            else if(a==(-2147483647-1) && b==-1) overflow = 1;
            else calc.value = calc.op=='/' ? a/b : a%b;
            break;
    }
    if(overflow) calc.error = "Overflow";
}

void calculator_input(int key)
{
    int digit = key>='0' && key<='9';
    if(key=='c' || key=='C' || (calc.error && digit)) memset(&calc,0,sizeof(calc));
    if(calc.error) return;
    if(digit)
    {
        if(!calc.entering) calc.value = 0;
        int d = calc.value<0 ? '0'-key : key-'0';
        if(__builtin_mul_overflow(calc.value,10,&calc.value) ||
           __builtin_add_overflow(calc.value,d,&calc.value)) calc.error = "Overflow";
        calc.entering = 1;
    }
    else if(key=='\b' && calc.entering) calc.value /= 10;
    else if(key=='~')
    {
        if(__builtin_sub_overflow(0,calc.value,&calc.value)) calc.error = "Overflow";
        calc.entering = 1;
    }
    else if(key=='+' || key=='-' || key=='*' || key=='/' || key=='%' || key=='=' || key=='\n')
    {
        if(calc.entering) calculate();
        calc.left = calc.value;
        calc.op = key=='=' || key=='\n' ? 0 : key;
        calc.entering = 0;
    }
}

void calculator_draw(void)
{
    static const char keys[] = "c\b~/789*456-123+0%=";
    char buf[12];
    ui_box(16,50,312,74,INK);
    ui_text(28,58,"INT 32",FOG);
    if(calc.op)
    {
        char op[] = {(char)calc.op,0};
        char* left = decimal(calc.left,buf);
        ui_text(292-8*strlen(left),58,left,FOG);
        ui_text(304,58,op,GOLD);
    }
    if(calc.error) ui_large(28,82,calc.error,CORAL);
    else
    {
        char* value = decimal(calc.value,buf);
        ui_large(314-16*strlen(value),82,value,MINT);
    }
    for(int i=0;keys[i];i++)
    {
        int c = keys[i];
        char label[] = {(char)c,0};
        unsigned int color = c=='=' ? ui_accent : (i<3 ? GOLD : (c>='0' && c<='9' ? WHITE : MIST));
        ui_button(16+i%4*80,138+i/4*52,c=='=' ? 152 : 72,44,
                  c=='c' ? "C" : (c=='\b' ? "Back" : (c=='~' ? "+/-" : label)),color,c);
    }
    ui_text(18,400,"Enter =    % remainder    C clear",STEEL);
}

/* Snapshot live slots rather than retaining pointers into scheduler data.
   Recheck the selected identity before asking task_stop for permission. */
static struct
{
    int selected;
    unsigned int confirm;
    char name[32];
    const char* status;
} tasks;

void processes_open(void)
{
    tasks.selected = -1;
    tasks.confirm = 0;
    tasks.status = "Select a task by ID. Shell and monitor are protected.";
}

int processes_input(int key)
{
    unsigned int work;
    if(tasks.confirm)
    {
        if(key=='y' || key=='Y')
        {
            char name[32];
            int same = task_snapshot(tasks.selected,name,sizeof(name),&work)==tasks.confirm &&
                       !strcmp(name,tasks.name);
            tasks.status = same && task_stop(tasks.selected) ? "Task stopped." : "Task changed or protected.";
            tasks.selected = -1;
            tasks.confirm = 0;
        }
        else if(key=='n' || key=='N' || key==27) processes_open();
        return 1;
    }
    if(key==27) return 0;
    if(key>='0' && key<='7')
    {
        tasks.selected = key-'0';
        if(!task_snapshot(tasks.selected,tasks.name,sizeof(tasks.name),&work))
        {
            tasks.selected = -1;
            tasks.status = "Empty slot. Press A to start a counter.";
        }
        else tasks.status = tasks.selected<2 ? "Protected system task." : "Press S to request a stop.";
    }
    if(key=='s' || key=='S')
    {
        if(tasks.selected>=2)
            tasks.confirm = task_snapshot(tasks.selected,tasks.name,sizeof(tasks.name),&work);
        if(!tasks.confirm) tasks.status = "Select an active task in slots 2 to 7.";
    }
    if(key=='r' || key=='R') tasks.status = "Refreshed. Work counters update every second.";
    if(key=='a' || key=='A')
    {
        tasks.selected = task_spawn_counter();
        tasks.status = tasks.selected<0 ? "No free slot or memory." : "Counter started. Press S to request a stop.";
    }
    return 1;
}

void processes_draw(void)
{
    ui_box(18,50,524,30,NAVY);
    ui_text(30,57,"ID",MINT);
    ui_text(84,57,"Process",WHITE);
    ui_text(306,57,"Mode",WHITE);
    ui_text(488,57,"Work",WHITE);
    for(int i=0;i<8;i++)
    {
        char name[26];
        unsigned int work, type = task_snapshot(i,name,sizeof(name),&work);
        int y = 80+30*i, selected = i==tasks.selected;
        unsigned int color = selected ? WHITE : (type ? INK : STEEL);
        ui_box(18,y,524,30,selected ? ui_accent : (i%2 ? MIST : WHITE));
        ui_number(42,y+7,i,color);
        if(type)
        {
            ui_span(84,y+7,name,strlen(name),color);
            ui_text(306,y+7,type==1 ? "Kernel" : "User",color);
            ui_number(520,y+7,work,color);
        }
        else ui_text(84,y+7,"Free",color);
        if(!tasks.confirm) ui_hit(18,y,524,30,'0'+i);
    }
    if(tasks.confirm)
    {
        ui_text(22,331,"Stop selected task?",RED);
        ui_span(190,331,tasks.name,strlen(tasks.name),INK);
        ui_button(214,362,158,36,"N   Cancel",MIST,'n');
        ui_button(382,362,160,36,"Y   Stop",RED,'y');
    }
    else
    {
        ui_text(22,331,tasks.status,STEEL);
        ui_button(18,362,166,36,"R  刷新 Refresh",MIST,'r');
        ui_button(196,362,166,36,"A  Add counter",WHITE,'a');
        ui_button(374,362,168,36,"S  停止 Stop",ui_accent,tasks.selected>=2 ? 's' : 0);
    }
}

/* Reserve room for one full DiskFS text response as well as recent history.
   The mutable shell command never aliases the scrollback or recall buffer. */
enum { LOG_PAGES=18, LOG_CAP=LOG_PAGES*PAGE_SIZE, ROWS=16,
       OLDER=256, NEWER, CLEAR_LOG, ASK_AI };
static struct
{
    char line[128],last[128];
    char* log;
    int size,top,bottom,after,pending;
} term;

static int before(int limit)
{
    int starts[ROWS], n = 0;
    for(int i=0;i<limit;i=ui_row(term.log,i,80,0)) starts[n++%ROWS] = i;
    return n<=ROWS ? 0 : starts[n%ROWS];
}

void terminal_open(void)
{
    char* intro = "DavidyanOS  /  终端\nTry help, ai, cn, ps, dfs ls or run hello.\n";
    memset(&term,0,sizeof(term));
    term.log = vm_alloc(LOG_PAGES);
    if(!term.log) return;
    term.size = strlen(intro);
    memcpy(term.log,intro,term.size+1);
}

void terminal_close(void)
{
    shell_key_input(27);
    term.pending = 0;
    if(term.log) vm_free(term.log,LOG_PAGES);
    term.log = 0;
}

static void execute(void)
{
    int n = strlen(term.line);
    if(!n) return;
    if(term.size>6144)
    {
        int cut = term.size-6144;
        while(cut<term.size && term.log[cut-1]!='\n') cut++;
        term.size -= cut;
        for(int i=0;i<term.size;i++) term.log[i] = term.log[i+cut];
    }
    memcpy(term.last,term.line,n+1);
    term.log[term.size++] = '>';
    term.log[term.size++] = ' ';
    memcpy(term.log+term.size,term.line,n);
    term.size += n;
    term.log[term.size++] = '\n';
    term.log[term.size] = 0;
    shell_terminal(term.line,term.log+term.size,LOG_CAP-term.size-1);
    term.line[0] = 0;
    term.log[LOG_CAP-2] = 0;
    term.size += strlen(term.log+term.size);
    if(term.log[term.size-1]!='\n') term.log[term.size++] = '\n';
    term.log[term.size] = 0;
    term.top = term.bottom = before(term.size);
}

int terminal_run_pending(void)
{
    if(!term.pending) return 0;
    term.pending = 0;
    execute();
    return 1;
}

int terminal_input(int key)
{
    if(!term.log) return key!=27;
    if(shell_key_length()>=0)
    {
        /* No secret bytes enter line, last or log. Only log the local result. */
        char* status = key>0 && key<128 ? shell_key_input(key) : 0;
        if(status && term.size+strlen(status)+2<LOG_CAP)
        {
            memcpy(term.log+term.size,status,strlen(status));
            term.size += strlen(status);
            term.log[term.size++] = '\n';
            term.log[term.size] = 0;
            term.top = term.bottom = before(term.size);
        }
        return 1;
    }
    if(key==27) return 0;
    if(term.pending) return 1;
    int n = strlen(term.line);
    if(key==OLDER) term.top = before(term.top);
    else if(key==NEWER) term.top = term.after<term.bottom ? term.after : term.bottom;
    else if(key==CLEAR_LOG) term.top = term.bottom = term.size = term.log[0] = 0;
    else if(key==ASK_AI && !n) memcpy(term.line,"ai ",4);
    else if(key=='\n')
    {
        if(!strncmp(term.line,"ai ",3) || !strncmp(term.line,"https ",6)) term.pending = 1;
        else execute();
    }
    else if(key=='\t') memcpy(term.line,term.last,strlen(term.last)+1);
    else if(key=='\b' && n) term.line[n-1] = 0;
    else if(key>=' ' && key<='~' && n<127)
    {
        term.line[n] = (char)key;
        term.line[n+1] = 0;
    }
    return 1;
}

void terminal_draw(void)
{
    if(!term.log) { ui_text(32,72,"Not enough terminal memory",RED); return; }
    ui_box(16,50,668,340,INK);
    int at = term.top;
    for(int i=0;i<ROWS && at<term.size;i++)
    {
        int end, next = ui_row(term.log,at,80,&end);
        ui_span(30,60+18*i,term.log+at,end-at,term.log[at]=='>' ? MINT : PAPER);
        at = next;
    }
    term.after = at;
    int n = strlen(term.line), skip = n>76 ? n-76 : 0;
    ui_box(24,350,650,1,SLATE);
    if(shell_key_length()>=0)
    {
        ui_text(30,362,AI_NAME " key (hidden)",GOLD);
        ui_number(282,362,shell_key_length(),WHITE);
        ui_text(292,362,"characters",FOG);
        ui_button(352,400,166,34,"Esc  Cancel",WHITE,27);
        ui_button(526,400,158,34,"Enter  Set key",ui_accent,'\n');
        return;
    }
    if(term.pending)
    {
        ui_text(30,362,"Working...  Esc cancels the HTTPS connection.",GOLD);
        return;
    }
    ui_text(30,362,skip ? "<" : ">",MINT);
    ui_text(46,362,term.line+skip,WHITE);
    ui_box(46+(n-skip)*8,362,7,16,n==127 ? CORAL : GOLD);
    ui_button(16,400,104,34,"Page up",MIST,term.top ? OLDER : 0);
    ui_button(128,400,104,34,"Page down",MIST,term.top<term.bottom ? NEWER : 0);
    ui_button(240,400,80,34,"Clear",MIST,CLEAR_LOG);
    ui_button(328,400,104,34,"Tab Recall",WHITE,term.last[0] ? '\t' : 0);
    ui_button(440,400,124,34,AI_NAME,GOLD,n ? 0 : ASK_AI);
    ui_button(572,400,112,34,"Enter  Run",ui_accent,'\n');
}
