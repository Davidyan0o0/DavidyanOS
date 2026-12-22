#include "kernel/net/net.h"
#include "kernel/net/config.h"
#include "kernel/net/tcp.h"

#include "kernel/arch/x86/timer.h"
#include "kernel/console.h"
#include "kernel/lib/string.h"

#define ARP_SLOTS 8
#define SOCKET_SLOTS 8
#define UDP_QUEUE_SIZE 6
#define UDP_SOURCE_PORT 40000
#define ICMP_ECHO_ID 0x444F
#define ICMP_ECHO_LENGTH 12

typedef struct
{
    unsigned short port;
    unsigned short length;
    unsigned char data[NET_UDP_MAX];
} UDP_DATAGRAM;

static NET_DEVICE device;
static int dhcp_pending;
static ARP_ENTRY arp_table[ARP_SLOTS];
static NET_SOCKET sockets[SOCKET_SLOTS];
static unsigned short ip_id;
static unsigned char broadcast[6] = {255,255,255,255,255,255};

/* Shared FIFO. Move pointers, not whole datagrams, on read or close. */
static UDP_DATAGRAM datagrams[UDP_QUEUE_SIZE];
static UDP_DATAGRAM* queue[UDP_QUEUE_SIZE];
static unsigned int queued;

static struct
{
    IPV4_ADDR server;
    unsigned short port;
    unsigned short local;
    UDP_CHECK check;
    void* state;
    int result;
} client;

static struct
{
    IPV4_ADDR target;
    unsigned int started;
    unsigned short sequence;
    unsigned char waiting;
    unsigned char ttl;
} echo;

static int same_mac(unsigned char* a,unsigned char* b)
{
    unsigned int i;
    for(i=0;i<6;i++)
    {
        if(a[i]!=b[i]) return 0;
    }
    return 1;
}

static int on_link(IPV4_ADDR ip)
{
    return same_subnet(ip,device.ip,device.netmask);
}

static int unicast(IPV4_ADDR ip)
{
    return valid_host(ip,device.ip,device.netmask);
}

static unsigned short checksum(unsigned char* data,unsigned int length,unsigned int sum)
{
    while(length>=2)
    {
        sum += get16(data);
        data += 2;
        length -= 2;
    }
    if(length) sum += (unsigned int)data[0]<<8;
    while(sum>>16) sum = (sum&0xFFFF)+(sum>>16);
    return (unsigned short)~sum;
}

static unsigned short udp_checksum(unsigned char* ip,unsigned char* udp,unsigned int length)
{
    unsigned int sum = get16(ip+12)+get16(ip+14)+get16(ip+16)+get16(ip+18);
    return checksum(udp,length,sum+17+length);
}

void net_init()
{
    unsigned int i;

    memset(&device,0,sizeof(NET_DEVICE));
    memcpy(device.name,"net0",5);
    memset(&echo,0,sizeof(echo));
    memset(sockets,0,sizeof(sockets));
    for(i=0;i<UDP_QUEUE_SIZE;i++)
    {
        queue[i] = &datagrams[i];
    }
    device.hardware = nic_init(device.mac);
    net_set_link(1);
    dhcp_pending = device.hardware!=0;
    if(device.hardware==&ne2k_driver)
    {
        /* Keep the original QEMU user-network defaults only on ISA. */
        net_set_ip((IPV4_ADDR){10,0,2,15});
        device.netmask = (IPV4_ADDR){255,255,255,0};
        device.gateway = (IPV4_ADDR){10,0,2,2};
        device.dns = (IPV4_ADDR){10,0,2,3};
    }
}

void net_service(void)
{
    /* Boot precedes STI. DHCP needs the PIT and calls net_poll itself. */
    net_poll();
    if(dhcp_pending && device.link_up)
    {
        dhcp_pending = 0;
        net_dhcp_refresh();
    }
}

static NET_SOCKET* bound_socket(unsigned short port)
{
    unsigned int i;
    for(i=0;i<SOCKET_SLOTS;i++)
    {
        if(sockets[i].used && sockets[i].port==port)
        {
            return &sockets[i];
        }
    }
    return 0;
}

