#include "kernel/net/https.h"
#include "kernel/net/config.h"
#include "kernel/net/tcp.h"
#include "kernel/arch/x86/rtc.h"
#include "kernel/memory/paging.h"
#include "kernel/lib/string.h"
#include "tls/roots.h"
#include <bearssl.h>
#include <cpuid.h>

extern const unsigned char _binary_roots_bin_start[],_binary_roots_bin_end[];

/* Anchor keys point into their decoders. Keep them alive through validation,
   without consuming the kernel stack or reserving memory between requests. */
typedef struct
{
    br_ssl_client_context client;
    br_x509_minimal_context verifier;
    br_sslio_context io;
    unsigned char buffer[BR_SSL_BUFSIZE_BIDI];
    br_x509_trust_anchor roots[ROOT_COUNT];
    br_x509_decoder_context cert[ROOT_COUNT];
    unsigned char names[ROOT_COUNT][512];
} TLS;

static char* error;

char* https_error(void) { return error ? error : "HTTPS failed"; }

static int fail(char* reason)
{
    error = reason;
    return -1;
}

static void append_name(void* ctx,const void* data,size_t n)
{
    br_x500_name* name = ctx;
    if(name->len+n<=512) memcpy(name->data+name->len,data,n);
    name->len += n;
}

static int load_roots(TLS* tls)
{
    const unsigned char* p = _binary_roots_bin_start;
    int count = 0;
    for(unsigned int i=0;i<ROOT_COUNT;i++)
    {
        if(_binary_roots_bin_end-p<2) return 0;
        unsigned int n = p[0]+256U*p[1];
        p += 2;
        if((size_t)(_binary_roots_bin_end-p)<n) return 0;
        br_x509_trust_anchor* root = &tls->roots[count];
        root->dn.data = tls->names[i];
        root->dn.len = 0;
        br_x509_decoder_context* cert = &tls->cert[i];
        br_x509_decoder_init(cert,append_name,&root->dn);
        br_x509_decoder_push(cert,p,n);
        p += n;
        br_x509_pkey* key = br_x509_decoder_get_pkey(cert);
        if(!key || !br_x509_decoder_isCA(cert) || !root->dn.len || root->dn.len>512) continue;
        root->pkey = *key;
        root->flags = BR_X509_TA_CA;
        count++;
    }
    return count;
}

static int set_clock(br_x509_minimal_context* verifier)
{
    static const unsigned char lengths[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    RTC_TIME t;
    rtc_read_time(&t);
    if(t.year<2000 || t.year>2099 || !t.month || t.month>12 || !t.day ||
       t.hour>23 || t.minute>59 || t.second>59) return 0;
    /* The RTC stores UTC in 2000..2099. BearSSL counts from 0000-01-01. */
    unsigned int y = t.year-2000,days = 730485 + 365*y + (y+3)/4;
    for(unsigned int m=1;m<=t.month;m++)
    {
        unsigned int n = lengths[m-1] + (m==2 && y%4==0);
        if(m<t.month) days += n;
        else if(t.day>n) return 0;
    }
    br_x509_minimal_set_time(verifier,days+t.day-1,t.hour*3600+t.minute*60+t.second);
    return 1;
}

static int seed_rng(br_ssl_engine_context* engine)
{
    unsigned int a,b,c,d,seed[12];
    if(!__get_cpuid(1,&a,&b,&c,&d) || !(c&bit_RDRND)) return 0;
    for(unsigned int i=0;i<sizeof(seed)/sizeof(*seed);i++)
    {
        unsigned char ok;
        int attempts = 10;
        do { asm volatile("rdrand %0; setc %1" : "=r"(seed[i]),"=qm"(ok) :: "cc"); }
        while(!ok && --attempts);
        if(!ok || (i && seed[i]==seed[i-1])) return 0;
    }
    br_ssl_engine_inject_entropy(engine,seed,sizeof(seed));
    memset(seed,0,sizeof(seed));
    return 1;
}

static int configure(TLS* tls,char* host)
{
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384
    };
    int count = load_roots(tls);
    if(!count) return fail("TLS trust store unavailable");
    br_ssl_client_init_full(&tls->client,&tls->verifier,tls->roots,count);
    br_x509_minimal_set_minrsa(&tls->verifier,256);
    br_x509_minimal_set_hash(&tls->verifier,br_sha1_ID,0);
    if(!set_clock(&tls->verifier)) return fail("Invalid UTC hardware clock");
    br_ssl_engine_context* engine = &tls->client.eng;
    br_ssl_engine_set_versions(engine,BR_TLS12,BR_TLS12);
    br_ssl_engine_set_suites(engine,suites,sizeof(suites)/sizeof(*suites));
    br_ssl_engine_add_flags(engine,BR_OPT_NO_RENEGOTIATION);
    br_ssl_engine_set_buffer(engine,tls->buffer,sizeof(tls->buffer),1);
    if(!seed_rng(engine)) return fail("TLS needs RDRAND; in QEMU use -cpu qemu32,+rdrand");
    if(!br_ssl_client_reset(&tls->client,host,0)) return fail("TLS initialization failed");
    br_sslio_init(&tls->io,engine,tcp_read,0,tcp_write,0);
    return 1;
}

