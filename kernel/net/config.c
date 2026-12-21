#include "kernel/net/config.h"

#include "kernel/arch/x86/timer.h"
#include "kernel/lib/string.h"

#define DHCP_COOKIE 0x63825363U
#define DHCP_DISCOVER 1
#define DHCP_OFFER 2
#define DHCP_REQUEST 3
#define DHCP_ACK 5
#define DHCP_NAK 6

typedef struct
{
    unsigned int xid;
    IPV4_ADDR server;
    IPV4_ADDR ip;
    IPV4_ADDR mask;
    IPV4_ADDR gateway;
    IPV4_ADDR dns;
} DHCP_LEASE;

static unsigned int transaction_id(void)
{
    static unsigned int serial;
    return timer_get_ticks() + ++serial;
}

static unsigned int get32(unsigned char* data)
{
    return ((unsigned int)get16(data)<<16) | get16(data+2);
}

static void put32(unsigned char* data,unsigned int value)
{
    put16(data,0,value>>16);
    put16(data,2,value);
}

static int equal_bytes(unsigned char* a,unsigned char* b,unsigned int length)
{
    unsigned int i;
    for(i=0;i<length;i++) if(a[i]!=b[i]) return 0;
    return 1;
}

/* A directly attached DHCP server, no relay. The mask must leave both
   network and host bits, including room for a host and a router. */
static int valid_lease(DHCP_LEASE* lease)
{
    IPV4_ADDR ip = lease->ip,mask = lease->mask;
    unsigned int hosts = ~ip_bits(mask);
    if(hosts<3 || !ip_bits(mask) || (hosts & (hosts+1))) return 0;
    if(!valid_host(ip,ip,mask) || same_ip(ip,lease->server) ||
       !same_subnet(lease->server,ip,mask) || !valid_host(lease->server,ip,mask)) return 0;
    if(ip_bits(lease->gateway) && (same_ip(ip,lease->gateway) ||
       !same_subnet(lease->gateway,ip,mask) || !valid_host(lease->gateway,ip,mask))) return 0;
    return !ip_bits(lease->dns) || (valid_host(lease->dns,ip,mask) && !same_ip(ip,lease->dns));
}

static int dhcp_reply(void* state,IPV4_ADDR source,IPV4_ADDR target,
                      unsigned char* data,unsigned int length)
{
    DHCP_LEASE* selected = state;
    DHCP_LEASE reply = {0};
    unsigned int pos = 240,type = 0,seconds = 0,code = 0,size;
    if(length<240 || data[0]!=2 || data[1]!=1 || data[2]!=6 ||
       get32(data+4)!=selected->xid || get32(data+24) ||
       !equal_bytes(data+28,net_get_device()->mac,6) || get32(data+236)!=DHCP_COOKIE) return 0;
    reply.xid = selected->xid;
    reply.ip = read_ip(data+16);
    if(ip_bits(target)!=0xFFFFFFFFU && !same_ip(target,reply.ip)) return 0;

    while(pos<length)
    {
        code = data[pos++];
        if(code==255) break;
        if(!code) continue;
        if(pos==length) return 0;
        size = data[pos++];
        if(size>length-pos) return 0;
        /* Reject duplicate or malformed parameters. Router/DNS lists
           contain one or more addresses; this stack uses the first. */
        switch(code)
        {
            case 53:
                if(type || size!=1 || !data[pos]) return 0;
                type = data[pos];
                break;
            case 54:
                if(ip_bits(reply.server) || size!=4 || !get32(data+pos)) return 0;
                reply.server = read_ip(data+pos);
                break;
            case 51:
                if(seconds || size!=4 || !get32(data+pos)) return 0;
                seconds = get32(data+pos);
                break;
            case 1:
                if(ip_bits(reply.mask) || size!=4 || !get32(data+pos)) return 0;
                reply.mask = read_ip(data+pos);
                break;
            case 3:
            case 6:
            {
                IPV4_ADDR* option = code==3 ? &reply.gateway : &reply.dns;
                if(ip_bits(*option) || !size || size%4 || !get32(data+pos)) return 0;
                *option = read_ip(data+pos);
                break;
            }
            case 52: return 0; /* Option overload not supported. */
        }
        pos += size;
    }
    if(code!=255 || !ip_bits(reply.server) || !same_ip(source,reply.server)) return 0;
    if(ip_bits(selected->server))
    {
        if(!same_ip(source,selected->server)) return 0;
        if(type==DHCP_NAK) return -1;
        if(type!=DHCP_ACK || !same_ip(reply.ip,selected->ip)) return 0;
    }
    else if(type!=DHCP_OFFER) return 0;
    if(!seconds || !valid_lease(&reply)) return 0;
    *selected = reply;
    return 1;
}

