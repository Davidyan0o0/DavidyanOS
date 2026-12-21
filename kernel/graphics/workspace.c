#include "workspace.h"
#include "workspace_ui.h"

#include "drivers/input/mouse.h"
#include "drivers/video/vga.h"
#include "drivers/video/video.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/memory/paging.h"

enum { CALC, NOTES, PROCESSES, SETTINGS, TERMINAL, APPS };
enum { HEADER=36, DOCK=66, SLOT=154, TITLE=36 };
typedef struct
{
    const char *label,*name;
    int w,h,dx,dy;
} APP;

static const APP apps[APPS] = {
    {"Calculator", "计算器",     344,432,-114,  0},
    {"Notepad",    "记事本",     708,456,   0,  0},
    {"Tasks",      "任务管理器", 560,420,  66, 22},
    {"Settings",   "设置",       542,322, -48,-26},
    {"Terminal",   "终端",       700,452,  24, 16}
};

static unsigned int* frame;
static unsigned int pages,seconds;
static int width,height,dirty,online;
static MOUSE_STATE pointer;
static int order[APPS],count,drag,grab_x,grab_y;
static struct { int x,y; } window[APPS];

/* One small hit map for the last composed scene. Window z-order is tested
   first, so an obscured control never receives a click through its owner. */
typedef struct { int app,x,y,w,h,key; } HIT;
static HIT hits[64];
static int hit_count,painting,ox,oy;

static int theme,wall;
unsigned int ui_accent;
static const unsigned int accents[] = {0x394caa,0x007269,0x933a68};

static int clamp(int n,int low,int high)
{
    return n<low ? low : (n>high ? high : n);
}

static int inside(int x,int y,int left,int top,int w,int h)
{
    return x>=left && x<left+w && y>=top && y<top+h;
}

void ui_box(int x,int y,int w,int h,unsigned int color)
{
    x += ox;
    y += oy;
    if(x<0) { w += x; x = 0; }
    if(y<0) { h += y; y = 0; }
    if(x+w>width) w = width-x;
    if(y+h>height) h = height-y;
    if(w<=0 || h<=0) return;
    for(int i=0;i<h;i++)
    {
        unsigned int* dest = frame+(y+i)*width+x;
        int n = w;
        asm volatile("cld; rep stosl" : "+D"(dest), "+c"(n) : "a"(color) : "memory");
    }
}

void ui_text(int x,int y,const char* s,unsigned int color)
{
    video_text(frame,x+ox,y+oy,s,color);
}

/* Enlarge a short label on a flat background in place, bottom right first. */
void ui_large(int x,int y,const char* s,unsigned int color)
{
    int pixels = 8*ui_cols(s,80);
    x += ox;
    y += oy;
    if(x<0 || y<0 || x+2*pixels>width || y+32>height) return;
    video_text(frame,x,y,s,color);
    for(int row=15;row>=0;row--)
        for(int i=pixels-1;i>=0;i--)
        {
            unsigned int c = frame[(y+row)*width+x+i];
            unsigned int* p = frame+(y+row*2)*width+x+2*i;
            p[0] = p[1] = p[width] = p[width+1] = c;
        }
}

void ui_number(int right,int y,unsigned int n,unsigned int color)
{
    char digits[11];
    int i = 10;
    digits[i] = 0;
    do { digits[--i] = '0'+n%10; n /= 10; } while(n);
    ui_text(right-(10-i)*8,y,digits+i,color);
}

void ui_hit(int x,int y,int w,int h,int key)
{
    if(!key || hit_count>=(int)(sizeof(hits)/sizeof(hits[0]))) return;
    hits[hit_count++] = (HIT){painting,x,y,w,h,key};
}

void ui_button(int x,int y,int w,int h,const char* label,unsigned int face,int key)
{
    int dark = face==ui_accent || face==RED || face==SLATE;
    ui_box(x,y,w,h,key ? INK : FOG);
    ui_box(x+1,y+1,w-2,h-3,key ? face : MIST);
    if(key) ui_box(x+2,y+1,w-4,1,dark ? FOG : WHITE);
    ui_text(x+w/2-4*ui_cols(label,80),y+(h-16)/2,label,!key ? STEEL : (dark ? WHITE : INK));
    ui_hit(x,y,w,h,key);
}