static char* decimal(unsigned int value,char buf[11])
{
    char* p = buf+10;
    *p = 0;
    do { *--p = '0'+value%10; value /= 10; } while(value);
    return p;
}

static int write_request(br_sslio_context* io,char* host,unsigned short port,char* path,
                         char* token,char* body)
{
    char service[11],size[11];
    char* parts[] = {
        body ? "POST " : "GET ",path," HTTP/1.1\r\nHost: ",host,
        port==443 ? "" : ":",port==443 ? "" : decimal(port,service),
        "\r\nConnection: close\r\nAccept-Encoding: identity\r\nUser-Agent: DavidyanOS\r\n",
        token ? "Authorization: Bearer " : "",token ? token : "",token ? "\r\n" : "",
        body ? "Content-Type: application/json\r\nAccept: application/json\r\nContent-Length: " : "",
        body ? decimal(strlen(body),size) : "",body ? "\r\n" : "","\r\n",body ? body : ""
    };
    for(unsigned int i=0;i<sizeof(parts)/sizeof(*parts);i++)
        if(br_sslio_write_all(io,parts[i],strlen(parts[i]))<0) return -1;
    return br_sslio_flush(io);
}

static int read_line(br_sslio_context* io,char* line,unsigned int capacity)
{
    for(unsigned int i=0;i<capacity;i++)
    {
        char c;
        if(br_sslio_read(io,&c,1)!=1) return 0;
        if(c=='\r')
        {
            line[i] = 0;
            return br_sslio_read(io,&c,1)==1 && c=='\n';
        }
        if((unsigned char)c<32 && c!='\t') return 0;
        line[i] = c;
    }
    return 0;
}

static int number(char* text,unsigned int base,unsigned int* value)
{
    unsigned int n = 0;
    char* p = text;
    while(*p)
    {
        char c = *p|32;
        unsigned int d;
        if(*p>='0' && *p<='9') d = *p-'0';
        else if(base==16 && c>='a' && c<='f') d = c-'a'+10;
        else break;
        if(n>(~0U-d)/base) return 0;
        n = n*base+d;
        p++;
    }
    if(p==text) return 0;
    while(*p==' ' || *p=='\t') p++;
    *value = n;
    return !*p || (base==16 && *p==';');
}

static int read_response(br_sslio_context* io,char* out,unsigned int capacity)
{
    char line[2048];
    unsigned int length = 0,used = 0;
    int sized = 0,chunked = 0;
    if(!read_line(io,line,sizeof(line)) || strlen(line)<12 ||
       (strncmp(line,"HTTP/1.1 ",9) && strncmp(line,"HTTP/1.0 ",9))) return -1;
    int status = 0;
    for(int i=9;i<12;i++)
    {
        if(line[i]<'0' || line[i]>'9') return -1;
        status = status*10+line[i]-'0';
    }
    if(status<200 || status>=600 || (line[12] && line[12]!=' ')) return -1;
    for(int i=0;;i++)
    {
        if(i>=100 || !read_line(io,line,sizeof(line))) return -1;
        if(!line[0]) break;
        char* p = line;
        while(*p && *p!=':')
        {
            if(*p<=' ') return -1;
            if(*p>='A' && *p<='Z') *p += 32;
            p++;
        }
        if(p==line || !*p) return -1;
        *p++ = 0;
        while(*p==' ' || *p=='\t') p++;
        if(!strcmp(line,"content-length"))
        {
            if(sized || chunked || !number(p,10,&length)) return -1;
            sized = 1;
        }
        else if(!strcmp(line,"transfer-encoding"))
        {
            for(char* q=p;*q;q++) if(*q>='A' && *q<='Z') *q += 32;
            if(chunked || sized || strcmp(p,"chunked")) return -1;
            chunked = 1;
        }
        else if(!strcmp(line,"content-encoding") && strcmp(p,"identity")) return -1;
    }
    if(status==204 || status==304) return status;
    if(sized || chunked)
    {
        do
        {
            if(chunked)
            {
                if(!read_line(io,line,sizeof(line)) || !number(line,16,&length)) return -1;
                if(!length)
                {
                    for(int i=0;;i++)
                    {
                        if(i>=100 || !read_line(io,line,sizeof(line))) return -1;
                        if(!line[0]) break;
                    }
                    break;
                }
            }
            if(length>=capacity-used) return fail("HTTPS body too large");
            if(br_sslio_read_all(io,out+used,length)<0) return -1;
            used += length;
            if(chunked && !read_line(io,line,1)) return -1;
        } while(chunked);
    }
    else
    {
        /* Without explicit framing only an authenticated TLS close is EOF. */
        for(;;)
        {
            int n = br_sslio_read(io,out+used,capacity-used);
            if(n<0)
            {
                if(br_ssl_engine_last_error(io->engine)!=BR_ERR_OK) return -1;
                break;
            }
            used += n;
            if(used>=capacity) return fail("HTTPS body too large");
        }
    }
    out[used] = 0;
    if((unsigned int)strlen(out)!=used) return fail("Non-text HTTPS body");
    return status;
}