static int dhcp_exchange(DHCP_LEASE* lease,unsigned char type)
{
    unsigned char packet[300] = {0};
    unsigned int pos = 240;
    packet[0] = 1; /* BOOTREQUEST, Ethernet */
    packet[1] = 1;
    packet[2] = 6;
    put32(packet+4,lease->xid);
    put16(packet,10,0x8000); /* Request broadcast replies. */
    memcpy(packet+28,net_get_device()->mac,6);
    put32(packet+236,DHCP_COOKIE);
    packet[pos++] = 53;
    packet[pos++] = 1;
    packet[pos++] = type;
    if(type==DHCP_REQUEST)
    {
        packet[pos++] = 50;
        packet[pos++] = 4;
        write_ip(packet+pos,lease->ip);
        pos += 4;
        packet[pos++] = 54;
        packet[pos++] = 4;
        write_ip(packet+pos,lease->server);
        pos += 4;
    }
    packet[pos++] = 55;
    packet[pos++] = 4;
    packet[pos++] = 1;
    packet[pos++] = 3;
    packet[pos++] = 6;
    packet[pos++] = 51;
    packet[pos] = 255;
    return net_udp_exchange((IPV4_ADDR){255,255,255,255},DHCP_SERVER_PORT,DHCP_CLIENT_PORT,
                            packet,sizeof(packet),dhcp_reply,lease);
}

int net_dhcp_refresh(void)
{
    DHCP_LEASE lease = {0};
    NET_DEVICE* device = net_get_device();
    lease.xid = transaction_id();
    if(!dhcp_exchange(&lease,DHCP_DISCOVER) || !dhcp_exchange(&lease,DHCP_REQUEST)) return 0;

    /* No polling or intermediate changes between validating the ACK and
       installing it. Restricted QEMU networks can omit router and DNS. */
    if(!same_ip(device->ip,lease.ip) || !same_ip(device->netmask,lease.mask)) net_set_ip(lease.ip);
    device->netmask = lease.mask;
    device->gateway = lease.gateway;
    device->dns = lease.dns;
    return 1;
}

#define DNS_NAME_MAX 255
#define DNS_HEADER 12
#define DNS_A 1
#define DNS_CNAME 5
#define DNS_IN 1

typedef struct
{
    unsigned char packet[DNS_HEADER+DNS_NAME_MAX+4];
    unsigned int name_length;
    IPV4_ADDR answer;
} DNS_QUERY;

typedef struct
{
    unsigned char* data;
    unsigned int length;
    unsigned char boundaries[(NET_UDP_MAX+7)/8];
} DNS_MESSAGE;

static unsigned char lower(unsigned char c)
{
    return c>='A' && c<='Z' ? c+('a'-'A') : c;
}

static int alias(char* name,char* local)
{
    while(*local) if(lower(*name++)!=*local++) return 0;
    return !*name || (*name=='.' && !name[1]);
}

int net_dns_local(char* name,IPV4_ADDR* out)
{
    if(!name || !out) return 0;
    if(alias(name,"localhost") || alias(name,"os.local")) *out = (IPV4_ADDR){127,0,0,1};
    else if(alias(name,"gateway.local")) *out = net_get_device()->gateway;
    else return 0;
    return 1;
}

static unsigned int encode_name(char* name,unsigned char* out)
{
    unsigned int pos = 0,label;
    unsigned char c;
    while(*name)
    {
        label = pos++;
        while(*name && *name!='.')
        {
            c = lower(*name++);
            if(pos>=DNS_NAME_MAX-1 || pos-label>63 ||
               !((c>='a' && c<='z') || (c>='0' && c<='9') || c=='-')) return 0;
            out[pos++] = c;
        }
        if(pos==label+1 || out[label+1]=='-' || out[pos-1]=='-') return 0;
        out[label] = pos-label-1;
        if(*name) name++; /* Optional final dot. */
    }
    if(!pos) return 0;
    out[pos++] = 0;
    return pos;
}

/* Decode to lower-case, length-prefixed labels, not a dotted C string.
   A pointer must refer to an earlier, already parsed label boundary.
   Only the original encoding advances the caller's cursor. */
