#include "workspace_ui.h"

#include "kernel/fs/diskfs.h"
#include "kernel/lib/string.h"
#include "kernel/memory/paging.h"

enum { FILES, NAMING, PREVIEW, EDIT };
enum { BACK=256, PREV, NEXT, START, END, GREETING, PLACE };
enum { LIST_ROWS=9, TEXT_ROWS=15, COLS=80, TEXT_X=32, TEXT_Y=88, LINE=19 };
#define DATA_PAGES ((DISKFS_DATA_MAX+PAGE_SIZE-1)/PAGE_SIZE)

static struct
{
    int view,page,count;
    char folder[DISKFS_PATH_MAX],path[DISKFS_PATH_MAX],name[DISKFS_NAME_MAX];
    DISKFS_ENTRY items[LIST_ROWS];
    char* data;
    char sequence[5];
    int pending;
    int caret,size,top,after;
    int dirty,creating,saved,confirm;
    const char* error;
} note;

/* Enumeration is cwd-relative. Borrow the shell's cwd only for this call,
   snapshot one page and do all subsequent I/O using absolute names. */
static void list(char* child,int page)
{
    char cwd[DISKFS_PATH_MAX];
    if(!diskfs_mounted()) { note.error = "DiskFS not mounted"; return; }
    memcpy(cwd,diskfs_cwd(),strlen(diskfs_cwd())+1);
    if((!note.folder[0] || diskfs_chdir(note.folder)) && (!child || diskfs_chdir(child)))
    {
        memcpy(note.folder,diskfs_cwd(),strlen(diskfs_cwd())+1);
        note.count = diskfs_count();
        if(page>=0 && (!page || page*LIST_ROWS<note.count)) note.page = page;
        int first = note.page*LIST_ROWS;
        for(int i=0;i<LIST_ROWS && first+i<note.count;i++) note.items[i] = *diskfs_get(first+i);
        note.error = 0;
    }
    else note.error = "Cannot open folder";
    if(strcmp(cwd,diskfs_cwd())) diskfs_chdir(cwd);
}

void notes_open(void)
{
    memset(&note,0,sizeof(note));
    list(0,0);
}

void notes_close(void)
{
    if(note.data) vm_free(note.data,DATA_PAGES);
    note.data = 0;
}

static int buffer(void)
{
    if(!note.data) note.data = vm_alloc(DATA_PAGES);
    note.error = note.data ? 0 : "Not enough editor memory";
    return note.data!=0;
}

static int make_path(void)
{
    int dir = strlen(note.folder), len = strlen(note.name);
    if(dir==1) dir = 0;
    if(dir+1+len>=DISKFS_PATH_MAX)
    {
        note.error = "Path too long";
        return 0;
    }
    memcpy(note.path,note.folder,dir);
    note.path[dir] = '/';
    memcpy(note.path+dir+1,note.name,len+1);
    return 1;
}

/* A capacity-one probe never reads payload data, including for binary files. */
static int available(void)
{
    char probe;
    if(!diskfs_read(note.path,&probe,1) && diskfs_last_error()==DISKFS_ERROR_NOT_FOUND) return 1;
    note.error = diskfs_mounted() ? "Name already exists" : "DiskFS not mounted";
    return 0;
}

/* All offsets are byte boundaries. Include an empty final line after a
   newline, and keep CRLF pairs together for movement and deletion. */
static void page_at(int offset)
{
    if(offset<0 || offset>note.size) return;
    int pos = 0;
    do
    {
        note.top = pos;
        for(int i=0;i<TEXT_ROWS && pos<=note.size;i++) pos = ui_row(note.data,pos,COLS,0);
    } while(pos<=offset);
    note.after = pos;
}

static void open_item(int row)
{
    if(row+note.page*LIST_ROWS>=note.count) return;
    DISKFS_ENTRY* item = &note.items[row];
    if(item->directory) { list(item->name,0); return; }
    if(item->flags&DISKFS_FLAG_BINARY) { note.error = "Binary file: not editable"; return; }
    memcpy(note.name,item->name,sizeof(note.name));
    if(!make_path() || !buffer()) return;
    if(!diskfs_read(note.path,note.data,DISKFS_DATA_MAX))
    {
        note.error = "DiskFS read failed";
        return;
    }
    note.size = item->size;
    for(int i=0;i<note.size;)
    {
        unsigned char c = note.data[i];
        int n = ui_char(note.data+i);
        if(!n || c==127 || (c<32 && c!='\r' && c!='\n' && c!='\t'))
        {
            note.error = "Not a UTF-8 text file";
            return;
        }
        i += n;
    }
    note.view = PREVIEW;
    note.saved = note.dirty = note.creating = note.caret = 0;
    page_at(0);
}

