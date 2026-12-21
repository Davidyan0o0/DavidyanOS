#ifndef VIDEO_H
#define VIDEO_H

/* Call after paging_init. Both dimensions are zero on the VGA fallback. */
void video_init(void);
int video_width(void);
int video_height(void);

/* Native frames are packed rows of video_width() 0x00RRGGBB pixels.
   Enter with video_graphics(), leave with vga_set_text_mode(). */
void video_graphics(void);
void video_present(const unsigned int* rgb);

/* Transparent, clipped text at the top left of the first glyph. ASCII is
   8x16, other code points 16x16. LF advances a line without automatic wrap. */
void video_text(unsigned int* rgb,int x,int y,const char* utf8,unsigned int color);

#endif