int net_socket_open(unsigned short port,char* protocol)
{
    unsigned int i;
    if(!port || !protocol || strcmp(protocol,"udp")!=0 || bound_socket(port))
    {
        return 0;
    }
    for(i=0;i<SOCKET_SLOTS;i++)
    {
        if(!sockets[i].used)
        {
            sockets[i].used = 1;
            sockets[i].port = port;
            memcpy(sockets[i].protocol,"udp",4);
            memcpy(sockets[i].state,"BOUND",6);
            return 1;
        }
    }

    return 0;
}

static void dequeue(unsigned int index)
{
    UDP_DATAGRAM* packet = queue[index];
    queued--;
    for(;index<queued;index++)
    {
        queue[index] = queue[index+1];
    }
    queue[queued] = packet;
}

int net_socket_close(unsigned short port)
{
    unsigned int i;
    NET_SOCKET* socket = bound_socket(port);
    if(!socket) return 0;
    for(i=queued;i>0;i--)
    {
        if(queue[i-1]->port==port) dequeue(i-1);
    }
    memset(socket,0,sizeof(NET_SOCKET));
    return 1;
}

int net_udp_read(unsigned short port,char* buffer,unsigned int capacity)
{
    unsigned int i,length;
    if(!buffer || !capacity) return -2;
    buffer[0] = 0;
    if(!bound_socket(port)) return -2;
    for(i=0;i<queued;i++)
    {
        if(queue[i]->port==port)
        {
            length = queue[i]->length;
            if(length>=capacity) length = capacity-1;
            memcpy(buffer,queue[i]->data,length);
            buffer[length] = 0;
            dequeue(i);
            return (int)length;
        }
    }
    return -1;
}

NET_SOCKET* net_get_socket(unsigned int index)
{
    unsigned int i;
    unsigned int seen = 0;

    for(i=0;i<SOCKET_SLOTS;i++)
    {
        if(sockets[i].used)
        {
            if(seen==index)
            {
                return &sockets[i];
            }

            seen++;
        }
    }

    return 0;
}

unsigned int net_socket_count()
{
    unsigned int i;
    unsigned int count = 0;

    for(i=0;i<SOCKET_SLOTS;i++)
    {
        if(sockets[i].used)
        {
            count++;
        }
    }

    return count;
}

static void update_link(void)
{
    int up = device.enabled && (!device.hardware->carrier || device.hardware->carrier());
    if(device.link_up && !up)
    {
        memset(arp_table,0,sizeof(arp_table));
        queued = 0;
    }
    device.link_up = up;
}

NET_DEVICE* net_get_device()
{
    update_link();
    return &device;
}

void net_set_link(unsigned int up)
{
    device.enabled = up && device.hardware;
    update_link();
}

void net_set_ip(IPV4_ADDR ip)
{
    dhcp_pending = 0;
    device.ip = ip;
    memset(arp_table,0,sizeof(arp_table));
    queued = 0;
}

void net_set_gateway(IPV4_ADDR gateway)
{
    device.gateway = gateway;
}

ARP_ENTRY* net_get_arp(unsigned int index)
{
    unsigned int i;
    unsigned int seen = 0;

    for(i=0;i<ARP_SLOTS;i++)
    {
        if(arp_table[i].used)
        {
            if(seen==index)
            {
                return &arp_table[i];
            }

            seen++;
        }
    }

    return 0;
}

unsigned int net_arp_count()
{
    unsigned int i;
    unsigned int count = 0;

    for(i=0;i<ARP_SLOTS;i++)
    {
        if(arp_table[i].used)
        {
            count++;
        }
    }

    return count;
}

static ARP_ENTRY* arp_lookup(IPV4_ADDR ip)
{
    unsigned int i;
    for(i=0;i<ARP_SLOTS;i++)
    {
        if(arp_table[i].used && same_ip(arp_table[i].ip,ip))
        {
            return &arp_table[i];
        }
    }
    return 0;
}

