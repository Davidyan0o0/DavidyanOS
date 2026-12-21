/* Native, offline: cc -ffreestanding -I. scripts/test_ai.c kernel/ai.c
   kernel/lib/json.c kernel/lib/string.c -o test_ai */
#include "kernel/ai.h"
#include "kernel/console.h"
#include "kernel/lib/json.h"
#include "kernel/lib/string.h"
#include "kernel/memory/paging.h"
#include "kernel/net/https.h"
#include "kernel/shell.h"

#define CHECK(condition) do { if(!(condition)) return __LINE__; } while(0)
#define CALL(cmd) "{\"choices\":[{\"finish_reason\":\"tool_calls\",\"message\":{\"tool_calls\":[" \
    "{\"id\":\"call1\",\"type\":\"function\",\"function\":{\"name\":\"inspect_os\"," \
    "\"arguments\":\"{\\\"command\\\":\\\"" cmd "\\\"}\"}}]}}]}"
#define REPLY(s) "{\"choices\":[{\"message\":{\"content\":\"" s "\",\"reasoning_content\":\"private\"}}]}"

static unsigned char arena[48*PAGE_SIZE] __attribute__((aligned(4096)));
static unsigned int pages,live;
static char* replies[5];
static int posts,tools,messages;
static char output[512];
static char test_key[] = "offline-test-key";

void* vm_alloc(unsigned int n)
{
    if(n>48-pages) return 0;
    pages += n;
    live += n;
    return memset(arena+(pages-n)*PAGE_SIZE,0,n*PAGE_SIZE);
}

void vm_free(void* p,unsigned int n)
{
    (void)p;
    live -= n;
    if(!live) pages = 0;
}

void print(char* s)
{
    if(strlen(output)+strlen(s)<(int)sizeof(output)) memcpy(output+strlen(output),s,strlen(s)+1);
}
void println(char* s) { print(s); print("\n"); }
void print_uint(unsigned int n) { (void)n; }
char* https_error(void) { return "mock transport error"; }

int shell_inspect(char* command,char* out,unsigned int capacity)
{
    tools++;
    char data[] = "free: \"137\"\n";
    if(strcmp(command,"mem") || capacity<sizeof(data)) return 0;
    memcpy(out,data,sizeof(data));
    return 1;
}

int https_request(char* host,unsigned short port,char* path,char* key,char* body,char* out,unsigned int cap)
{
    static JSON nodes[256];
    if(strcmp(host,"integrate.api.nvidia.com") || port!=443 || strcmp(path,"/v1/chat/completions") ||
       strcmp(key,test_key) || (unsigned int)strlen(body)>=cap || posts>=5 || !replies[posts]) return -1;
    for(char* p=body;*p;p++) if(!strncmp(p,test_key,strlen(test_key))) return -1;
    memcpy(out,body,strlen(body)+1);
    JSON* root = json_parse(out,cap,nodes,256);
    JSON* model = json_get(root,"model");
    JSON* log = json_get(root,"messages");
    if(!model || !model->string || strcmp(model->string,AI_MODEL) || !log || log->type!='[') return -1;
    messages = 0;
    for(JSON* item=log->child;item;item=item->next)
    {
        messages++;
        JSON* role = json_get(item,"role");
        JSON* text = json_get(item,"content");
        if(!role || !role->string) return -1;
        if(!strcmp(role->string,"tool") && (!text || !text->string || strcmp(text->string,"free: \"137\"\n"))) return -1;
    }
    char* reply = replies[posts++];
    if((unsigned int)strlen(reply)>=cap) return -1;
    memcpy(out,reply,strlen(reply)+1);
    return 200;
}

static void query(char* reply)
{
    output[0] = posts = tools = 0;
    replies[0] = reply;
    ai_ask("cn check \"memory\"",test_key);
}

int main(void)
{
    replies[1] = REPLY("\\u53ef\\u7528 137");
    query(CALL("mem"));
    CHECK(posts==2 && tools==1 && messages==4);
    CHECK(!strcmp(output,"[AI] Reading mem\nAI: \xe5\x8f\xaf\xe7\x94\xa8 137\n"));
    query(REPLY("yes"));
    CHECK(posts==1 && messages==4 && !strcmp(output,"AI: yes\n"));
    ai_reset();
    CHECK(!live);
    query(CALL("dfs format erase"));
    CHECK(!tools && posts==1 && messages==2 && !strcmp(output,"AI: unsupported diagnostic.\n"));
    query(REPLY("offline-test-key"));
    CHECK(!strcmp(output,"AI: unsafe response.\n"));
    query("{\"choices\":[");
    CHECK(!strcmp(output,"AI: invalid response.\n"));
    for(int i=1;i<5;i++) replies[i] = CALL("mem");
    query(CALL("mem"));
    CHECK(posts==5 && tools==4 && !live);
    return 0;
}