static void icon(int app,int x,int y)
{
    if(app==CALC)
    {
        ui_box(x+3,y,26,32,GOLD);
        ui_box(x+7,y+4,18,6,NAVY);
        for(int i=0;i<9;i++) ui_box(x+7+7*(i%3),y+13+6*(i/3),4,4,i==8 ? RED : SLATE);
    }
    else if(app==NOTES)
    {
        ui_box(x+3,y+2,26,29,PAPER);
        ui_box(x+3,y+2,5,29,CORAL);
        for(int i=0;i<4;i++) ui_box(x+11,y+8+5*i,i==3 ? 9 : 14,2,STEEL);
        for(int i=0;i<3;i++) ui_box(x,y+6+9*i,6,3,FOG);
    }
    else if(app==PROCESSES)
    {
        ui_box(x,y+2,32,23,FOG);
        ui_box(x+2,y+4,28,19,INK);
        ui_box(x+13,y+25,6,4,FOG);
        ui_box(x+7,y+29,18,2,FOG);
        for(int i=0;i<4;i++)
        {
            int h = 5+(i*7)%12;
            ui_box(x+5+i*6,y+21-h,4,h,i==3 ? GOLD : MINT);
        }
    }
    else if(app==SETTINGS)
    {
        for(int i=0;i<3;i++)
        {
            int dx = x+3+i*11, dy = y+3+(i*13)%17;
            ui_box(dx,y+2,3,28,FOG);
            ui_box(dx-3,dy,9,8,i==1 ? GOLD : CORAL);
            ui_box(dx-1,dy+3,5,2,INK);
        }
    }
    else
    {
        ui_box(x,y+3,32,26,MINT);
        ui_box(x+2,y+8,28,19,INK);
        for(int i=0;i<5;i++)
        {
            ui_box(x+6+i,y+12+i,3,2,MINT);
            ui_box(x+6+i,y+20-i,3,2,MINT);
        }
        ui_box(x+16,y+20,9,2,WHITE);
    }
}

/* Three stepped, hand-coloured horizons. Window positions, star positions and
   reflections are deterministic so moving a window restores the same view. */
static void wallpaper(void)
{
    static const unsigned int sky[][9] = {
        {0x272756,0x443978,0x675395,0x99609d,0xe07b94,0xffb37f,0xffedab,0x343975,0x1f234d},
        {0x102f49,0x104965,0x176887,0x238da0,0x4fbdb3,0x9fe3c3,0xfff1bd,0x21637b,0x123858},
        {0x321d4a,0x572557,0x78325f,0xa1486d,0xe4787a,0xffb494,0xffefc4,0x703c71,0x382447}
    };
    const unsigned int* p = sky[theme];
    int horizon = height*2/3, sun = width*3/4, r = height/9;
    if(wall==2)
    {
        ui_box(0,0,width,height,p[0]);
        return;
    }
    for(int i=0;i<6;i++) ui_box(0,i*horizon/6,width,horizon/6+1,p[i]);
    for(int i=1;i<=92;i++)
    {
        int x = i*197%width, y = i*i*13%(horizon/2);
        ui_box(x,y,2,2,i%3 ? FOG : p[3]);
        if(i%11==0)
        {
            ui_box(x-3,y,8,2,p[6]);
            ui_box(x,y-3,2,8,p[6]);
        }
    }
    for(int y=-r;y<=r;y+=2)
    {
        int x = r;
        while(x*x+y*y>r*r) x--;
        if(y<0 || (y/2)%5) ui_box(sun-x,horizon-r-30+y,x*2,2,y<0 ? p[6] : GOLD);
    }
    ui_box(0,horizon,width,height-horizon,p[8]);
    if(wall==1)
    {
        for(int dy=0;dy<height-horizon;dy+=2)
        {
            int step = 20+dy;
            for(int x=width/2%step;x<width;x+=step) ui_box(x,horizon+dy,2,2,p[2]);
        }
        for(int y=0;y<height-horizon;y+=4+y/4) ui_box(0,horizon+y,width,2,p[3]);
        return;
    }
    /* Waterfront with two layers of roofs, a radio mast and reflected lights. */
    for(int layer=0;layer<2;layer++)
    {
        unsigned int color = p[7+layer];
        for(int x=0,i=1;x<width;i++)
        {
            int w = 24+(i*i*17+layer*9)%42;
            int h = 18+(i*37+layer*23)%(layer ? 54 : 110);
            if(x>sun-r && x<sun+r) h = h/3;
            int top = horizon-h;
            ui_box(x,top,w,h,color);
            if(i%3) ui_box(x+6,top-8,w/2,8,color);
            if(i%5==2) ui_box(x+w/3,top-26,3,26,color);
            for(int j=0;j<h/10;j++)
                for(int k=0;k<w/9;k++)
                    if((j*29+k*19+i*i)%7<2) ui_box(x+3+9*k,top+4+10*j,4,4,layer ? GOLD : p[4]);
            x += w;
        }
    }
    int mast = width/3;
    ui_box(mast-2,horizon-204,4,204,p[8]);
    for(int j=0;j<6;j++) ui_box(mast-4-2*j,horizon-156+4*j,8+4*j,4,p[8]);
    ui_box(mast-14,horizon-146,28,4,p[5]);
    ui_box(mast-3,horizon-210,6,6,CORAL);
    for(int i=0;i<480;i++)
    {
        int x = i*233%width, y = i*i*7%(height-horizon);
        int lit = x>sun-r/2 && x<sun+r/2;
        ui_box(x,horizon+4+y,4+i%29,2,lit && i%3 ? p[5] : (i%4 ? p[7] : p[2]));
    }
}