static int arp_store(IPV4_ADDR ip,unsigned char* mac)
{
    char* hex = "0123456789abcdef";
    unsigned int i,now = timer_get_ticks();
    ARP_ENTRY* entry;

    if(!on_link(ip) || !unicast(ip) || same_ip(ip,device.ip) ||
       !valid_mac(mac) || same_mac(mac,device.mac))
    {
        return 0;
    }
    entry = arp_lookup(ip);
    if(!entry)
    {
        entry = &arp_table[0];
        for(i=0;i<ARP_SLOTS;i++)
        {
            if(!arp_table[i].used)
            {
                entry = &arp_table[i];
                break;
            }
            if(now-arp_table[i].updated>now-entry->updated) entry = &arp_table[i];
        }
    }
    entry->used = 1;
    entry->ip = ip;
    entry->updated = now;
    memcpy(entry->address,mac,6);
    for(i=0;i<6;i++)
    {
        entry->mac[3*i] = hex[mac[i]>>4];
        entry->mac[3*i+1] = hex[mac[i]&15];
        entry->mac[3*i+2] = i==5 ? 0 : ':';
    }
    return 1;
}

static int hex_digit(char c)
{
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    if(c>='A' && c<='F') return c-'A'+10;
    return -1;
}

int net_arp_add(IPV4_ADDR ip,char* mac)
{
    unsigned char address[6];
    unsigned int i;
    int hi,lo;
    if(!mac || strlen(mac)!=17) return 0;
    for(i=0;i<6;i++)
    {
        hi = hex_digit(mac[3*i]);
        lo = hex_digit(mac[3*i+1]);
        if(hi<0 || lo<0 || (i<5 && mac[3*i+2]!=':')) return 0;
        address[i] = (hi<<4)|lo;
    }
    return arp_store(ip,address);
}

void net_print_ip(IPV4_ADDR ip)
{
    print_uint(ip.a);
    print(".");
    print_uint(ip.b);
    print(".");
    print_uint(ip.c);
    print(".");
    print_uint(ip.d);
}

static int parse_octet(char** text,unsigned char* out)
{
    unsigned int value = 0;
    unsigned int digits = 0;

    while(**text>='0' && **text<='9')
    {
        value = value*10 + (**text-'0');
        (*text)++;
        digits++;

        if(value>255)
        {
            return 0;
        }
    }

    if(digits==0)
    {
        return 0;
    }

    *out = (unsigned char)value;
    return 1;
}

int net_parse_ipv4(char* text,IPV4_ADDR* out)
{
    if(!parse_octet(&text,&out->a) || *text!='.') return 0;
    text++;
    if(!parse_octet(&text,&out->b) || *text!='.') return 0;
    text++;
    if(!parse_octet(&text,&out->c) || *text!='.') return 0;
    text++;
    if(!parse_octet(&text,&out->d) || *text!=0) return 0;
    return 1;
}

static void ethernet_header(unsigned char* frame,unsigned char* dest,unsigned short type)
{
    memcpy(frame,dest,6);
    memcpy(frame+6,device.mac,6);
    put16(frame,12,type);
}

static int transmit(unsigned char* frame,unsigned int length)
{
    if(!device.link_up || !device.hardware->send(frame,length))
    {
        device.dropped_packets++;
        return 0;
    }
    device.tx_packets++;
    return 1;
}

int net_send_raw_demo(char* payload)
{
    unsigned char frame[ETH_FRAME_MAX];
    unsigned int length = strlen(payload);
    if(!length || length>sizeof(frame)-14) return 0;
    ethernet_header(frame,broadcast,0x88B5);
    memcpy(frame+14,payload,length);
    return transmit(frame,14+length);
}

static int send_arp(IPV4_ADDR target,unsigned char* reply_mac)
{
    unsigned char frame[42];
    ethernet_header(frame,reply_mac ? reply_mac : broadcast,0x0806);
    put16(frame,14,1);
    put16(frame,16,0x0800);
    frame[18] = 6;
    frame[19] = 4;
    put16(frame,20,reply_mac ? 2 : 1);
    memcpy(frame+22,device.mac,6);
    write_ip(frame+28,device.ip);
    if(reply_mac) memcpy(frame+32,reply_mac,6);
    else memset(frame+32,0,6);
    write_ip(frame+38,target);
    return transmit(frame,sizeof(frame));
}

