#ifndef VBE_H
#define VBE_H

/* Internal bridge between the 80x25 / indexed VGA API and the framebuffer. */
int vbe_boot(void);
int vbe_init(void);
unsigned int vbe_decode(const char** utf8);
void vbe_clear(unsigned char color);
void vbe_cell(int x,int y,unsigned int code,unsigned char attr);
void vbe_cursor(int x,int y,unsigned char attr);
void vbe_scroll(unsigned char attr);
void vbe_palette(unsigned char index,unsigned char r,unsigned char g,unsigned char b);
void vbe_present(const unsigned char* frame);
void vbe_rect(int x,int y,int w,int h,unsigned char color);

#endif