static void settings_draw(void)
{
    static const char* const colors[] = {"1  Iris", "2  Lagoon", "3  Rose"};
    static const char* const scenes[] = {"4  Harbor", "5  Grid", "6  Plain"};
    ui_text(22,54,"主题  /  Theme",STEEL);
    ui_text(22,162,"壁纸  /  Wallpaper",STEEL);
    for(int i=0;i<3;i++)
    {
        int x = 22+170*i;
        ui_box(x,80,158,12,accents[i]);
        ui_button(x,96,158,42,colors[i],i==theme ? ui_accent : WHITE,'1'+i);
        ui_button(x,190,158,42,scenes[i],i==wall ? ui_accent : WHITE,'4'+i);
    }
    ui_box(22,254,498,1,FOG);
    ui_text(22,275,"Changes last until reboot.",STEEL);
    ui_button(362,268,158,32,"R  Reset",MIST,'r');
}

static void bar(void)
{
    ui_box(0,0,width,HEADER,INK);
    ui_box(0,HEADER-2,width,2,ui_accent);
    for(int i=0;i<4;i++) ui_box(12+3*i,8+5*i,25-i*3,4,i<2 ? GOLD : CORAL);
    ui_text(48,9,"DavidyanOS",WHITE);
    ui_text(148,9,"桌面",MINT);
    ui_box(199,8,1,18,SLATE);
    ui_text(220,9,count ? "Drag title to move" : "应用  /  Press 1 - 5",FOG);
    ui_text(width-382,9,online ? "PS/2" : "Keys",online ? MINT : GOLD);
    ui_text(width-328,9,width==1024 ? "1024x768" : "800x600",FOG);
    ui_text(width-242,9,"UP",FOG);
    char time[] = "00:00:00";
    unsigned int t = seconds%86400;
    for(int i=6;i>=0;i-=3,t/=60)
    {
        time[i] += t%60/10;
        time[i+1] += t%10;
    }
    ui_text(width-216,9,time,WHITE);
    ui_box(width-132,5,122,25,SLATE);
    ui_text(width-119,9,count ? "Esc   Close" : "Esc   Shell",WHITE);
}

static int dock_x(int i) { return (width-SLOT*APPS)/2+i*SLOT; }

static int index_of(int app)
{
    for(int i=0;i<count;i++) if(order[i]==app) return i;
    return -1;
}