int net_send_arp_request(IPV4_ADDR target)
{
    if(!unicast(device.ip) || !on_link(target) || !unicast(target) || same_ip(target,device.ip))
    {
        return 0;
    }
    return send_arp(target,0);
}

static int receive_arp(unsigned char* frame,unsigned int length)
{
    unsigned short operation;
    IPV4_ADDR sender;
    if(length<42 || get16(frame+14)!=1 || get16(frame+16)!=0x0800 ||
       frame[18]!=6 || frame[19]!=4 || !same_mac(frame+6,frame+22) ||
       !same_ip(read_ip(frame+38),device.ip))
    {
        return 0;
    }
    operation = get16(frame+20);
    if(operation!=1 && !(operation==2 && same_mac(frame+32,device.mac)))
    {
        return 0;
    }
    sender = read_ip(frame+28);
    if(!arp_store(sender,frame+22)) return 0;
    if(operation==1) send_arp(sender,frame+22);
    return 1;
}

/* Only called by foreground sends, never from net_poll. Wait for at most one
   second, retrying once. The unmasked PIT wakes the CPU every 10 ms. */
static unsigned char* resolve(IPV4_ADDR target)
{
    ARP_ENTRY* entry;
    unsigned int attempt,started;
    IPV4_ADDR hop = on_link(target) ? target : device.gateway;

    if(!device.link_up || !unicast(device.ip) || !unicast(target) || same_ip(target,device.ip))
    {
        return 0;
    }
    entry = arp_lookup(hop);
    if(entry) return entry->address;
    for(attempt=0;attempt<2;attempt++)
    {
        if(!net_send_arp_request(hop)) return 0;
        started = timer_get_ticks();
        do
        {
            net_poll();
            entry = arp_lookup(hop);
            if(entry) return entry->address;
            asm volatile("hlt" ::: "memory");
        } while(timer_get_ticks()-started<TIMER_FREQUENCY/2);
    }
    device.dropped_packets++;
    return 0;
}

static void ipv4_header(unsigned char* frame,unsigned char* mac,IPV4_ADDR source,IPV4_ADDR target,
                        unsigned char protocol,unsigned int length)
{
    unsigned char* ip = frame+14;
    ethernet_header(frame,mac,0x0800);
    memset(ip,0,20);
    ip[0] = 0x45;
    put16(ip,2,20+length);
    put16(ip,4,++ip_id);
    ip[8] = 64;
    ip[9] = protocol;
    write_ip(ip+12,source);
    write_ip(ip+16,target);
    put16(ip,10,checksum(ip,20,0));
}

int net_ipv4_send(IPV4_ADDR target,unsigned char protocol,unsigned char* data,unsigned int length)
{
    unsigned char frame[ETH_FRAME_MAX];
    unsigned char* mac;
    if(!data || !length || length>sizeof(frame)-34) return 0;
    mac = resolve(target);
    if(!mac) return 0;
    ipv4_header(frame,mac,device.ip,target,protocol,length);
    memcpy(frame+34,data,length);
    return transmit(frame,34+length);
}

int net_ping(IPV4_ADDR target)
{
    unsigned char frame[34+ICMP_ECHO_LENGTH];
    unsigned char* icmp = frame+34;
    unsigned char* mac = resolve(target);
    unsigned int elapsed;
    if(!mac) return 0;

    ipv4_header(frame,mac,device.ip,target,1,ICMP_ECHO_LENGTH);
    echo.target = target;
    echo.started = timer_get_ticks();
    echo.sequence++;
    echo.ttl = 0;
    icmp[0] = 8;
    icmp[1] = 0;
    put16(icmp,2,0);
    put16(icmp,4,ICMP_ECHO_ID);
    put16(icmp,6,echo.sequence);
    put16(icmp,8,echo.started>>16);
    put16(icmp,10,echo.started);
    put16(icmp,2,checksum(icmp,ICMP_ECHO_LENGTH,0));
    if(!transmit(frame,sizeof(frame))) return 0;

    echo.waiting = 1;
    do
    {
        net_poll();
        if(!echo.waiting) break;
        asm volatile("hlt" ::: "memory");
    } while(timer_get_ticks()-echo.started<TIMER_FREQUENCY);
    echo.waiting = 0;
    if(!echo.ttl) return 0;

    elapsed = timer_get_ticks()-echo.started;
    print("icmp echo reply from ");
    net_print_ip(target);
    print(": ttl=");
    print_uint(echo.ttl);
    print(" time=");
    print_uint(elapsed);
    println(" ticks");
    return 1;
}

