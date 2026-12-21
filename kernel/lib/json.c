#include "kernel/lib/json.h"
#include "kernel/lib/string.h"

/* Check one scalar without reading past a terminating NUL. */
static int utf8_width(char* p)
{
    unsigned char a = p[0];
    if(a<128) return 1;
    if(a<0xC2 || a>0xF4) return 0;
    int n = a<0xE0 ? 2 : a<0xF0 ? 3 : 4;
    for(int i=1;i<n;i++) if((p[i]&0xC0)!=0x80) return 0;
    unsigned char b = p[1];
    if((a==0xE0 && b<0xA0) || (a==0xED && b>=0xA0) ||
       (a==0xF0 && b<0x90) || (a==0xF4 && b>=0x90)) return 0;
    return n;
}

static unsigned int hex4(char* p)
{
    unsigned int code = 0;
    for(int i=0;i<4;i++)
    {
        char c = *p++;
        code <<= 4;
        if(c>='0' && c<='9') code |= c-'0';
        else if(c>='a' && c<='f') code |= c-'a'+10;
        else if(c>='A' && c<='F') code |= c-'A'+10;
        else return ~0U;
    }
    return code;
}

/* Starts after the opening quote. Decoding never expands the input. Reject
   escaped NUL too: a command must have just one interpretation as a C string. */
static char* decode(char* p)
{
    char* dest = p;
    while(*p!='"')
    {
        if((unsigned char)*p<32) return 0;
        if(*p!='\\')
        {
            int n = utf8_width(p);
            if(!n) return 0;
            while(n--) *dest++ = *p++;
            continue;
        }
        p++;
        if(*p!='u')
        {
            char* escapes = "\"\\/bfnrt";
            int i = 0;
            while(escapes[i] && escapes[i]!=*p) i++;
            if(!escapes[i]) return 0;
            *dest++ = "\"\\/\b\f\n\r\t"[i];
            p++;
            continue;
        }
        unsigned int code = hex4(++p);
        if(!code || code>0xFFFF) return 0;
        p += 4;
        if(code>=0xD800 && code<=0xDFFF)
        {
            if(code>0xDBFF || p[0]!='\\' || p[1]!='u') return 0;
            unsigned int low = hex4(p+2);
            if(low<0xDC00 || low>0xDFFF) return 0;
            p += 6;
            code = 0x10000+((code-0xD800)<<10)+(low-0xDC00);
        }
        if(code<128) *dest++ = code;
        else
        {
            if(code<0x800) *dest++ = 0xC0|(code>>6);
            else
            {
                if(code<0x10000) *dest++ = 0xE0|(code>>12);
                else
                {
                    *dest++ = 0xF0|(code>>18);
                    *dest++ = 0x80|((code>>12)&63);
                }
                *dest++ = 0x80|((code>>6)&63);
            }
            *dest++ = 0x80|(code&63);
        }
    }
    *dest = 0;
    return p+1;
}

static char* spaces(char* p)
{
    while(*p==' ' || *p=='\n' || *p=='\r' || *p=='\t') p++;
    return p;
}

static int digit(char c) { return c>='0' && c<='9'; }

static char* number(char* p)
{
    if(*p=='-') p++;
    if(!digit(*p)) return 0;
    if(*p=='0') p++;
    else while(digit(*p)) p++;
    if(*p=='.')
    {
        if(!digit(*++p)) return 0;
        while(digit(*p)) p++;
    }
    if(*p=='e' || *p=='E')
    {
        p++;
        if(*p=='-' || *p=='+') p++;
        if(!digit(*p)) return 0;
        while(digit(*p)) p++;
    }
    return p;
}

JSON* json_get(JSON* object,char* key)
{
    if(!object || object->type!='{') return 0;
    for(JSON* v=object->child;v;v=v->next)
        if(!strcmp(v->key,key)) return v;
    return 0;
}

typedef struct {
    JSON* next;
    unsigned int left;
} POOL;

static char* value(POOL* pool,char* p,JSON** result,unsigned int depth)
{
    if(!pool->left || depth>=16) return 0;
    JSON* node = pool->next++;
    pool->left--;
    *result = node;
    *node = (JSON){ .type = *p };
    if(*p=='"')
    {
        node->string = p+1;
        return decode(p+1);
    }
    if(*p!='{' && *p!='[')
    {
        if(!strncmp(p,"null",4) || !strncmp(p,"true",4)) return p+4;
        if(!strncmp(p,"false",5)) return p+5;
        node->type = '#';
        return number(p);
    }

    char close = *p=='{' ? '}' : ']';
    JSON** link = &node->child;
    p = spaces(p+1);
    if(*p==close) return p+1;
    for(;;)
    {
        char* key = 0;
        if(node->type=='{')
        {
            if(*p!='"') return 0;
            key = p+1;
            p = decode(key);
            if(!p || json_get(node,key)) return 0;
            p = spaces(p);
            if(*p!=':') return 0;
            p = spaces(p+1);
        }
        p = value(pool,p,link,depth+1);
        if(!p) return 0;
        (*link)->key = key;
        link = &(*link)->next;
        p = spaces(p);
        if(*p==close) return p+1;
        if(*p!=',') return 0;
        p = spaces(p+1);
    }
}

JSON* json_parse(char* input,unsigned int capacity,JSON* nodes,unsigned int count)
{
    unsigned int i = 0;
    while(i<capacity && input[i]) i++;
    if(i==capacity) return 0;
    POOL pool = {nodes,count};
    JSON* root;
    char* end = value(&pool,spaces(input),&root,0);
    return end && !*spaces(end) ? root : 0;
}

static void put(JSON_WRITER* out,char c)
{
    if(out->left<2) { out->left = 0; return; }
    *out->next++ = c;
    *out->next = 0;
    out->left--;
}

void json_raw(JSON_WRITER* out,char* fragment)
{
    while(out->left && *fragment) put(out,*fragment++);
}

void json_quote(JSON_WRITER* out,char* text)
{
    char* hex = "0123456789abcdef";
    put(out,'"');
    while(out->left && *text)
    {
        unsigned char c = *text;
        if(c=='\n') json_raw(out,"\\n");
        else if(c<32)
        {
            json_raw(out,"\\u00");
            put(out,hex[c>>4]);
            put(out,hex[c&15]);
        }
        else
        {
            int n = utf8_width(text);
            if(!n) { out->left = 0; return; }
            if(c=='"' || c=='\\') put(out,'\\');
            while(n--) put(out,*text++);
            continue;
        }
        text++;
    }
    put(out,'"');
}