static char* transport_error(int code,char* early_close)
{
    switch(code)
    {
        case BR_ERR_X509_EXPIRED: return "Certificate outside validity period; check UTC date/time";
        case BR_ERR_X509_BAD_SERVER_NAME: return "Certificate hostname mismatch";
        case BR_ERR_X509_NOT_TRUSTED: return "Untrusted certificate chain";
        case BR_ERR_OK: return "Invalid or incomplete HTTPS response";
        case BR_ERR_IO:
            switch(tcp_last_error())
            {
                case HTTP_ERR_CANCELLED: return "HTTPS cancelled";
                case HTTP_ERR_TIMEOUT: return "HTTPS timed out";
                case HTTP_ERR_RESET: return "HTTPS connection refused or reset";
                case HTTP_ERR_EMPTY: return early_close;
                case HTTP_ERR_NETWORK: return "HTTPS network error; check link and gateway with net";
                default: return "HTTPS stream unavailable";
            }
        default: return "TLS handshake, certificate or record verification failed";
    }
}

/* An empty BearSSL flush drives the handshake before any HTTP bytes are
   queued. Only this phase is safe to retry, never a possibly billed POST. */
static int connect_tls(TLS* tls,char* host,IPV4_ADDR target,unsigned short port)
{
    for(int attempt=0;;attempt++)
    {
        if(configure(tls,host)<0) return -1;
        int code = BR_ERR_IO;
        if(tcp_connect(target,port)>0)
        {
            if(br_sslio_flush(&tls->io)==0) return 1;
            code = br_ssl_engine_last_error(&tls->client.eng);
            tcp_close();
        }
        int cause = tcp_last_error();
        if(attempt || code!=BR_ERR_IO || (cause!=HTTP_ERR_EMPTY && cause!=HTTP_ERR_RESET))
            return fail(transport_error(code,"Peer closed during TLS handshake"));
        memset(tls,0,sizeof(*tls));
    }
}

int https_request(char* host,unsigned short port,char* path,char* token,char* body,
                  char* response,unsigned int capacity)
{
    IPV4_ADDR target;
    error = 0;
    if(response && capacity) *response = 0;
    if(!response || !capacity || !port || !host || !*host || !path || *path!='/' ||
       net_parse_ipv4(host,&target)) return fail("HTTPS requires a DNS hostname and path");
    for(char* p=path;*p;p++) if(*p<'!' || *p>'~') return fail("Invalid HTTPS path");
    if(token)
    {
        if(!body || !*token || port!=443 || strcmp(host,"integrate.api.nvidia.com") ||
           strcmp(path,"/v1/chat/completions")) return fail("Invalid authorization target");
        for(char* p=token;*p;p++) if(*p<'!' || *p>'~') return fail("Invalid key");
    }
    NET_DEVICE* dev = net_get_device();
    if(!dev->hardware) return fail("Network unavailable: no supported NIC; run net");
    if(!dev->enabled) return fail("Network disabled; run link up");
    if(!dev->link_up) return fail("No Ethernet link; check cable or VM adapter");
    if(!ip_bits(dev->ip) && !net_dhcp_refresh()) return fail("No IPv4 address; check dhcp and net");
    if(!net_dns_resolve(host,&target)) return fail("DNS failed; check dhcp and net");
    if(!same_subnet(target,dev->ip,dev->netmask) && !ip_bits(dev->gateway))
        return fail("No gateway; check dhcp and net");
    unsigned int pages = (sizeof(TLS)+PAGE_SIZE-1)/PAGE_SIZE;
    TLS* tls = vm_alloc(pages);
    if(!tls) return fail("Not enough memory for TLS");
    int status = connect_tls(tls,host,target,port);
    if(status>0)
    {
        int sent = write_request(&tls->io,host,port,path,token,body)==0;
        status = sent ? read_response(&tls->io,response,capacity) : -1;
        if(status<0 && !error)
            error = transport_error(br_ssl_engine_last_error(&tls->client.eng),
                sent ? "Peer closed before complete HTTPS response" : "Peer closed while sending HTTPS request");
        tcp_close();
    }
    if(status<0) *response = 0;
    memset(tls,0,sizeof(*tls));
    vm_free(tls,pages);
    return status;
}