static int receive_icmp(unsigned char* frame,unsigned char* icmp,unsigned int length)
{
    unsigned char reply[ETH_FRAME_MAX];
    IPV4_ADDR source = read_ip(frame+26);
    if(length<8 || icmp[1]!=0 || checksum(icmp,length,0)!=0) return 0;

    if(icmp[0]==8)
    {
        /* Reply directly to the previous hop. No blocking ARP from poll. */
        ipv4_header(reply,frame+6,device.ip,source,1,length);
        memcpy(reply+34,icmp,length);
        reply[34] = 0;
        put16(reply,36,0);
        put16(reply,36,checksum(reply+34,length,0));
        transmit(reply,34+length);
        return 1;
    }
    if(icmp[0]==0 && echo.waiting && same_ip(source,echo.target) &&
       length==ICMP_ECHO_LENGTH && get16(icmp+4)==ICMP_ECHO_ID &&
       get16(icmp+6)==echo.sequence && get16(icmp+8)==(echo.started>>16) &&
       get16(icmp+10)==(echo.started&0xFFFF))
    {
        echo.ttl = frame[22];
        echo.waiting = 0;
        return 1;
    }
    return 0;
}

static int send_udp(IPV4_ADDR target,unsigned short port,unsigned short local,
                    unsigned char* payload,unsigned int length)
{
    unsigned char frame[ETH_FRAME_MAX];
    unsigned char* udp = frame+34;
    unsigned char* mac;
    IPV4_ADDR source = device.ip;
    unsigned short check;
    if(!port || !length || length>NET_UDP_MAX) return 0;
    if(local==DHCP_CLIENT_PORT)
    {
        /* DISCOVER and selecting REQUEST use 0.0.0.0, never the old IP. */
        source = (IPV4_ADDR){0,0,0,0};
        mac = broadcast;
    }
    else mac = resolve(target);
    if(!mac) return 0;

    ipv4_header(frame,mac,source,target,17,8+length);
    put16(udp,0,local);
    put16(udp,2,port);
    put16(udp,4,8+length);
    put16(udp,6,0);
    memcpy(udp+8,payload,length);
    check = udp_checksum(frame+14,udp,8+length);
    put16(udp,6,check ? check : 0xFFFF);
    return transmit(frame,42+length);
}

int net_send_udp(IPV4_ADDR target,unsigned short port,char* payload)
{
    return send_udp(target,port,UDP_SOURCE_PORT,(unsigned char*)payload,strlen(payload));
}

int net_udp_exchange(IPV4_ADDR server,unsigned short port,unsigned short local,
                     unsigned char* data,unsigned int length,UDP_CHECK check,void* state)
{
    static unsigned int next_port;
    unsigned int attempt,started;
    /* Some adapters delay RX for a second after enabling the MAC. DHCP
       must outlast that interval; keep the shorter DNS timeout. */
    unsigned int timeout = local==DHCP_CLIENT_PORT ? 2*TIMER_FREQUENCY : TIMER_FREQUENCY/2;
    if(!device.link_up || client.local || bound_socket(local)) return 0;
    if(!local)
    {
        /* At most SOCKET_SLOTS ports are occupied. */
        do local = 49152 + (++next_port & 16383); while(bound_socket(local));
    }
    for(attempt=0;attempt<2;attempt++)
    {
        /* ARP may poll. Arm the reply handler only after actual TX. */
        if(!send_udp(server,port,local,data,length)) return 0;
        client.server = server;
        client.port = port;
        client.local = local;
        client.check = check;
        client.state = state;
        client.result = 0;
        started = timer_get_ticks();
        do
        {
            net_poll();
            if(client.result) break;
            asm volatile("hlt" ::: "memory");
        } while(timer_get_ticks()-started<timeout && device.link_up);
        client.local = 0;
        client.state = 0;
        if(client.result) return client.result>0;
    }
    return 0;
}