static void name_input(int key)
{
    int n = strlen(note.name);
    if(key=='\n')
    {
        if(note.error) return;
        if(!n || !strcmp(note.name,".") || !strcmp(note.name,".."))
        {
            note.error = "Invalid file name";
            return;
        }
        for(int i=0;i<n;i++)
            if(note.name[i]=='/' || note.name[i]==' ')
            {
                note.error = "No slash or space in names";
                return;
            }
        if(!make_path() || !available()) return;
        note.data[0] = 0;
        note.view = EDIT;
        note.creating = note.dirty = 1;
        note.size = note.caret = note.saved = 0;
        page_at(0);
        return;
    }
    if(key=='\b' && n) n--;
    else if(key>=' ' && key<='~')
    {
        if(n==DISKFS_NAME_MAX-1) { note.error = "23 characters max. Use Backspace."; return; }
        note.name[n++] = (char)key;
    }
    else return;
    note.name[n] = 0;
    note.dirty = n!=0;
    note.error = 0;
}

static void save(void)
{
    if(note.creating && !available()) return;
    if(note.dirty && !diskfs_write(note.path,note.data))
    {
        switch(diskfs_last_error())
        {
            case DISKFS_ERROR_NO_SPACE: note.error = "No space or free file slots"; break;
            case DISKFS_ERROR_NOT_MOUNTED: note.error = "DiskFS not mounted"; break;
            case DISKFS_ERROR_SUPER_WRITE: note.error = "Metadata write failed"; break;
            default: note.error = "DiskFS write failed"; break;
        }
        return;
    }
    note.view = PREVIEW;
    note.saved = 1;
    note.dirty = note.creating = 0;
    note.error = 0;
}

static void edit(int key)
{
    char* s = note.data;
    if(key=='\t') { save(); return; }
    if(key=='\b' && note.caret)
    {
        int start = note.caret-1;
        while(start && (s[start]&0xc0)==0x80) start--;
        if(start && s[start]=='\n' && s[start-1]=='\r') start--;
        int n = note.caret-start;
        for(int i=note.caret;i<=note.size;i++) s[i-n] = s[i];
        note.size -= n;
        note.caret = start;
        if(start && s[start-1]=='\r' && s[start]=='\n') note.caret++;
    }
    else if(key==GREETING || key=='\n' || (key>=' ' && key<='~') || (key>=128 && key<=255))
    {
        char one[] = {(char)key,0};
        char* insert = key==GREETING ? "你好世界" : one;
        /* A byte-oriented input source must never put half a glyph in a
           draft, even when there are only one or two bytes left on disk. */
        if(key>=128 && key<=255)
        {
            if((key&0xc0)!=0x80) note.pending = 0;
            note.sequence[note.pending++] = (char)key;
            note.sequence[note.pending] = 0;
            if(!ui_char(note.sequence))
            {
                if(note.pending==4) note.pending = 0;
                return;
            }
            note.pending = 0;
            insert = note.sequence;
        }
        int n = strlen(insert);
        if(note.size+n>=DISKFS_DATA_MAX) { note.error = "File full (64 KiB)"; return; }
        for(int i=note.size;i>=note.caret;i--) s[i+n] = s[i];
        memcpy(s+note.caret,insert,n);
        note.caret += n;
        note.size += n;
    }
    else return;
    note.error = 0;
    note.dirty = 1;
    page_at(note.caret);
}

static void place(int x,int y)
{
    int pos = note.top, row = (y-TEXT_Y)/LINE;
    while(row-- && pos<=note.size) pos = ui_row(note.data,pos,COLS,0);
    if(pos>note.size) pos = note.size;
    int end;
    ui_row(note.data,pos,COLS,&end);
    int pixels = x-TEXT_X;
    while(pos<end)
    {
        int bytes = ui_char(note.data+pos), advance = bytes>1 ? 16 : 8;
        if(pixels<advance/2) break;
        pixels -= advance;
        pos += bytes;
    }
    note.caret = pos;
    note.view = EDIT;
    note.error = 0;
    page_at(pos);
}

