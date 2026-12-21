#include "desktop.h"

#include "drivers/input/mouse.h"
#include "drivers/video/vga.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/fs/diskfs.h"
#include "kernel/fs/ramfs.h"
#include "kernel/lib/string.h"
#include "kernel/memory/paging.h"

#define WIDTH VGA_GRAPHICS_WIDTH
#define HEIGHT VGA_GRAPHICS_HEIGHT
#define FRAME_PAGES ((WIDTH*HEIGHT+PAGE_SIZE-1)/PAGE_SIZE)
#define BAR_Y 178
#define TITLE_H 17
#define TASK_X(i) (94+68*(i))
#define ROWS 6
#define ROW_H 12
#define LIST_Y 20
#define FOOT_Y 96
#define SWITCH_X 80
#define SWITCH_W 58
#define DISK_ROWS 5
#define DISK_Y 32
#define TEXT_COLS 24
#define TEXT_ROWS 5
#define TEXT_Y 34
#define TEXT_PAGES ((DISKFS_DATA_MAX+PAGE_SIZE-1)/PAGE_SIZE)

enum { SYSTEM, FILES };
typedef struct
{
    int x,y,w,h,visible;
} WINDOW;

static unsigned char* frame;
static WINDOW windows[2];
static int front,drag,grab_x,grab_y;
static int page,preview,mouse_online;
static unsigned int seconds;
static MOUSE_STATE pointer;

enum { RAM_FILES, DISK_FILES, DISK_PREVIEW, NAMING, EDITING };
static struct
{
    int view,page,count;
    char dir[DISKFS_PATH_MAX],path[DISKFS_PATH_MAX],name[DISKFS_NAME_MAX];
    DISKFS_ENTRY* items[DISKFS_MAX_FILES];
    char* data;
    int size,caret,top,after;
    int creating,dirty,confirm,saved;
    const char* error;
} disk;

/* The PPM viewer uses 16..231. Leave its cube and the text DAC entries alone. */
enum {
    INK=232, NIGHT, SLATE, STEEL, FOG, MIST, PAPER, WHITE,
    PETROL, TEAL, MINT, BLUE, IRIS, MAUVE, ROSE, PEACH,
    GOLD, CREAM, CORAL, RUST, INDIGO, WATER, SKY, VIOLET
};
static const unsigned char palette[][3] = {
    {14,18,39},  {23,31,55},  {43,56,86},  {71,92,124},
    {163,188,208},{218,231,234},{249,249,237},{255,255,255},
    {8,96,112},  {25,176,172},{103,250,205},{54,82,180},
    {107,106,188},{167,108,175},{226,123,154},{255,163,124},
    {255,204,98},{255,241,180},{242,94,90},{151,65,76},
    {50,56,108}, {56,95,151}, {106,160,204},{80,67,143}
};