int net_send(IPV4_ADDR target,char* payload)
{
    if(!net_send_udp(target,UDP_SOURCE_PORT,payload)) return 0;
    print("sent ");
    print_uint(strlen(payload));
    print(" bytes to ");
    net_print_ip(target);
    println(":40000 (udp)");
    return 1;
}

static int receive_udp(unsigned char* ip,unsigned char* udp,unsigned int length,int local)
{
    UDP_DATAGRAM* packet;
    unsigned short port;
    if(length<8 || length>8+NET_UDP_MAX || get16(udp+4)!=length ||
       (get16(udp+6) && udp_checksum(ip,udp,length)!=0))
    {
        return 0;
    }
    port = get16(udp+2);
    if(client.local && port==client.local)
    {
        IPV4_ADDR source = read_ip(ip+12);
        if(client.result || get16(udp)!=client.port) return 0;
        /* Only the active BOOTP handler may inspect broadcasts and
           unicast to a proposed address. It verifies both IPs itself. */
        if(port!=DHCP_CLIENT_PORT && (!local || !same_ip(source,client.server))) return 0;
        client.result = client.check(client.state,source,read_ip(ip+16),udp+8,length-8);
        return client.result!=0;
    }
    if(!local || !bound_socket(port) || queued==UDP_QUEUE_SIZE) return 0;
    packet = queue[queued++];
    packet->port = port;
    packet->length = length-8;
    memcpy(packet->data,udp+8,packet->length);
    return 1;
}

static int receive_frame(unsigned char* frame,unsigned int length)
{
    unsigned char* ip;
    unsigned int header,total;
    IPV4_ADDR source,target;
    int local;
    if(length<14 || !valid_mac(frame+6) || same_mac(frame+6,device.mac) ||
       (!same_mac(frame,device.mac) && !same_mac(frame,broadcast)))
    {
        return 0;
    }
    if(get16(frame+12)==0x0806)
    {
        return unicast(device.ip) && receive_arp(frame,length);
    }
    if(length<34 || get16(frame+12)!=0x0800) return 0;

    ip = frame+14;
    header = (ip[0]&15)*4;
    total = get16(ip+2);
    /* Accept DF, but never interpret fragments as complete packets. */
    if((ip[0]>>4)!=4 || header<20 || total<header || total>length-14 ||
       (get16(ip+6)&0xBFFF) || !ip[8] || checksum(ip,header,0)!=0)
    {
        return 0;
    }
    source = read_ip(ip+12);
    target = read_ip(ip+16);
    local = same_mac(frame,device.mac) && unicast(device.ip) &&
            same_ip(target,device.ip) && unicast(source);
    if(ip[9]==17) return receive_udp(ip,ip+header,total-header,local);
    if(!local) return 0;
    if(ip[9]==1) return receive_icmp(frame,ip+header,total-header);
    if(ip[9]==6) return tcp_receive(source,target,ip+header,total-header);
    return 0;
}

void net_poll(void)
{
    unsigned char frame[ETH_FRAME_MAX];
    unsigned int i,length,now;
    int result;
    if(!device.hardware) return;
    update_link();
    now = timer_get_ticks();
    for(i=0;i<ARP_SLOTS;i++)
    {
        if(arp_table[i].used && now-arp_table[i].updated>=60*TIMER_FREQUENCY)
        {
            arp_table[i].used = 0;
        }
    }

    /* Keep keyboard latency bounded even with continuous receive traffic. */
    for(i=0;i<8;i++)
    {
        length = sizeof(frame);
        result = device.hardware->poll(frame,&length);
        if(!result) break;
        if(result>0) device.hw_rx_packets++;
        if(result<0 || !device.link_up || !receive_frame(frame,length))
        {
            device.dropped_packets++;
        }
        else
        {
            device.rx_packets++;
        }
    }
}

void net_receive_demo(char* payload)
{
    print("local text demo (not received): ");
    println(payload);
}