/* Return zero only for a confirmed window close. Neither focusing another
   app nor closing the window via its title bar can bypass the draft guard. */
int notes_input(int key,int x,int y)
{
    if(key<128 || key>255) note.pending = 0;
    if(note.confirm)
    {
        if(key=='n' || key=='N' || key==27) note.confirm = 0;
        if(key!='y' && key!='Y') return 1;
        key = note.confirm;
        note.dirty = note.confirm = 0;
    }
    if(key==27 || key==BACK || (note.view==PREVIEW && key=='\b'))
    {
        if(note.dirty) { note.confirm = key; return 1; }
        if(key==27) return 0;
        note.view = FILES;
        list(0,note.page);
    }
    else if(note.view==FILES && diskfs_mounted())
    {
        if(key>='1' && key<='9') open_item(key-'1');
        if(key=='\b') list("..",0);
        if(key=='[' || key==']') list(0,note.page+(key=='[' ? -1 : 1));
        if((key=='n' || key=='N') && buffer())
        {
            note.view = NAMING;
            note.name[0] = 0;
        }
    }
    else if(note.view==NAMING) name_input(key);
    else if(note.view==EDIT || note.view==PREVIEW)
    {
        if(key==PLACE) place(x,y);
        else if(key==START || key==END || key==PREV || key==NEXT ||
                (note.view==PREVIEW && (key=='[' || key==']')))
        {
            int pos = key==START ? 0 : key==END ? note.size :
                      (key==PREV || key=='[' ? note.top-1 : note.after);
            if(pos>=0 && pos<=note.size)
            {
                page_at(pos);
                note.caret = key==END ? note.size : note.top;
            }
        }
        else if(note.view==EDIT) edit(key);
        else if(key=='e' || key=='E' || key=='\n')
        {
            note.view = EDIT;
            note.caret = note.size;
            page_at(note.caret);
        }
    }
    return 1;
}

static void path_label(char* path)
{
    int n = strlen(path), cols = ui_cols(path,n);
    if(cols>65)
    {
        ui_text(158,53,"...",STEEL);
        while(cols>62)
        {
            int bytes = ui_char(path);
            cols -= bytes>1 ? 2 : 1;
            path += bytes ? bytes : 1;
        }
        ui_span(182,53,path,strlen(path),INK);
    }
    else ui_span(158,53,path,n,INK);
}

static void file_list(void)
{
    if(!diskfs_mounted())
    {
        ui_text(24,96,"DiskFS not mounted. Check the disk in the shell.",RED);
        return;
    }
    int pages = note.count ? (note.count+LIST_ROWS-1)/LIST_ROWS : 1;
    ui_text(20,53,"文件  /  DiskFS",TEAL);
    path_label(note.folder);
    ui_box(18,80,672,270,WHITE);
    if(!note.count) ui_text(36,100,"This folder is empty. Press N to create a file.",STEEL);
    for(int i=0;i<LIST_ROWS && i+note.page*LIST_ROWS<note.count;i++)
    {
        DISKFS_ENTRY* item = &note.items[i];
        int y = 80+i*30;
        if(i%2) ui_box(18,y,672,30,MIST);
        ui_number(46,y+7,i+1,STEEL);
        if(item->directory)
        {
            ui_box(64,y+6,11,6,0xb25b3c);
            ui_box(64,y+9,23,14,0xb25b3c);
            ui_box(65,y+11,21,11,GOLD);
        }
        else
        {
            ui_box(66,y+5,16,20,STEEL);
            for(int j=0;j<3;j++) ui_box(69,y+10+j*4,10,1,WHITE);
            ui_number(610,y+7,item->size,INK);
            ui_text(618,y+7,"bytes",STEEL);
        }
        ui_span(102,y+7,item->name,strlen(item->name),INK);
        ui_text(400,y+7,item->directory ? "Folder" : (item->flags&DISKFS_FLAG_BINARY ? "Binary" : "Text"),STEEL);
        ui_hit(18,y,672,30,'1'+i);
    }
    ui_text(22,366,note.error ? note.error : "1 - 9  Open    Backspace  Up    [ ]  Page",note.error ? RED : STEEL);
    ui_number(636,366,diskfs_free_bytes()/1024,TEAL);
    ui_text(644,366,"KiB",STEEL);
    ui_button(18,400,142,36,"Backspace  Up",MIST,note.folder[1] ? '\b' : 0);
    ui_button(172,400,108,36,"[  Prev",MIST,note.page ? '[' : 0);
    ui_number(328,410,note.page+1,INK);
    ui_text(336,410,"/",STEEL);
    ui_number(376,410,pages,INK);
    ui_button(400,400,108,36,"]  Next",MIST,note.page+1<pages ? ']' : 0);
    ui_button(520,400,170,36,"N  新建 New",ui_accent,'n');
}

