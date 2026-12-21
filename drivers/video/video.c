#include "video.h"
#include "vbe.h"
#include "vga.h"
#include "kernel/memory/paging.h"

/* boot/video.inc publishes this record only after setting the display start. */
struct video_boot {
    unsigned int magic;
    unsigned short width,height,pitch,mode;
    unsigned int physical;
};
static const struct video_boot* const boot = (const struct video_boot*)0x6000;
static const unsigned char* const ascii = (const unsigned char*)0x6400;
extern const unsigned short _binary_video_font_bin_start[];

static unsigned int* screen;
static int width,height,stride;
static unsigned int palette[256] = {
    0x000000,0x0000AA,0x00AA00,0x00AAAA,0xAA0000,0xAA00AA,0xAA5500,0xAAAAAA,
    0x555555,0x5555FF,0x55FF55,0x55FFFF,0xFF5555,0xFF55FF,0xFFFF55,0xFFFFFF
};
static int left[VGA_GRAPHICS_WIDTH+1],top[VGA_GRAPHICS_HEIGHT+1];
static unsigned int scanline[1024];

static void copy(unsigned int* dest,const unsigned int* src,unsigned int count)
{
    asm volatile("cld; rep movsl" : "+D"(dest),"+S"(src),"+c"(count) :: "memory");
}

static void fill(unsigned int* dest,unsigned int color,unsigned int count)
{
    asm volatile("cld; rep stosl" : "+D"(dest),"+c"(count) : "a"(color) : "memory");
}

int vbe_boot(void)
{
    return boot->magic==0x31454256 && /* "VBE1" */
           ((boot->width==1024 && boot->height==768) ||
            (boot->width==800 && boot->height==600)) &&
           boot->pitch>=boot->width*4 && boot->pitch<=4096 && !(boot->pitch&3) &&
           boot->physical>=BOOTSTRAP_LIMIT;
}

int vbe_init(void)
{
    if(screen) return 1;
    if(!vbe_boot()) return 0;
    screen = vm_map_framebuffer(boot->physical,boot->pitch*boot->height);
    if(!screen) return 0;
    width = boot->width;
    height = boot->height;
    stride = boot->pitch/4;
    /* Same nearest-neighbor boundaries for full frames and partial updates. */
    for(int x=0;x<=VGA_GRAPHICS_WIDTH;x++)
        left[x] = (x*width+VGA_GRAPHICS_WIDTH-1)/VGA_GRAPHICS_WIDTH;
    for(int y=0;y<=VGA_GRAPHICS_HEIGHT;y++)
        top[y] = (y*height+VGA_GRAPHICS_HEIGHT-1)/VGA_GRAPHICS_HEIGHT;
    return 1;
}

int video_width(void) { return width; }
int video_height(void) { return height; }

void video_present(const unsigned int* rgb)
{
    if(!screen || !rgb || !vga_is_graphics_mode()) return;
    if(stride==width) copy(screen,rgb,width*height);
    else for(int y=0;y<height;y++) copy(screen+y*stride,rgb+y*width,width);
}

/* Consume one scalar, leaving the next non-continuation byte intact. */
unsigned int vbe_decode(const char** utf8)
{
    unsigned int code = (unsigned char)*(*utf8)++;
    if(code<128) return code;
    if(code<0xC2 || code>0xF4) return 0xFFFD;
    int extra = code<0xE0 ? 1 : code<0xF0 ? 2 : 3;
    code &= 0x7F>>(extra+1);
    for(int i=0;i<extra;i++)
    {
        unsigned char next = **utf8;
        if((next&0xC0)!=0x80) return 0xFFFD;
        code = (code<<6)|(next&63);
        (*utf8)++;
    }
    if((extra==2 && code<0x800) || (extra==3 && code<0x10000) ||
       (code>=0xD800 && code<=0xDFFF) || code>0x10FFFF) return 0xFFFD;
    return code;
}