/* Printable ASCII, five pixels across, most significant pixel on the left. */
static const unsigned char font[][7] = {
    {0,0,0,0,0,0,0},      {4,4,4,4,4,0,4},      {10,10,10,0,0,0,0},     {10,10,31,10,31,10,10},
    {4,15,20,14,5,30,4},   {24,25,2,4,8,19,3},   {12,18,20,8,21,18,13},  {4,4,8,0,0,0,0},
    {2,4,8,8,8,4,2},      {8,4,2,2,2,4,8},      {0,4,21,14,21,4,0},     {0,4,4,31,4,4,0},
    {0,0,0,0,0,4,8},      {0,0,0,31,0,0,0},     {0,0,0,0,0,0,4},       {0,1,2,4,8,16,0},
    /* 0 */
    {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},   {14,17,1,2,4,8,31},    {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},   {31,16,16,30,1,1,30}, {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14},{14,17,17,15,1,1,14},{0,0,4,0,0,4,0},      {0,0,4,0,0,4,8},
    {2,4,8,16,8,4,2},     {0,0,31,0,31,0,0},    {8,4,2,1,2,4,8},       {14,17,1,2,4,0,4},
    /* @ */
    {14,17,23,21,23,16,14},{14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{15,16,16,16,16,16,15},
    {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{15,16,16,23,17,17,15},
    {17,17,17,31,17,17,17},{14,4,4,4,4,4,14},    {7,2,2,2,2,18,12},     {17,18,20,24,20,18,17},
    {16,16,16,16,16,16,31},{17,27,21,21,17,17,17},{17,25,21,21,19,17,17},{14,17,17,17,17,17,14},
    /* P */
    {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},
    {31,4,4,4,4,4,4},     {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},
    {17,17,10,4,10,17,17},{17,17,10,4,4,4,4},   {31,1,2,4,8,16,31},    {14,8,8,8,8,8,14},
    {0,16,8,4,2,1,0},     {14,2,2,2,2,2,14},     {4,10,17,0,0,0,0},     {0,0,0,0,0,0,31},
    /* ` */
    {8,4,2,0,0,0,0},      {0,0,14,1,15,17,15},   {16,16,30,17,17,17,30},{0,0,15,16,16,16,15},
    {1,1,15,17,17,17,15}, {0,0,14,17,31,16,14},  {6,9,8,28,8,8,8},      {0,15,17,17,15,1,14},
    {16,16,30,17,17,17,17},{4,0,12,4,4,4,14},    {2,0,6,2,2,18,12},     {16,16,18,20,24,20,18},
    {12,4,4,4,4,4,14},    {0,0,26,21,21,21,21},  {0,0,30,17,17,17,17},  {0,0,14,17,17,17,14},
    /* p */
    {0,30,17,17,30,16,16},{0,15,17,17,15,1,1},   {0,0,22,25,16,16,16},  {0,0,15,16,14,1,30},
    {8,8,28,8,8,9,6},     {0,0,17,17,17,17,15},  {0,0,17,17,17,10,4},   {0,0,17,17,21,21,10},
    {0,0,17,10,4,10,17},  {0,17,17,17,15,1,14},  {0,0,31,2,4,8,31},     {3,4,4,8,4,4,3},
    {4,4,4,4,4,4,4},      {24,4,4,2,4,4,24},     {0,0,0,9,22,0,0}
};

static void box(int x,int y,int w,int h,int color)
{
    if(x<0) { w+=x; x=0; }
    if(y<0) { h+=y; y=0; }
    if(x+w>WIDTH) w = WIDTH-x;
    if(y+h>HEIGHT) h = HEIGHT-y;
    if(w<=0) return;
    for(int i=0;i<h;i++) memset(frame+(y+i)*WIDTH+x,color,w);
}

static void glyph(int x,int y,char c,int color,int scale)
{
    if(c<' ' || c>'~') c = '?';
    for(int i=0;i<7;i++)
        for(int j=0;j<5;j++)
            if(font[c-' '][i]&(16>>j)) box(x+j*scale,y+i*scale,scale,scale,color);
}

static void text(int x,int y,const char* s,int color)
{
    for(;*s;s++,x+=6) glyph(x,y,*s,color,1);
}

static void number(int right,int y,unsigned int n,int color)
{
    do
    {
        right -= 6;
        glyph(right,y,'0'+n%10,color,1);
        n /= 10;
    } while(n);
}

/* Sunset over a mountain lake. Interpolate ridgelines at 16-pixel intervals. */
static void wallpaper(void)
{
    static const unsigned char ridge[][21] = {
        {56,79,73,89,82,58,66,54,72,67,50,62,39,53,72,65,74,50,58,32,41},
        {79,90,86,95,104,96,99,77,82,69,80,87,69,78,92,97,90,81,84,72,61}
    };
    box(0,0,WIDTH,12,VIOLET);
    box(0,12,WIDTH,16,IRIS);
    box(0,28,WIDTH,16,MAUVE);
    box(0,44,WIDTH,21,ROSE);
    box(0,65,WIDTH,47,PEACH);
    for(int i=1;i<=27;i++)
    {
        int x = i*137%WIDTH, y = i*i%37;
        box(x,y,1,1,CREAM);
        if(i%6==0)
        {
            box(x-1,y,3,1,CREAM);
            box(x,y-1,1,3,CREAM);
        }
    }
    for(int y=-19;y<=19;y++)
    {
        int r = 19;
        while(r*r+y*y>19*19) r--;
        if(y<5 || y%4) box(244-r,33+y,2*r+1,1,y<0 ? CREAM : GOLD);
    }
    box(164,32,44,2,ROSE);
    box(196,35,34,1,PEACH);
    box(264,22,26,2,ROSE);
    box(275,20,10,2,ROSE);
    for(int layer=0;layer<2;layer++)
    {
        for(int x=0;x<WIDTH;x++)
        {
            int a = ridge[layer][x/16], b = ridge[layer][x/16+1];
            int top = a+(b-a)*(x%16)/16;
            for(int y=top;y<112;y++)
                frame[y*WIDTH+x] = layer ? INDIGO : (b<a ? VIOLET : IRIS);
        }
    }
    box(0,112,WIDTH,24,SKY);
    box(0,136,WIDTH,22,WATER);
    box(0,158,WIDTH,20,INDIGO);
    for(int i=0;i<140;i++)
    {
        int x = i*139%WIDTH, y = 112+i*i%66;
        int light = (x>224 && x<262) ? GOLD : (y<145 ? FOG : SKY);
        box(x,y,2+i%10,1,i%3 ? WATER : light);
    }
    /* Sloop and its reflection. */
    box(75,132,1,24,INK);
    box(76,132,6,3,CORAL);
    for(int i=0;i<17;i++)
    {
        box(73-i/2,136+i,1+i/2,1,CREAM);
        box(77,140+i,1+i/2,1,PEACH);
    }
    for(int i=0;i<4;i++) box(61+i,155+i,30-2*i,1,INK);
    box(63,160,24,1,TEAL);
    box(72,163,14,1,SKY);
    box(70,166,9,1,WATER);
}

static void icon(int app,int x,int y)
{
    if(app==SYSTEM)
    {
        box(x,y,12,8,INK);
        box(x+1,y+1,10,6,MINT);
        box(x+2,y+2,8,4,PETROL);
        box(x+4,y+8,4,1,MINT);
        box(x+2,y+9,8,1,MINT);
    }
    else
    {
        box(x,y,6,3,RUST);
        box(x,y+1,12,9,RUST);
        box(x+1,y+1,4,2,PEACH);
        box(x+1,y+2,10,7,GOLD);
        box(x+1,y+4,10,1,CREAM);
    }
}

static void system_panel(int x,int y)
{
    unsigned int count = ramfs_count(), time = seconds%86400;
    text(x+12,y+24,"UPTIME",FOG);
    if(seconds>=86400)
    {
        number(x+90,y+24,seconds/86400,MINT);
        text(x+92,y+24,seconds<172800 ? "day" : "days",FOG);
    }
    for(int i=2;i>=0;i--)
    {
        int dx = x+12+36*i;
        glyph(dx,y+36,'0'+(time/10)%6,MINT,2);
        glyph(dx+12,y+36,'0'+time%10,MINT,2);
        if(i) glyph(dx-12,y+36,':',TEAL,2);
        time /= 60;
    }
    box(x+12,y+55,126,1,SLATE);
    text(x+12,y+61,"VGA",FOG);
    text(x+64,y+61,"320x200",WHITE);
    text(x+12,y+73,"PS/2",FOG);
    text(x+64,y+73,mouse_online ? "Online" : "Offline",mouse_online ? MINT : PEACH);
    text(x+12,y+85,"RAMFS",FOG);
    number(x+76,y+85,count,WHITE);
    text(x+77,y+85,"/16 slots",FOG);
    for(unsigned int i=0;i<RAMFS_FILE_MAX;i++)
        box(x+12+7*i,y+98,6,5,i<count ? TEAL : SLATE);
}

static void button(int x,int y,int width,char* label,int enabled)
{
    box(x,y,width,13,enabled ? BLUE : FOG);
    text(x+width/2-3*strlen(label),y+3,label,enabled ? WHITE : STEEL);
}

static void file_icon(int x,int y,int directory)
{
    if(directory) icon(FILES,x,y);
    else
    {
        box(x+2,y,8,10,STEEL);
        box(x+3,y+1,6,8,WHITE);
        box(x+4,y+3,4,1,SKY);
        box(x+4,y+5,4,1,SKY);
    }
}

static void file_preview(int x,int y,RAMFS_NODE* node)
{
    char data[4*23+1];
    text(x+10,y+24,node->name,BLUE);
    box(x+10,y+47,140,1,FOG);
    if(node->directory)
    {
        int len = strlen(node->name), row = 0;
        text(x+10,y+37,"RAMFS directory",STEEL);
        for(unsigned int i=0;i<ramfs_count() && row<4;i++)
        {
            char* name = ramfs_get(i)->name;
            if(!strncmp(name,node->name,len) && name[len]=='/')
                text(x+10,y+52+10*row++,name+len+1,NIGHT);
        }
        if(!row) text(x+10,y+52,"No child paths",STEEL);
    }
    else
    {
        text(x+10,y+37,"Size",STEEL);
        number(x+69,y+37,node->size,STEEL);
        text(x+73,y+37,"bytes",STEEL);
        if(ramfs_read(node->name,data,sizeof(data)))
        {
            char* line = data;
            for(int row=0;row<4 && *line;row++)
            {
                int len = 0, space = 0;
                while(len<23 && line[len] && line[len]!='\n' && line[len]!='\r')
                {
                    if(line[len]==' ') space = len;
                    len++;
                }
                if(len==23 && line[len]>' ' && space) len = space;
                for(int i=0;i<len;i++) glyph(x+10+6*i,y+52+10*row,line[i],NIGHT,1);
                line += len;
                if(*line=='\r') line++;
                if(*line=='\n' || *line==' ') line++;
            }
        }
    }
    button(x+7,y+FOOT_Y,52,"< Back",1);
}

static void ram_panel(int x,int y)
{
    int count = ramfs_count();
    RAMFS_NODE* selected = preview>=0 ? ramfs_get(preview) : 0;
    if(selected)
    {
        file_preview(x,y,selected);
        return;
    }
    if(!count) text(x+12,y+30,"RAMFS empty",STEEL);
    for(int i=0;i<ROWS && page*ROWS+i<count;i++)
    {
        RAMFS_NODE* node = ramfs_get(page*ROWS+i);
        int top = y+LIST_Y+i*ROW_H;
        if(i&1) box(x+5,top,150,ROW_H,MIST);
        file_icon(x+8,top+1,node->directory);
        if(node->directory) text(x+128,top+3,"DIR",PETROL);
        else
        {
            int kb = node->size>=1024;
            number(x+143,top+3,kb ? node->size/1024 : node->size,STEEL);
            glyph(x+144,top+3,kb ? 'K' : 'B',STEEL,1);
        }
        for(int j=0;j<15 && node->name[j];j++)
            glyph(x+24+6*j,top+3,j==14 && node->name[15] ? '~' : node->name[j],INK,1);
    }
    button(x+7,y+FOOT_Y,26,"<",page>0);
    button(x+127,y+FOOT_Y,26,">",(page+1)*ROWS<count);
    text(x+55,y+FOOT_Y+3,"Page",STEEL);
    number(x+91,y+FOOT_Y+3,page+1,NIGHT);
    glyph(x+92,y+FOOT_Y+3,'/',STEEL,1);
    number(x+105,y+FOOT_Y+3,count ? (count+ROWS-1)/ROWS : 1,NIGHT);
}

/* Only enumeration needs the global cwd. Borrow it synchronously and put it
   back before returning, even on failed navigation. File I/O uses absolute
   paths, so a metadata error that unmounts DiskFS cannot strand the shell. */
static int disk_folder(char* child)
{
    char original[DISKFS_PATH_MAX];
    if(!diskfs_mounted()) return 0;
    memcpy(original,diskfs_cwd(),strlen(diskfs_cwd())+1);
    int ok = (!disk.dir[0] || diskfs_chdir(disk.dir)) && (!child || diskfs_chdir(child));
    if(ok)
    {
        memcpy(disk.dir,diskfs_cwd(),strlen(diskfs_cwd())+1);
        disk.count = diskfs_count();
        for(int i=0;i<disk.count;i++) disk.items[i] = diskfs_get(i);
        if(child) disk.page = 0;
    }
    if(strcmp(diskfs_cwd(),original)) diskfs_chdir(original);
    disk.error = ok ? 0 : "Cannot open folder";
    return ok;
}

/* A page is a range of byte offsets. Keep hard breaks (including CRLF) in
   the buffer and wrap only on screen. The final row includes the EOF caret. */
static int text_row(int start,int* width)
{
    int end = start;
    while(end<start+TEXT_COLS && end<disk.size && disk.data[end]!='\n' && disk.data[end]!='\r') end++;
    if(width) *width = end-start;
    if(disk.data[end]=='\r') return end+1+(disk.data[end+1]=='\n');
    if(disk.data[end]=='\n' || end==disk.size) return end+1;
    return end;
}

static void text_page(int offset)
{
    if(offset<0 || offset>disk.size) return;
    int pos = 0;
    do
    {
        disk.top = pos;
        for(int i=0;i<TEXT_ROWS && pos<=disk.size;i++) pos = text_row(pos,0);
    } while(pos<=offset);
    disk.after = pos;
}

static void disk_status(int x,int y)
{
    if(disk.error)
    {
        box(x+5,y,150,11,RUST);
        text(x+8,y+2,disk.error,WHITE);
    }
    else if(disk.view==DISK_FILES)
    {
        char* path = disk.dir;
        int len = strlen(path);
        if(len>TEXT_COLS)
        {
            glyph(x+8,y+2,'~',STEEL,1);
            x += 6;
            path += len-TEXT_COLS+1;
        }
        text(x+8,y+2,path,PETROL);
    }
    else if(disk.view!=NAMING)
    {
        if(disk.saved)
        {
            box(x+5,y,42,11,PETROL);
            text(x+11,y+2,"Saved",WHITE);
        }
        else text(x+8,y+2,disk.view==EDITING ? "Enter: line" : "Preview",STEEL);
        number(x+116,y+2,disk.size,STEEL);
        text(x+121,y+2,"bytes",STEEL);
    }
}

static void disk_panel(int x,int y)
{
    int foot = y+FOOT_Y;
    if(disk.confirm)
    {
        box(x+5,y+25,150,17,RUST);
        text(x+32,y+30,"Discard changes?",WHITE);
        text(x+8,y+53,disk.name,NIGHT);
        text(x+8,y+73,"Esc keeps your draft",STEEL);
        button(x+7,foot,52,"N Keep",1);
        button(x+87,foot,66,"Y Discard",1);
        return;
    }
    if(disk.view==DISK_FILES)
    {
        if(!diskfs_mounted())
        {
            text(x+12,y+32,"DiskFS not mounted",RUST);
            text(x+12,y+50,"Check disk in shell",STEEL);
            return;
        }
        disk_status(x,y+20);
        if(!disk.count) text(x+10,y+48,"Empty folder",STEEL);
        for(int i=0;i<DISK_ROWS && disk.page*DISK_ROWS+i<disk.count;i++)
        {
            DISKFS_ENTRY* item = disk.items[disk.page*DISK_ROWS+i];
            int top = y+DISK_Y+i*ROW_H;
            if(i&1) box(x+5,top,150,ROW_H,MIST);
            file_icon(x+6,top+1,item->directory);
            text(x+20,top+3,item->name,INK);
        }
        int pages = disk.count ? (disk.count+DISK_ROWS-1)/DISK_ROWS : 1;
        button(x+7,foot,26,"Up",disk.dir[1]!=0);
        button(x+37,foot,41,"+ New",1);
        button(x+82,foot,17,"<",disk.page>0);
        number(x+114,foot+3,disk.page+1,NIGHT);
        glyph(x+115,foot+3,'/',STEEL,1);
        number(x+133,foot+3,pages,NIGHT);
        button(x+136,foot,17,">",disk.page+1<pages);
        return;
    }
    if(disk.view==NAMING)
    {
        text(x+8,y+25,"New text file",PETROL);
        box(x+5,y+39,150,15,STEEL);
        box(x+6,y+40,148,13,WHITE);
        text(x+9,y+43,disk.name,NIGHT);
        box(x+9+6*strlen(disk.name),y+42,1,9,BLUE);
        text(x+8,y+62,"1-23 chars, no space",STEEL);
        text(x+8,y+72,"or / in name",STEEL);
        button(x+101,foot,52,"Enter >",1);
    }
    else
    {
        int editing = disk.view==EDITING, pos = disk.top;
        text(x+8,y+22,disk.name,PETROL);
        box(x+5,y+TEXT_Y-2,150,10*TEXT_ROWS,editing ? WHITE : MIST);
        for(int row=0;row<TEXT_ROWS && pos<=disk.size;row++)
        {
            int width, next = text_row(pos,&width), top = y+TEXT_Y+10*row;
            for(int i=0;i<width;i++)
                if(disk.data[pos+i]!='\t') glyph(x+8+6*i,top,disk.data[pos+i],NIGHT,1);
            if(editing && pos<=disk.caret && disk.caret<next)
                box(x+7+6*(disk.caret-pos),top-1,1,9,BLUE);
            pos = next;
        }
        button(x+62,foot,16,"<",disk.top>0);
        button(x+82,foot,16,">",disk.after<=disk.size);
        button(x+101,foot,52,editing ? "Tab Save" : "Edit",1);
    }
    disk_status(x,y+82);
    button(x+7,foot,52,disk.view==DISK_PREVIEW ? "< Back" : "Cancel",1);
}

static void paint_window(int app)
{
    WINDOW* win = &windows[app];
    if(!win->visible) return;
    int x=win->x, y=win->y, w=win->w, h=win->h;
    int active = app==front;
    box(x+3,y+3,w,h,INK);
    box(x,y,w,h,INK);
    box(x+1,y+1,w-2,h-2,active ? WHITE : FOG);
    box(x+2,y+2,w-4,h-4,app==SYSTEM ? NIGHT : PAPER);
    box(x+2,y+2,w-4,TITLE_H-2,active ? BLUE : SLATE);
    icon(app,x+6,y+4);
    if(app==SYSTEM)
    {
        text(x+23,y+6,"System",WHITE);
        for(int i=0;i<3;i++) box(x+73,y+6+3*i,w-95,1,active ? SKY : STEEL);
    }
    else
    {
        int modal = disk.view>=NAMING;
        const char* title = disk.view==RAM_FILES ? (preview<0 ? "RAMFS" : "Preview") : "DiskFS";
        text(x+23,y+6,title,WHITE);
        box(x+SWITCH_X,y+3,SWITCH_W,13,modal ? PETROL : GOLD);
        if(modal) text(x+87,y+6,disk.dirty ? "Unsaved" : "Editing",WHITE);
        else text(x+86,y+6,disk.view==RAM_FILES ? "DiskFS >" : "< RAMFS",INK);
    }
    box(x+w-16,y+4,11,11,active ? PEACH : FOG);
    glyph(x+w-13,y+6,'X',INK,1);
    if(app==SYSTEM) system_panel(x,y);
    else if(disk.view==RAM_FILES) ram_panel(x,y);
    else disk_panel(x,y);
}

static void taskbar(void)
{
    box(0,BAR_Y,WIDTH,HEIGHT-BAR_Y,NIGHT);
    box(0,BAR_Y,WIDTH,1,FOG);
    for(int i=0;i<4;i++) box(8+2*i,184+3*i,14-2*i,2,i<2 ? GOLD : CORAL);
    text(26,186,"DavidyanOS",WHITE);
    for(int i=0;i<2;i++)
    {
        int x = TASK_X(i), open = windows[i].visible;
        box(x,182,64,15,!open ? INK : (front==i ? BLUE : SLATE));
        if(open) box(x,195,64,2,front==i ? MINT : STEEL);
        icon(i,x+5,184);
        text(x+22,186,i==SYSTEM ? "System" : "Files",open ? WHITE : FOG);
    }
    text(245,186,disk.confirm ? "Esc: keep" : (disk.view>=NAMING ? "Esc: cancel" : "Esc: shell"),FOG);
}

/* The back buffer never includes the cursor. Motion alone costs just the
   old/new arrow pixels, even when crossing a title, shadow or screen edge. */
static void cursor(MOUSE_STATE pos,int erase)
{
    static const char shape[][11] = {
        "#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#",
        "#......#", "#.......#", "#....#####", "#..#.#", "#.# #.#",
        "##  #.#", "     ##"
    };
    int fill = pos.buttons&MOUSE_LEFT ? GOLD : WHITE;
    for(int i=0;i<14 && pos.y+i<HEIGHT;i++)
        for(int j=0;shape[i][j] && pos.x+j<WIDTH;j++)
        {
            int x = pos.x+j, y = pos.y+i;
            if(shape[i][j]==' ') continue;
            int color = shape[i][j]=='#' ? INK : fill;
            vga_put_pixel(x,y,erase ? frame[y*WIDTH+x] : color);
        }
}

static void repaint(void)
{
    wallpaper();
    paint_window(1-front);
    paint_window(front);
    taskbar();
    vga_present(frame);
    cursor(pointer,0);
}

static int file_buffer(void)
{
    if(!disk.data) disk.data = vm_alloc(TEXT_PAGES);
    disk.error = disk.data ? 0 : "No editor memory";
    return disk.data!=0;
}

static int file_path(void)
{
    int dir = strlen(disk.dir), len = strlen(disk.name);
    if(dir==1) dir = 0;
    if(dir+1+len>=DISKFS_PATH_MAX)
    {
        disk.error = "Path too long";
        return 0;
    }
    memcpy(disk.path,disk.dir,dir);
    disk.path[dir] = '/';
    memcpy(disk.path+dir+1,disk.name,len+1);
    return 1;
}

static void disk_open_item(int index)
{
    if(index>=disk.count) return;
    DISKFS_ENTRY* item = disk.items[index];
    if(item->directory)
    {
        disk_folder(item->name);
        return;
    }
    memcpy(disk.name,item->name,sizeof(disk.name));
    if(!file_buffer() || !file_path()) return;
    if(!diskfs_read(disk.path,disk.data,DISKFS_DATA_MAX))
    {
        disk.error = "Disk read failed";
        return;
    }
    disk.size = item->size;
    for(int i=0;i<disk.size;i++)
    {
        char c = disk.data[i];
        if((c<' ' || c>'~') && c!='\n' && c!='\r' && c!='\t')
        {
            disk.error = "Not an ASCII text file";
            return;
        }
    }
    disk.view = DISK_PREVIEW;
    disk.saved = 0;
    text_page(0);
}

/* A capacity of one probes just the metadata. Only NOT_FOUND permits a
   new file, both when accepting its name and immediately before writing. */
static int name_available(void)
{
    char probe;
    if(!diskfs_read(disk.path,&probe,1) && diskfs_last_error()==DISKFS_ERROR_NOT_FOUND) return 1;
    disk.error = diskfs_mounted() ? "Name already exists" : "DiskFS not mounted";
    return 0;
}

static void name_key(char c)
{
    int len = strlen(disk.name);
    if(c=='\n')
    {
        if(disk.error) return;
        if(!len || !strcmp(disk.name,".") || !strcmp(disk.name,".."))
        {
            disk.error = "Invalid file name";
            return;
        }
        for(int i=0;i<len;i++)
            if(disk.name[i]=='/' || disk.name[i]==' ')
            {
                disk.error = "Invalid file name";
                return;
            }
        if(!file_path() || !name_available()) return;
        disk.view = EDITING;
        disk.creating = disk.dirty = 1;
        disk.caret = disk.size = disk.saved = 0;
        disk.data[0] = 0;
        text_page(0);
        return;
    }
    if(c=='\b' && len) len--;
    else if(c>=' ' && c<='~')
    {
        if(len==DISKFS_NAME_MAX-1)
        {
            disk.error = "23 max; use Backspace";
            return;
        }
        disk.name[len++] = c;
    }
    else return;
    disk.name[len] = 0;
    disk.dirty = len!=0;
    disk.error = 0;
}

static void disk_save(void)
{
    if(!disk.dirty)
    {
        disk.view = DISK_PREVIEW;
        disk.error = 0;
        return;
    }
    if(disk.creating && !name_available()) return;
    if(!diskfs_write(disk.path,disk.data))
    {
        switch(diskfs_last_error())
        {
            case DISKFS_ERROR_NO_SPACE: disk.error = "No free file slots"; break;
            case DISKFS_ERROR_SUPER_WRITE: disk.error = "Metadata write failed"; break;
            case DISKFS_ERROR_NOT_MOUNTED: disk.error = "DiskFS not mounted"; break;
            default: disk.error = "Disk write failed"; break;
        }
        return;
    }
    if(disk.creating && disk_folder(0))
        for(int i=0;i<disk.count;i++)
            if(!strcmp(disk.items[i]->name,disk.name)) disk.page = i/DISK_ROWS;
    disk.view = DISK_PREVIEW;
    disk.saved = 1;
    disk.creating = disk.dirty = 0;
    disk.error = 0;
}

static void edit_key(char c)
{
    if(c=='\t')
    {
        disk_save();
        return;
    }
    if(c=='\b' && disk.caret)
    {
        int start = disk.caret-1;
        if(start && disk.data[start]=='\n' && disk.data[start-1]=='\r') start--;
        int removed = disk.caret-start;
        for(int i=disk.caret;i<=disk.size;i++) disk.data[i-removed] = disk.data[i];
        disk.size -= removed;
        disk.caret = start;
    }
    else if((c>=' ' && c<='~') || c=='\n')
    {
        if(disk.size==DISKFS_DATA_MAX-1)
        {
            disk.error = "File full (64 KiB)";
            return;
        }
        for(int i=disk.size;i>=disk.caret;i--) disk.data[i+1] = disk.data[i];
        disk.data[disk.caret++] = c;
        disk.size++;
    }
    else return;
    disk.error = 0;
    disk.dirty = 1;
    text_page(disk.caret);
}

static void turn_page(int step)
{
    if(disk.view==DISK_FILES)
    {
        int next = disk.page+step;
        if(next>=0 && next*DISK_ROWS<disk.count) disk.page = next;
        disk.error = 0;
        return;
    }
    int previous = disk.top;
    text_page(step<0 ? disk.top-1 : disk.after);
    if(disk.top!=previous) disk.caret = disk.top;
}

static int file_key(char c)
{
    if(disk.confirm)
    {
        if(c=='y' || c=='Y')
        {
            disk.view = DISK_FILES;
            disk.dirty = disk.confirm = 0;
            disk.error = 0;
        }
        else if(c=='n' || c=='N' || c==27) disk.confirm = 0;
    }
    else if(disk.view>=NAMING)
    {
        if(c==27)
        {
            if(disk.dirty) disk.confirm = 1;
            else
            {
                disk.view = disk.view==NAMING ? DISK_FILES : DISK_PREVIEW;
                disk.error = 0;
            }
        }
        else if(disk.view==NAMING) name_key(c);
        else edit_key(c);
    }
    else if(c=='\t')
    {
        if(disk.view==RAM_FILES)
        {
            disk.view = DISK_FILES;
            disk_folder(0);
        }
        else disk.view = RAM_FILES;
    }
    else if(disk.view==RAM_FILES || !diskfs_mounted()) return 0;
    else if(c=='[' || c==']') turn_page(c=='[' ? -1 : 1);
    else if(disk.view==DISK_PREVIEW)
    {
        if(c=='\b') disk.view = DISK_FILES;
        else if(c=='\n' || c=='e' || c=='E')
        {
            disk.view = EDITING;
            disk.caret = disk.size;
            disk.creating = disk.dirty = disk.saved = 0;
            text_page(disk.caret);
        }
        else return 0;
    }
    else if(c>='1' && c<'1'+DISK_ROWS) disk_open_item(disk.page*DISK_ROWS+c-'1');
    else if(c=='\b') disk_folder("..");
    else if(c=='n' || c=='N')
    {
        if(file_buffer())
        {
            disk.view = NAMING;
            disk.name[0] = 0;
            disk.dirty = 0;
        }
    }
    else return 0;
    return 1;
}

int desktop_key(char c)
{
    if(!frame || !vga_is_graphics_mode() || front!=FILES || !windows[FILES].visible) return 0;
    if(!file_key(c)) return 0;
    repaint();
    return 1;
}

static void disk_click(int x,int y)
{
    if(y>=FOOT_Y && y<FOOT_Y+13)
    {
        if(disk.confirm)
        {
            if(x>=7 && x<59) file_key('n');
            if(x>=87 && x<153) file_key('y');
        }
        else if(disk.view==DISK_FILES)
        {
            if(x>=7 && x<33 && disk.dir[1]) file_key('\b');
            if(x>=37 && x<78) file_key('n');
            if(x>=82 && x<99) file_key('[');
            if(x>=136 && x<153) file_key(']');
        }
        else if(x>=7 && x<59) file_key(disk.view==DISK_PREVIEW ? '\b' : 27);
        else if(x>=101 && x<153) file_key(disk.view==EDITING ? '\t' : '\n');
        else if(disk.view!=NAMING)
        {
            if(x>=62 && x<78) turn_page(-1);
            if(x>=82 && x<98) turn_page(1);
        }
    }
    else if(!disk.confirm && x>=5 && x<155)
    {
        if(disk.view==DISK_FILES && y>=DISK_Y && y<DISK_Y+ROW_H*DISK_ROWS)
            file_key('1'+(y-DISK_Y)/ROW_H);
        if(disk.view==EDITING && y>=TEXT_Y-2 && y<TEXT_Y-2+TEXT_ROWS*10)
        {
            int row = (y-TEXT_Y+2)/10, col = (x-5)/6, pos = disk.top, width;
            while(row-- && pos<=disk.size) pos = text_row(pos,0);
            if(pos>disk.size) disk.caret = disk.size;
            else
            {
                text_row(pos,&width);
                disk.caret = pos+(col<width ? col : width);
                text_page(disk.caret);
            }
        }
    }
}

static void file_click(int x,int y)
{
    if(disk.view!=RAM_FILES)
    {
        disk_click(x,y);
        return;
    }
    int count = ramfs_count();
    if(y>=FOOT_Y && y<FOOT_Y+13)
    {
        if(preview>=0)
        {
            if(x>=7 && x<59) preview = -1;
        }
        else if(x>=7 && x<33 && page) page--;
        else if(x>=127 && x<153 && (page+1)*ROWS<count) page++;
    }
    else if(preview<0 && x>=5 && x<155 && y>=LIST_Y && y<LIST_Y+ROW_H*ROWS)
    {
        int entry = page*ROWS+(y-LIST_Y)/ROW_H;
        if(entry<count) preview = entry;
    }
}

static void press(int x,int y)
{
    /* A modal draft cannot be hidden behind another window or closed by X. */
    WINDOW* files = &windows[FILES];
    if(disk.view>=NAMING && (x<files->x || x>=files->x+files->w ||
                            y<files->y || y>=files->y+files->h)) return;
    if(y>=BAR_Y)
    {
        for(int i=0;i<2;i++)
            if(x>=TASK_X(i) && x<TASK_X(i)+64 && y>=182 && y<197)
            {
                windows[i].visible = 1;
                front = i;
            }
        return;
    }
    for(int i=0;i<2;i++)
    {
        int app = i ? 1-front : front;
        WINDOW* win = &windows[app];
        int dx = x-win->x, dy = y-win->y;
        if(!win->visible || dx<0 || dx>=win->w || dy<0 || dy>=win->h) continue;
        front = app;
        if(dy<TITLE_H)
        {
            if(dx>=win->w-18)
            {
                if(app==FILES && disk.view>=NAMING)
                {
                    file_key(27);
                    return;
                }
                win->visible = 0;
                front = 1-app;
                if(app==FILES)
                {
                    preview = -1;
                    disk.view = RAM_FILES;
                }
            }
            else if(app==FILES && disk.view<NAMING && dx>=SWITCH_X && dx<SWITCH_X+SWITCH_W && dy>=3 && dy<16)
                file_key('\t');
            else
            {
                drag = app;
                grab_x = dx;
                grab_y = dy;
            }
        }
        else if(app==FILES) file_click(dx,dy);
        return;
    }
}

int desktop_open(void)
{
    if(frame) return 1;
    if(vga_is_graphics_mode()) return 0;
    frame = vm_alloc(FRAME_PAGES);
    if(!frame) return 0;

    windows[SYSTEM] = (WINDOW){12,14,154,112,1};
    windows[FILES] = (WINDOW){148,56,160,114,1};
    front = FILES;
    drag = preview = -1;
    page = 0;
    memset(&disk,0,sizeof(disk));
    seconds = timer_get_seconds();
    mouse_online = mouse_center(&pointer);
    vga_set_graphics_mode();
    for(unsigned int i=0;i<sizeof(palette)/sizeof(palette[0]);i++)
        vga_set_palette_color(INK+i,palette[i][0],palette[i][1],palette[i][2]);
    repaint();
    return 1;
}

void desktop_poll(void)
{
    if(!frame || !vga_is_graphics_mode()) return;
    MOUSE_STATE before = pointer, next;
    unsigned int now = timer_get_seconds();
    int dirty = now!=seconds && windows[SYSTEM].visible;
    seconds = now;
    while(mouse_read(&next))
    {
        int down = next.buttons&MOUSE_LEFT;
        if(down && !(pointer.buttons&MOUSE_LEFT))
        {
            press(next.x,next.y);
            dirty = 1;
        }
        /* The release packet may also carry the last motion of a drag. */
        if(drag>=0)
        {
            WINDOW* win = &windows[drag];
            win->x = next.x>grab_x ? next.x-grab_x : 0;
            win->y = next.y>grab_y ? next.y-grab_y : 0;
            if(win->x>WIDTH-win->w) win->x = WIDTH-win->w;
            if(win->y>BAR_Y-win->h) win->y = BAR_Y-win->h;
            if(!down) drag = -1;
            dirty = 1;
        }
        pointer = next;
    }
    if(dirty) repaint();
    else if(pointer.x!=before.x || pointer.y!=before.y || pointer.buttons!=before.buttons)
    {
        cursor(before,1);
        cursor(pointer,0);
    }
}

void desktop_close(void)
{
    if(!frame) return;
    if(vga_is_graphics_mode()) vga_set_text_mode();
    if(disk.data) vm_free(disk.data,TEXT_PAGES);
    vm_free(frame,FRAME_PAGES);
    frame = 0;
}
