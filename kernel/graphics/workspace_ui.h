#ifndef WORKSPACE_UI_H
#define WORKSPACE_UI_H

/* Private drawing and input contract for the HD windows. Coordinates are
   relative to the window's top left, including its 36-pixel title bar. */
enum {
    INK=0x14172d, NAVY=0x242943, SLATE=0x414969, STEEL=0x536184,
    FOG=0xaebdd3, MIST=0xdce4ef, PAPER=0xf3f3ed, WHITE=0xffffff,
    GOLD=0xffcd75, CORAL=0xff836f, MINT=0x73efc6, RED=0x9e283d, TEAL=0x006554
};
extern unsigned int ui_accent;
void ui_box(int x,int y,int w,int h,unsigned int color);
void ui_text(int x,int y,const char* text,unsigned int color);
void ui_large(int x,int y,const char* text,unsigned int color);
void ui_number(int right,int y,unsigned int n,unsigned int color);
void ui_hit(int x,int y,int w,int h,int key);
void ui_button(int x,int y,int w,int h,const char* label,unsigned int face,int key);

/* UTF-8 text layout, in bytes except for 8-pixel column counts. */
int ui_char(const char* s);
int ui_cols(const char* s,int bytes);
int ui_row(const char* s,int start,int cols,int* end);
void ui_span(int x,int y,const char* s,int bytes,unsigned int color);

void notes_open(void);
void notes_close(void);
void notes_draw(void);
int notes_input(int key,int x,int y);
void calculator_draw(void);
void calculator_input(int key);
void processes_open(void);
void processes_draw(void);
int processes_input(int key);
void terminal_open(void);
void terminal_close(void);
void terminal_draw(void);
int terminal_input(int key);
int terminal_run_pending(void);

#endif