static unsigned int decode_name(DNS_MESSAGE* msg,unsigned int* offset,unsigned char* out)
{
    unsigned int pos = *offset,limit = pos,used = 0,jumps = 0,n,next;
    unsigned char* data = msg->data;
    while(pos<msg->length)
    {
        msg->boundaries[pos/8] |= 1U<<(pos%8);
        n = data[pos];
        if((n&0xC0)==0xC0)
        {
            if(pos+2>msg->length || ++jumps>16) return 0;
            next = get16(data+pos)&0x3FFF;
            if(next>=limit || !(msg->boundaries[next/8] & (1U<<(next%8)))) return 0;
            if(jumps==1) *offset = pos+2;
            pos = limit = next;
            continue;
        }
        if(n>63 || pos+1+n>msg->length || used+1+n>DNS_NAME_MAX) return 0;
        out[used++] = n;
        pos++;
        if(!n)
        {
            if(!jumps) *offset = pos;
            return used;
        }
        while(n--) out[used++] = lower(data[pos++]);
    }
    return 0;
}

static int dns_reply(void* state,IPV4_ADDR source,IPV4_ADDR target,
                     unsigned char* data,unsigned int length)
{
    DNS_QUERY* query = state;
    DNS_MESSAGE msg = {data,length,{0}};
    unsigned char wanted[DNS_NAME_MAX],owner[DNS_NAME_MAX],canonical[DNS_NAME_MAX];
    unsigned int pos = DNS_HEADER,start,wanted_len,answers,records,hop,i,flags;
    (void)source; /* Endpoint and UDP checks are done before dispatch. */
    (void)target;
    if(length<DNS_HEADER || length>NET_UDP_MAX || get16(data)!=get16(query->packet)) return 0;
    flags = get16(data+2);
    /* Standard response only: no truncation, reserved Z bit or other opcode. */
    if((flags&0xFA40)!=0x8000 || get16(data+4)!=1) return 0;
    wanted_len = decode_name(&msg,&pos,wanted);
    if(wanted_len!=query->name_length || !equal_bytes(wanted,query->packet+DNS_HEADER,wanted_len) ||
       pos+4>length || get16(data+pos)!=DNS_A || get16(data+pos+2)!=DNS_IN) return 0;
    answers = get16(data+6);
    if((flags&15) || !answers) return -1;
    records = answers + get16(data+8) + get16(data+10);
    start = pos+4;
    if(records>(length-start)/11) return 0;

    /* Validate the whole packet before returning an address. Only answer
       records count. Rescan them for up to eight in-packet CNAME links so
       the address can precede the CNAME, without recursion or more I/O. */
    for(hop=0;hop<=8;hop++)
    {
        unsigned int cname_len = 0;
        IPV4_ADDR address = {0};
        int found = 0;
        pos = start;
        for(i=0;i<records;i++)
        {
            unsigned int n = decode_name(&msg,&pos,owner);
            unsigned int type,cls,size,end;
            int match;
            if(!n || pos+10>length) return 0;
            type = get16(data+pos);
            cls = get16(data+pos+2);
            size = get16(data+pos+8);
            pos += 10;
            end = pos+size;
            if(end>length) return 0;
            match = i<answers && cls==DNS_IN && n==wanted_len && equal_bytes(owner,wanted,n);
            if(type==DNS_A && cls==DNS_IN)
            {
                if(size!=4) return 0;
                if(match && !found)
                {
                    address = read_ip(data+pos);
                    found = 1;
                }
            }
            else if(type==DNS_CNAME || type==2 || type==12) /* Also NS and PTR targets. */
            {
                n = decode_name(&msg,&pos,owner);
                if(!n || pos!=end) return 0;
                if(type==DNS_CNAME && match)
                {
                    if(cname_len) return 0;
                    memcpy(canonical,owner,n);
                    cname_len = n;
                }
            }
            pos = end;
        }
        if(!hop && pos!=length) return 0;
        if(found && !cname_len)
        {
            query->answer = address;
            return 1;
        }
        if(found || !cname_len) return 0;
        memcpy(wanted,canonical,cname_len);
        wanted_len = cname_len;
        records = answers;
    }
    return 0;
}

int net_dns_query(char* name,IPV4_ADDR server,unsigned short port,IPV4_ADDR* out)
{
    DNS_QUERY query = {0};
    unsigned int pos;
    if(!name || !port || !out) return 0;
    query.name_length = encode_name(name,query.packet+DNS_HEADER);
    if(!query.name_length) return 0;
    put16(query.packet,0,transaction_id());
    put16(query.packet,2,0x0100); /* Recursion desired. */
    put16(query.packet,4,1);
    pos = DNS_HEADER+query.name_length;
    put16(query.packet,pos,DNS_A);
    put16(query.packet,pos+2,DNS_IN);
    if(!net_udp_exchange(server,port,0,query.packet,pos+4,dns_reply,&query)) return 0;
    *out = query.answer;
    return 1;
}

int net_dns_resolve(char* name,IPV4_ADDR* out)
{
    return net_dns_local(name,out) || net_dns_query(name,net_get_device()->dns,53,out);
}
