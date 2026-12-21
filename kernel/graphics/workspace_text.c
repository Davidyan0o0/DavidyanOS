#include "workspace_ui.h"

/* Return the byte length of one scalar, or zero for a malformed sequence.
   Sequential checks stop at the NUL even if a shell response was clipped. */
int ui_char(const char* s)
{
    const unsigned char* p = (const unsigned char*)s;
    if(*p<0x80) return 1;
    if(*p<0xc2 || *p>0xf4 || (p[1]&0xc0)!=0x80) return 0;
    if(*p<0xe0) return 2;
    if((*p==0xe0 && p[1]<0xa0) || (*p==0xed && p[1]>=0xa0) ||
       (p[2]&0xc0)!=0x80) return 0;
    if(*p<0xf0) return 3;
    if((*p==0xf0 && p[1]<0x90) || (*p==0xf4 && p[1]>=0x90) ||
       (p[3]&0xc0)!=0x80) return 0;
    return 4;
}

int ui_cols(const char* s,int bytes)
{
    int cols = 0;
    for(int i=0;i<bytes && s[i];)
    {
        int n = ui_char(s+i);
        cols += n>1 ? 2 : 1;
        i += n ? n : 1;
    }
    return cols;
}

/* Hard breaks are preserved, soft breaks don't consume a byte. The final
   row owns the EOF caret and returns one past the terminator as a sentinel. */
int ui_row(const char* s,int start,int cols,int* end)
{
    int i = start;
    while(s[i] && s[i]!='\r' && s[i]!='\n')
    {
        int n = ui_char(s+i);
        cols -= n>1 ? 2 : 1;
        if(cols<0) break;
        i += n ? n : 1;
    }
    if(end) *end = i;
    if(s[i]=='\r') return i+1+(s[i+1]=='\n');
    return s[i]=='\n' || !s[i] ? i+1 : i;
}

/* Never hand an untrusted control character or an unterminated slice to
   the driver. At 80 columns a row can take at most 160 UTF-8 bytes. */
void ui_span(int x,int y,const char* s,int bytes,unsigned int color)
{
    char line[161];
    int i = 0;
    while(i<bytes && s[i])
    {
        int n = ui_char(s+i);
        if(i+(n ? n : 1)>160 || i+n>bytes) break;
        if(!n || (unsigned char)s[i]<32 || s[i]==127)
        {
            line[i] = s[i]=='\t' ? ' ' : '?';
            i++;
        }
        else while(n--) { line[i] = s[i]; i++; }
    }
    line[i] = 0;
    ui_text(x,y,line,color);
}