static const unsigned short* lookup(unsigned int code)
{
    /* scripts/font_build.py: count, then sorted code point + 16 bitmap rows. */
    const unsigned short* font = _binary_video_font_bin_start;
    int low = 0,high = font[0];
    while(low<high)
    {
        int mid = (low+high)/2;
        const unsigned short* glyph = font+1+mid*17;
        if(*glyph==code) return glyph+1;
        if(*glyph<code) low = mid+1;
        else high = mid;
    }
    return 0;
}

#define TRANSPARENT 0xFFFFFFFFU

static void glyph(unsigned int* rgb,int pitch,int x,int y,unsigned int code,
                  unsigned int fg,unsigned int bg)
{
    int w = code<128 ? 8 : 16;
    if(x<=-w || y<=-16 || x>=width || y>=height) return;
    const unsigned short* wide = w==16 ? lookup(code) : 0;
    const unsigned char* narrow = ascii+16*(w==8 ? code : '?');
    int start = x<0 ? -x : 0;
    if(x+w>width) w = width-x;
    for(int row=y<0 ? -y : 0;row<16 && y+row<height;row++)
    {
        unsigned int bits = wide ? wide[row] : narrow[row]<<(code<128 ? 8 : 4);
        unsigned int* pixel = rgb+(y+row)*pitch+(x+start);
        for(int col=start;col<w;col++,pixel++)
        {
            if(bits & (0x8000>>col)) *pixel = fg;
            else if(bg!=TRANSPARENT) *pixel = bg;
        }
    }
}

void video_text(unsigned int* rgb,int x,int y,const char* utf8,unsigned int color)
{
    if(!screen || !rgb || !utf8) return;
    int origin = x;
    while(*utf8 && y<height)
    {
        unsigned int code = vbe_decode(&utf8);
        if(code=='\n') { x = origin; y += 16; }
        else if(code=='\r') x = origin;
        else if(x<width)
        {
            glyph(rgb,width,x,y,code,color,TRANSPARENT);
            x += code<128 ? 8 : 16;
        }
    }
}

/* Keep the existing 80x25 terminal centered on either native resolution. */
#define TEXT_WIDTH (VGA_WIDTH*8)
#define TEXT_HEIGHT (VGA_HEIGHT*16)

void vbe_cell(int x,int y,unsigned int code,unsigned char attr)
{
    glyph(screen,stride,(width-TEXT_WIDTH)/2+x*8,(height-TEXT_HEIGHT)/2+y*16,
          code,palette[attr&15],palette[attr>>4]);
}

void vbe_cursor(int x,int y,unsigned char attr)
{
    int row = (height-TEXT_HEIGHT)/2+y*16+14;
    unsigned int* p = screen+row*stride+(width-TEXT_WIDTH)/2+x*8;
    fill(p,palette[attr&15],8);
    fill(p+stride,palette[attr&15],8);
}

void vbe_scroll(unsigned char attr)
{
    unsigned int* p = screen+(height-TEXT_HEIGHT)/2*stride+(width-TEXT_WIDTH)/2;
    for(int i=0;i<TEXT_HEIGHT-16;i++,p+=stride) copy(p,p+16*stride,TEXT_WIDTH);
    for(int i=0;i<16;i++,p+=stride) fill(p,palette[attr>>4],TEXT_WIDTH);
}

void vbe_clear(unsigned char color)
{
    fill(screen,palette[color],height*stride);
}

void vbe_palette(unsigned char index,unsigned char r,unsigned char g,unsigned char b)
{
    palette[index] = (r<<16)|(g<<8)|b;
}

void vbe_present(const unsigned char* frame)
{
    /* Expand each indexed row in RAM once, then blit whole rows to MMIO. */
    for(int y=0;y<VGA_GRAPHICS_HEIGHT;y++)
    {
        for(int x=0;x<VGA_GRAPHICS_WIDTH;x++)
        {
            unsigned int rgb = palette[*frame++];
            for(int i=left[x];i<left[x+1];i++) scanline[i] = rgb;
        }
        for(int row=top[y];row<top[y+1];row++) copy(screen+row*stride,scanline,width);
    }
}

void vbe_rect(int x,int y,int w,int h,unsigned char color)
{
    for(int row=top[y];row<top[y+h];row++)
        fill(screen+row*stride+left[x],palette[color],left[x+w]-left[x]);
}