static void dock(void)
{
    int y = height-DOCK;
    ui_box(0,y,width,DOCK,INK);
    ui_box(0,y,width,2,SLATE);
    for(int i=0;i<APPS;i++)
    {
        int x = dock_x(i), open = index_of(i)>=0, front = count && order[count-1]==i;
        ui_box(x+2,y+7,SLOT-4,53,front ? ui_accent : (open ? SLATE : NAVY));
        if(open) ui_box(x+2,y+7,SLOT-4,3,front ? GOLD : MINT);
        icon(i,x+10,y+18);
        ui_text(x+52,y+17,apps[i].name,front ? WHITE : FOG);
        ui_text(x+52,y+36,apps[i].label,WHITE);
        ui_number(x+143,y+17,i+1,GOLD);
    }
}

static void compose(void)
{
    wallpaper();
    bar();
    dock();
    if(!count)
    {
        int x = width/12, y = height/6;
        ui_box(x-16,y+4,5,70,GOLD);
        ui_large(x,y,"欢迎使用 DavidyanOS",WHITE);
        ui_text(x,y+49,"Click a dock icon or press its number.",WHITE);
    }
    hit_count = 0;
    for(int i=0;i<count;i++)
    {
        painting = order[i];
        const APP* a = &apps[painting];
        int w = a->w, h = a->h, active = i==count-1;
        ox = window[painting].x;
        oy = window[painting].y;
        ui_box(5,5,w,h,INK);
        ui_box(0,0,w,h,INK);
        ui_box(2,2,w-4,h-4,active ? WHITE : FOG);
        ui_box(4,4,w-8,h-8,PAPER);
        ui_box(4,4,w-8,TITLE-4,active ? ui_accent : SLATE);
        ui_box(14,12,3,16,active ? GOLD : FOG);
        ui_text(26,12,a->label,WHITE);
        ui_text(126,12,a->name,WHITE);
        for(int j=0;j<3;j++) ui_box(224,16+4*j,w-272,1,FOG);
        ui_box(w-34,9,24,22,active ? CORAL : FOG);
        ui_text(w-26,12,"X",INK);
        switch(painting)
        {
            case CALC: calculator_draw(); break;
            case NOTES: notes_draw(); break;
            case PROCESSES: processes_draw(); break;
            case SETTINGS: settings_draw(); break;
            case TERMINAL: terminal_draw(); break;
        }
        ox = oy = 0;
    }
    dirty = 0;
}

/* Keep the RGB backing store cursor-free. Pure pointer motion only touches
   the arrow's footprint here; the video driver presents the packed frame. */
static void present(void)
{
    static const char shape[][14] = {
        "#","##","#.#","#..#","#...#","#....#","#.....#","#......#",
        "#.......#","#........#","#.........#","#..........#","#......######",
        "#...#..#","#..# #..#","#.#  #..#","##    #..#","      #..#","       ##"
    };
    unsigned int saved[19][13];
    int x = pointer.x, y = pointer.y;
    if(dirty) compose();
    if(online)
        for(int i=0;i<19 && y+i<height;i++)
            for(int j=0;shape[i][j] && x+j<width;j++)
            {
                unsigned int* p = frame+(y+i)*width+x+j;
                saved[i][j] = *p;
                if(shape[i][j]!=' ')
                    *p = shape[i][j]=='#' ? INK : (pointer.buttons&MOUSE_LEFT ? GOLD : WHITE);
            }
    video_present(frame);
    if(online)
        for(int i=0;i<19 && y+i<height;i++)
            for(int j=0;shape[i][j] && x+j<width;j++)
                frame[(y+i)*width+x+j] = saved[i][j];
}

static void focus(int app)
{
    int slot = index_of(app);
    /* Terminal commands can release and reuse the very same task ID. */
    if(count && order[count-1]==PROCESSES && app!=PROCESSES) processes_open();
    if(slot<0)
    {
        if(app==NOTES) notes_open();
        if(app==CALC) calculator_input('c');
        if(app==PROCESSES) processes_open();
        if(app==TERMINAL) terminal_open();
        slot = count++;
    }
    for(int i=slot;i<count-1;i++) order[i] = order[i+1];
    order[count-1] = app;
    dirty = 1;
}

