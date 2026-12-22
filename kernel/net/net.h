#ifndef NET_H
#define NET_H

#include "drivers/net/nic.h"

#define NET_UDP_MAX 1472

typedef struct
{
    unsigned char a;
    unsigned char b;
    unsigned char c;
    unsigned char d;
} IPV4_ADDR;

typedef struct
{
    char name[12];
    unsigned int link_up;
    unsigned int enabled;
    const NIC* hardware;
    unsigned char mac[6];
    IPV4_ADDR ip;
    IPV4_ADDR gateway;
    IPV4_ADDR dns;
    unsigned int tx_packets;
    unsigned int hw_rx_packets;
    unsigned int rx_packets;
    unsigned int dropped_packets;
    IPV4_ADDR netmask;
} NET_DEVICE;

typedef struct
{
    IPV4_ADDR ip;
    char mac[18];
    unsigned int used;
    unsigned char address[6];
    unsigned int updated;
} ARP_ENTRY;

typedef struct
{
    unsigned short port;
    char protocol[5];
    char state[9];
    unsigned int used;
} NET_SOCKET;

void net_init();
/* Main loop only. May start DHCP after carrier is detected. */
void net_service(void);
/* Single caller, outside IRQ handlers. Blocking clients and sends poll
   with a bounded timeout and require timer interrupts enabled. */
void net_poll(void);
NET_DEVICE* net_get_device();
void net_set_link(unsigned int up);
void net_set_ip(IPV4_ADDR ip);
void net_set_gateway(IPV4_ADDR gateway);
ARP_ENTRY* net_get_arp(unsigned int index);
unsigned int net_arp_count();
int net_arp_add(IPV4_ADDR ip,char* mac);
int net_socket_open(unsigned short port,char* protocol);
int net_socket_close(unsigned short port);
NET_SOCKET* net_get_socket(unsigned int index);
unsigned int net_socket_count();
/* Consume one datagram, copying at most capacity-1 bytes plus a NUL.
   Returns bytes copied, -1 if empty, -2 if unbound or invalid arguments. */
int net_udp_read(unsigned short port,char* buffer,unsigned int capacity);
/* Local aliases never send. Resolve checks these before configured DNS;
   query always uses the specified server and port. Failure leaves out alone. */
int net_dns_local(char* name,IPV4_ADDR* out);
int net_dns_query(char* name,IPV4_ADDR server,unsigned short port,IPV4_ADDR* out);
int net_dns_resolve(char* name,IPV4_ADDR* out);
/* Returns 1 only on a matching ACK; failure preserves the current settings. */
int net_dhcp_refresh(void);
/* Foreground only, never from RX. Resolves the next hop and sends up to
   1480 bytes of IPv4 payload. Returns 1 if transmitted, 0 on failure. */
int net_ipv4_send(IPV4_ADDR target,unsigned char protocol,unsigned char* data,unsigned int length);
void net_print_ip(IPV4_ADDR ip);
int net_parse_ipv4(char* text,IPV4_ADDR* out);
int net_ping(IPV4_ADDR target);
int net_send(IPV4_ADDR target,char* payload);
int net_send_raw_demo(char* payload);
int net_send_arp_request(IPV4_ADDR target);
int net_send_udp(IPV4_ADDR target,unsigned short port,char* payload);
void net_receive_demo(char* payload);

#endif
