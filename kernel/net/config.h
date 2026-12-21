#ifndef NET_CONFIG_H
#define NET_CONFIG_H

#include "kernel/net/net.h"

/* Private wire helpers. IPv4 and UDP headers need not be word aligned. */
static inline unsigned short get16(unsigned char* data)
{
    return ((unsigned short)data[0]<<8) | data[1];
}

static inline void put16(unsigned char* data,unsigned int offset,unsigned short value)
{
    data[offset] = (unsigned char)(value>>8);
    data[offset+1] = (unsigned char)value;
}

static inline IPV4_ADDR read_ip(unsigned char* data)
{
    return (IPV4_ADDR){data[0],data[1],data[2],data[3]};
}

static inline void write_ip(unsigned char* data,IPV4_ADDR ip)
{
    data[0] = ip.a;
    data[1] = ip.b;
    data[2] = ip.c;
    data[3] = ip.d;
}

static inline unsigned int ip_bits(IPV4_ADDR ip)
{
    return ((unsigned int)ip.a<<24) | (ip.b<<16) | (ip.c<<8) | ip.d;
}

static inline int same_ip(IPV4_ADDR a,IPV4_ADDR b)
{
    return ip_bits(a)==ip_bits(b);
}

static inline int same_subnet(IPV4_ADDR a,IPV4_ADDR b,IPV4_ADDR mask)
{
    return !((ip_bits(a)^ip_bits(b)) & ip_bits(mask));
}

static inline int valid_host(IPV4_ADDR ip,IPV4_ADDR local,IPV4_ADDR mask)
{
    unsigned int hosts = ~ip_bits(mask);
    unsigned int host = ip_bits(ip)&hosts;
    return ip.a && ip.a!=127 && ip.a<224 &&
           (!same_subnet(ip,local,mask) || (host && host!=hosts));
}

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67

/* One foreground exchange. Local port 0 selects a free ephemeral port.
   RX checks return 0 to ignore, 1 on success, -1 on a negative response. */
typedef int (*UDP_CHECK)(void* state,IPV4_ADDR source,IPV4_ADDR target,
                         unsigned char* data,unsigned int length);
int net_udp_exchange(IPV4_ADDR server,unsigned short port,unsigned short local,
                     unsigned char* data,unsigned int length,UDP_CHECK check,void* state);

#endif