static void document(void)
{
    int editing = note.view==EDIT;
    ui_text(20,53,editing ? (note.dirty ? "* Unsaved" : "Editing") : "Preview",note.dirty ? RED : TEAL);
    path_label(note.path);
    ui_box(18,78,672,296,FOG);
    ui_box(19,79,670,294,editing ? WHITE : MIST);
    int pos = note.top;
    for(int i=0;i<TEXT_ROWS && pos<=note.size;i++)
    {
        int y = TEXT_Y+LINE*i, end, next = ui_row(note.data,pos,COLS,&end);
        ui_span(TEXT_X,y,note.data+pos,end-pos,INK);
        if(editing && pos<=note.caret && note.caret<next)
        {
            int col = ui_cols(note.data+pos,note.caret-pos);
            ui_box(TEXT_X-1+8*col,y,2,17,ui_accent);
        }
        pos = next;
    }
    ui_hit(20,TEXT_Y,668,TEXT_ROWS*LINE,PLACE);
    if(note.error) ui_text(20,378,note.error,RED);
    else if(editing) ui_text(20,378,"Click to move   Enter: newline   Tab: save",STEEL);
    else ui_text(20,378,note.saved ? "Saved   Enter: edit   Backspace: files" : "Enter: edit   Backspace: files   [ ]: page",TEAL);
    ui_number(540,378,editing ? note.caret : note.top,STEEL);
    ui_text(548,378,"/",STEEL);
    ui_number(604,378,note.size,STEEL);
    ui_text(612,378,"bytes",STEEL);
    ui_button(18,400,100,36,"< Files",MIST,BACK);
    ui_button(126,400,66,36,"Prev",MIST,note.top ? PREV : 0);
    ui_button(200,400,66,36,"Next",MIST,note.after<=note.size ? NEXT : 0);
    ui_button(274,400,62,36,"Top",MIST,START);
    ui_button(344,400,62,36,"End",MIST,END);
    ui_button(414,400,116,36,"+ 你好世界",WHITE,editing ? GREETING : 0);
    ui_button(538,400,152,36,editing ? "Tab  保存 Save" : "Enter  Edit",ui_accent,editing ? '\t' : '\n');
}

void notes_draw(void)
{
    if(!note.confirm && note.view==FILES) { file_list(); return; }
    if(!note.confirm && note.view!=NAMING) { document(); return; }
    ui_box(114,122,480,228,INK);
    ui_box(116,124,476,224,WHITE);
    ui_box(116,124,476,42,note.confirm ? RED : ui_accent);
    ui_text(136,137,note.confirm ? "Discard unsaved changes?" : "新建  /  New text file",WHITE);
    ui_box(136,190,436,34,MIST);
    ui_span(148,199,note.name,strlen(note.name),INK);
    if(note.confirm)
    {
        ui_text(136,246,"Esc or N keeps your draft.",STEEL);
        ui_button(136,288,196,36,"N  Keep editing",MIST,'n');
        ui_button(378,288,194,36,"Y  Discard",RED,'y');
    }
    else
    {
        ui_box(148+8*strlen(note.name),199,2,17,ui_accent);
        ui_text(136,246,note.error ? note.error : "1 - 23 characters, no spaces or slash",note.error ? RED : STEEL);
        ui_button(136,288,196,36,"< Files",MIST,BACK);
        ui_button(378,288,194,36,"Enter  Create",ui_accent,'\n');
    }
}