static void dispatch(int key,int x,int y)
{
    dirty = 1;
    if(!count)
    {
        if(key>='1' && key<'1'+APPS) focus(key-'1');
        else if(key==27)
        {
            vga_set_text_mode();
            mouse_center(&pointer);
            vm_free(frame,pages);
            frame = 0;
        }
        return;
    }
    int app = order[count-1];
    int close = key==27;
    if(app==NOTES) close = !notes_input(key,x,y);
    if(app==PROCESSES) close = !processes_input(key);
    if(app==TERMINAL) close = !terminal_input(key);
    if(close)
    {
        if(app==NOTES) notes_close();
        if(app==TERMINAL) terminal_close();
        count--;
        drag = -1;
    }
    else if(app==CALC) calculator_input(key);
    else if(app==SETTINGS)
    {
        if(key>='1' && key<='3') theme = key-'1';
        if(key>='4' && key<='6') wall = key-'4';
        if(key=='r' || key=='R') theme = wall = 0;
        ui_accent = accents[theme];
    }
}

static void press(int x,int y)
{
    if(inside(x,y,width-132,5,122,25)) { dispatch(27,0,0); return; }
    for(int i=0;i<APPS;i++)
        if(inside(x,y,dock_x(i)+2,height-DOCK+7,SLOT-4,53)) { focus(i); return; }
    for(int i=count-1;i>=0;i--)
    {
        int app = order[i], w = apps[app].w;
        int dx = x-window[app].x, dy = y-window[app].y;
        if(!inside(dx,dy,0,0,w,apps[app].h)) continue;
        focus(app);
        if(inside(dx,dy,w-34,9,24,22)) dispatch(27,0,0);
        else if(dy<TITLE)
        {
            drag = app;
            grab_x = dx;
            grab_y = dy;
        }
        else for(int j=hit_count-1;j>=0;j--)
        {
            if(hits[j].app!=app || !inside(dx,dy,hits[j].x,hits[j].y,hits[j].w,hits[j].h)) continue;
            dispatch(hits[j].key,dx,dy);
            break;
        }
        return;
    }
}

int workspace_open(void)
{
    if(frame) return 1;
    width = video_width();
    height = video_height();
    if(!((width==1024 && height==768) || (width==800 && height==600)) ||
       vga_is_graphics_mode()) return 0;
    pages = (width*height*sizeof(*frame)+PAGE_SIZE-1)/PAGE_SIZE;
    frame = vm_alloc(pages);
    if(!frame) return 0;
    for(int i=0;i<APPS;i++)
    {
        const APP* a = &apps[i];
        window[i].x = (width-a->w)/2+a->dx;
        window[i].y = (height-a->h)/2-14+a->dy;
    }
    ui_accent = accents[theme];
    count = 0;
    drag = -1;
    dirty = 1;
    seconds = timer_get_seconds();
    online = mouse_set_range(width,height,&pointer);
    video_graphics();
    present();
    return 1;
}

int workspace_active(void) { return frame!=0; }

int workspace_key(char c)
{
    if(!frame) return 0;
    dispatch((unsigned char)c,0,0);
    return 1;
}

void workspace_poll(void)
{
    if(!frame) return;
    MOUSE_STATE next;
    int moved = 0;
    unsigned int now = timer_get_seconds();
    if(seconds!=now) { seconds = now; dirty = 1; }
    while(mouse_read(&next))
    {
        int down = next.buttons&MOUSE_LEFT;
        if(down && !(pointer.buttons&MOUSE_LEFT))
        {
            /* Rebuild controls between coalesced clicks, even when no frame
               has yet been presented after a keyboard or mouse action. */
            if(dirty) compose();
            press(next.x,next.y);
            if(!frame) return;
        }
        if(drag>=0)
        {
            window[drag].x = clamp(next.x-grab_x,0,width-apps[drag].w-5);
            window[drag].y = clamp(next.y-grab_y,HEADER,height-DOCK-apps[drag].h-5);
            if(!down) drag = -1;
            dirty = 1;
        }
        pointer = next;
        moved = 1;
    }
    if(dirty || moved) present();
    /* Present the cancel hint before entering a blocking network command. */
    if(terminal_run_pending()) dirty = 1;
}
