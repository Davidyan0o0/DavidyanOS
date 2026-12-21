#include "kernel/net/tcp.h"

#include "drivers/input/keyboard.h"
#include "kernel/arch/x86/interrupts.h"
#include "kernel/arch/x86/timer.h"
#include "kernel/lib/string.h"
#include "kernel/memory/paging.h"

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10
#define TCP_URG 0x20
#define TCP_MSS 1460U
#define TCP_WINDOW 4096U
#define TCP_RETRY TIMER_FREQUENCY
#define TCP_IDLE (3*TIMER_FREQUENCY)
#define TCP_LIMIT (8*TIMER_FREQUENCY)
#define STREAM_RX_PAGES 2U
#define STREAM_RX_SIZE (STREAM_RX_PAGES*PAGE_SIZE)
#define STREAM_IDLE (15*TIMER_FREQUENCY)
#define STREAM_READ_IDLE (90*TIMER_FREQUENCY)
#define STREAM_LIMIT (180*TIMER_FREQUENCY)

enum { CLOSED, SYN_SENT, ESTABLISHED, CLOSE_WAIT, LAST_ACK, RESET };
enum { PLAIN_HTTP, STREAM_CONNECT, STREAM_READ, STREAM_WRITE };

/* One outstanding segment. Only the foreground advances next or transmits;
   net_poll may deliver several segments, even during a synchronous ARP. */
static struct
{
    int state;
    IPV4_ADDR local,peer;
    unsigned short local_port,peer_port;
    unsigned int acked,next,request_end,receive_next;
    unsigned int mss,window,started,progress;
    int ack_due;
    char* out;
    unsigned int used,capacity;
    int truncated;
    unsigned char* rx; /* Stream only: used counts unread bytes starting at head. */
    unsigned int head;
} tcp;
static int stream_error;

static int same_ip(IPV4_ADDR a,IPV4_ADDR b)
{
    return a.a==b.a && a.b==b.b && a.c==b.c && a.d==b.d;
}

static unsigned short get16(unsigned char* p)
{
    return (p[0]<<8)|p[1];
}

static unsigned int get32(unsigned char* p)
{
    return ((unsigned int)get16(p)<<16)|get16(p+2);
}

static void put16(unsigned char* p,unsigned short n)
{
    p[0] = n>>8;
    p[1] = n;
}

static void put32(unsigned char* p,unsigned int n)
{
    put16(p,n>>16);
    put16(p+2,n);
}

static unsigned int ip_sum(IPV4_ADDR ip)
{
    return (ip.a<<8)+ip.b+(ip.c<<8)+ip.d;
}

static unsigned short checksum(unsigned char* p,unsigned int length)
{
    unsigned int sum = ip_sum(tcp.local)+ip_sum(tcp.peer)+6+length;
    while(length>=2)
    {
        sum += get16(p);
        p += 2;
        length -= 2;
    }
    if(length) sum += p[0]<<8;
    while(sum>>16) sum = (sum&0xFFFF)+(sum>>16);
    return (unsigned short)~sum;
}

static unsigned int receive_window(void)
{
    if(tcp.rx && STREAM_RX_SIZE-tcp.used<TCP_WINDOW) return STREAM_RX_SIZE-tcp.used;
    return TCP_WINDOW;
}

static int send_segment(unsigned int seq,unsigned char flags,const unsigned char* data,unsigned int length)
{
    unsigned char segment[20+TCP_MSS];
    unsigned int header = (flags&TCP_SYN) ? 24 : 20;
    if(length>sizeof(segment)-header) return 0;
    put16(segment,tcp.local_port);
    put16(segment+2,tcp.peer_port);
    put32(segment+4,seq);
    put32(segment+8,(flags&TCP_ACK) ? tcp.receive_next : 0);
    segment[12] = header<<2;
    segment[13] = flags;
    put16(segment+14,receive_window());
    put16(segment+16,0);
    put16(segment+18,0);
    if(flags&TCP_SYN)
    {
        segment[20] = 2;
        segment[21] = 4;
        put16(segment+22,TCP_MSS);
    }
    if(length) memcpy(segment+header,data,length);
    put16(segment+16,checksum(segment,header+length));
    if(flags&TCP_ACK) tcp.ack_due = 0;
    return net_ipv4_send(tcp.peer,6,segment,header+length);
}

static unsigned int peer_mss(unsigned char* segment,unsigned int header)
{
    unsigned int i = 20,size,mss = 536; /* IPv4 default when MSS is absent. */
    while(i<header)
    {
        unsigned char kind = segment[i];
        if(!kind) break;
        if(kind==1)
        {
            i++;
            continue;
        }
        if(i+2>header) return 0;
        size = segment[i+1];
        if(size<2 || size>header-i) return 0;
        if(kind==2)
        {
            if(size!=4) return 0;
            mss = get16(segment+i+2);
            if(!mss) return 0;
        }
        i += size;
    }
    return mss>TCP_MSS ? TCP_MSS : mss;
}

int tcp_receive(IPV4_ADDR src,IPV4_ADDR dst,unsigned char* segment,unsigned int length)
{
    unsigned int header,seq,ack,skip,copy;
    unsigned char flags;
    if(tcp.state==CLOSED || tcp.state==RESET || !segment || length<20 || length>20+TCP_MSS ||
       !same_ip(src,tcp.peer) || !same_ip(dst,tcp.local) ||
       get16(segment)!=tcp.peer_port || get16(segment+2)!=tcp.local_port) return 0;

    header = (segment[12]>>4)*4;
    flags = segment[13];
    if(header<20 || header>length || (flags&TCP_URG) || checksum(segment,length)) return 0;
    length -= header;
    seq = get32(segment+4);
    ack = get32(segment+8);

    /* Unsigned differences cover wraparound, with at most one small segment
       between acked and next. A reset must match the SYN or exact RX edge. */
    if((flags&TCP_ACK) && ack-tcp.acked>tcp.next-tcp.acked) return 0;
    if(tcp.state==SYN_SENT && (!(flags&TCP_ACK) || ack!=tcp.next)) return 0;
    if(flags&TCP_RST)
    {
        if((flags&(TCP_FIN|TCP_SYN)) || (tcp.state!=SYN_SENT && seq!=tcp.receive_next)) return 0;
        tcp.state = RESET;
        return 1;
    }
    if(!(flags&TCP_ACK)) return 0;
    if(tcp.state==SYN_SENT)
    {
        if(!(flags&TCP_SYN) || (flags&TCP_FIN) || length) return 0;
        tcp.mss = peer_mss(segment,header);
        if(!tcp.mss) return 0;
        tcp.receive_next = seq+1;
        tcp.state = ESTABLISHED;
        tcp.ack_due = 1;
    }
    else
    {
        if(flags&TCP_SYN)
        {
            if(seq+1==tcp.receive_next && !length && !(flags&TCP_FIN)) tcp.ack_due = 1;
            return 0;
        }
        /* No out-of-order queue. ACK gaps and duplicates at the current
           edge; retain only the new suffix of overlapping retransmissions. */
        skip = tcp.receive_next-seq;
        if(skip>length || (skip && skip==length && !(flags&TCP_FIN)) ||
           (tcp.state!=ESTABLISHED && (length || (flags&TCP_FIN))))
        {
            tcp.ack_due = 1;
            return 0;
        }
        /* A stream can receive data before our current write is ACKed. */
        if((!tcp.rx && length && ack!=tcp.request_end) || ((flags&TCP_FIN) && ack!=tcp.next)) return 0;
        length -= skip;
        if(length && tcp.rx)
        {
            unsigned int tail = (tcp.head+tcp.used)%STREAM_RX_SIZE;
            /* Never ACK a byte we haven't queued, or a FIN beyond it. */
            if(length>STREAM_RX_SIZE-tcp.used)
            {
                length = STREAM_RX_SIZE-tcp.used;
                flags &= ~TCP_FIN;
            }
            copy = STREAM_RX_SIZE-tail;
            if(copy>length) copy = length;
            memcpy(tcp.rx+tail,segment+header+skip,copy);
            if(copy<length) memcpy(tcp.rx,segment+header+skip+copy,length-copy);
            tcp.used += length;
            tcp.ack_due = 1;
        }
        else if(length)
        {
            copy = tcp.capacity-1-tcp.used;
            if(copy>length) copy = length;
            if(copy<length) tcp.truncated = 1;
            memcpy(tcp.out+tcp.used,segment+header+skip,copy);
            tcp.used += copy;
            tcp.out[tcp.used] = 0;
            tcp.ack_due = 1;
        }
        tcp.receive_next += length;
        if(flags&TCP_FIN)
        {
            tcp.receive_next++;
            tcp.state = CLOSE_WAIT;
            tcp.ack_due = 1;
        }
    }
    if(ack!=tcp.acked || length || (flags&TCP_FIN)) tcp.progress = timer_get_ticks();
    tcp.acked = ack;
    tcp.window = get16(segment+14);
    return 1;
}

static int prepare(IPV4_ADDR target,unsigned short port)
{
    static unsigned int serial;
    NET_DEVICE* device = net_get_device();
    if(!device || !device->link_up) return 0;
    tcp.local = device->ip;
    tcp.peer = target;
    tcp.local_port = 49152+(++serial&0x3FFF);
    tcp.peer_port = port;
    tcp.started = timer_get_ticks();
    tcp.acked = tcp.started*2500U+serial*65537U;
    return 1;
}

static int cancelled(void)
{
    unsigned int flags = irq_save();
    char c;
    do c = keyboard_read(); while(c && c!=27);
    irq_restore(flags);
    return c==27;
}

/* Plain HTTP runs through FIN. A stream returns to the caller at each
   completed handshake/write, or as soon as a read has data to consume. */
static int exchange(int operation,const unsigned char* request,unsigned int length)
{
    unsigned int sent,now,size,first;
    unsigned int idle = operation==STREAM_READ ? STREAM_READ_IDLE : STREAM_IDLE;
    int ok;

    if(operation==PLAIN_HTTP || operation==STREAM_CONNECT)
    {
        tcp.next = tcp.acked+1;
        /* ARP can poll: only arm the SYN reply handler after transmission. */
        if(!send_segment(tcp.acked,TCP_SYN,0,0)) return HTTP_ERR_NETWORK;
        tcp.state = SYN_SENT;
    }
    first = tcp.next;
    tcp.request_end = first+length;
    tcp.progress = sent = timer_get_ticks();
    for(;;)
    {
        net_poll();
        now = timer_get_ticks();
        if(tcp.state==RESET) return HTTP_ERR_RESET;
        if(operation!=PLAIN_HTTP)
        {
            if(cancelled()) return HTTP_ERR_CANCELLED;
            if(now-tcp.started>=STREAM_LIMIT || now-tcp.progress>=idle) return HTTP_ERR_TIMEOUT;
            /* Read advertises the window after taking the queued bytes. */
            if(operation==STREAM_READ && tcp.used) return 1;
            if(!tcp.ack_due)
            {
                if(operation==STREAM_CONNECT && tcp.state!=SYN_SENT) return 1;
                if(operation==STREAM_WRITE && tcp.acked==tcp.request_end) return (int)length;
                if(tcp.state==CLOSE_WAIT) return HTTP_ERR_EMPTY;
            }
        }
        else
        {
            /* Once the peer's FIN is consumed and acknowledged the complete
               response is usable even if the last ACK of our FIN is lost. */
            if(tcp.state==LAST_ACK && (tcp.acked==tcp.next || now-tcp.progress>=2*TCP_RETRY ||
                                      now-tcp.started>=TCP_LIMIT)) break;
            if(tcp.state!=CLOSE_WAIT && (now-tcp.started>=TCP_LIMIT || now-tcp.progress>=TCP_IDLE))
            {
                if(tcp.state!=SYN_SENT) send_segment(tcp.next,TCP_RST|TCP_ACK,0,0);
                return HTTP_ERR_TIMEOUT;
            }
        }

        if(operation==PLAIN_HTTP && tcp.state==CLOSE_WAIT)
        {
            tcp.state = LAST_ACK;
            tcp.next++;
        }
        else if(tcp.ack_due)
        {
            if(!send_segment(tcp.next,TCP_ACK,0,0)) return HTTP_ERR_NETWORK;
            continue;
        }
        else if(tcp.state==ESTABLISHED && tcp.next==tcp.acked &&
                tcp.next!=tcp.request_end && tcp.window)
        {
            size = tcp.request_end-tcp.next;
            if(size>tcp.mss) size = tcp.mss;
            if(size>tcp.window) size = tcp.window;
            tcp.next += size;
        }
        else if(tcp.acked==tcp.next || now-sent<TCP_RETRY ||
                (tcp.state==ESTABLISHED && !tcp.window))
        {
            asm volatile("hlt" ::: "memory");
            continue;
        }

        /* New transmission or timeout: resend only unacknowledged bytes. */
        sent = now;
        if(tcp.state==SYN_SENT) ok = send_segment(tcp.acked,TCP_SYN,0,0);
        else if(tcp.state==LAST_ACK) ok = send_segment(tcp.acked,TCP_FIN|TCP_ACK,0,0);
        else
        {
            /* A partial ACK can shrink the window without retracting next. */
            size = tcp.next-tcp.acked;
            if(size>tcp.window) size = tcp.window;
            ok = send_segment(tcp.acked,TCP_PSH|TCP_ACK,request+(tcp.acked-first),size);
        }
        if(!ok) return HTTP_ERR_NETWORK;
    }
    return (tcp.used || tcp.truncated) ? (int)tcp.used : HTTP_ERR_EMPTY;
}

void tcp_close(void)
{
    unsigned int start,sent,now;
    if(!tcp.rx) return;
    if(tcp.state==ESTABLISHED && (stream_error || tcp.used))
        send_segment(tcp.next,TCP_RST|TCP_ACK,0,0);
    else if(tcp.state==ESTABLISHED || tcp.state==CLOSE_WAIT)
    {
        /* Best effort in either close order. Never wait indefinitely for
           the peer's FIN or the final ACK, or mask an earlier I/O error. */
        tcp.next++;
        start = timer_get_ticks();
        sent = start-TCP_RETRY;
        while((now=timer_get_ticks())-start<2*TCP_RETRY && tcp.state!=RESET)
        {
            if(tcp.acked!=tcp.next && now-sent>=TCP_RETRY)
            {
                if(!send_segment(tcp.next-1,TCP_FIN|TCP_ACK,0,0)) break;
                sent = now;
            }
            else if(tcp.ack_due)
            {
                if(!send_segment(tcp.next,TCP_ACK,0,0)) break;
            }
            else if(tcp.state==CLOSE_WAIT && tcp.acked==tcp.next) break;
            else asm volatile("hlt" ::: "memory");
            net_poll();
        }
    }
    tcp.state = CLOSED;
    vm_free(tcp.rx,STREAM_RX_PAGES);
    tcp.rx = 0;
}

int tcp_last_error(void)
{
    return stream_error;
}

/* A failed write may still have bytes in flight. Never retry them from
   a later callback, when the caller's original buffer is no longer valid. */
static int stream_result(int result)
{
    stream_error = result<0 ? result : 0;
    if(stream_error) tcp_close();
    return result;
}

int tcp_connect(IPV4_ADDR target,unsigned short port)
{
    if(tcp.state!=CLOSED || !port) return stream_error = HTTP_ERR_INVALID;
    memset(&tcp,0,sizeof(tcp));
    if(!prepare(target,port)) return stream_error = HTTP_ERR_NETWORK;
    tcp.rx = vm_alloc(STREAM_RX_PAGES);
    if(!tcp.rx) return stream_error = HTTP_ERR_NETWORK;
    return stream_result(exchange(STREAM_CONNECT,0,0));
}

int tcp_write(void* ctx,const unsigned char* data,size_t length)
{
    (void)ctx;
    if(!tcp.rx || !data || !length || length>0x7FFFFFFFU) return stream_error = HTTP_ERR_INVALID;
    return stream_result(exchange(STREAM_WRITE,data,length));
}

int tcp_read(void* ctx,unsigned char* data,size_t length)
{
    int result;
    (void)ctx;
    if(!tcp.rx || !data || !length) return stream_error = HTTP_ERR_INVALID;
    result = exchange(STREAM_READ,0,0);
    if(result<0) return stream_result(result);

    /* Return one contiguous span. Reopen a reduced (possibly zero) window
       even when the bytes were already ACKed while writing. */
    if(length>tcp.used) length = tcp.used;
    if(length>STREAM_RX_SIZE-tcp.head) length = STREAM_RX_SIZE-tcp.head;
    if(receive_window()<TCP_WINDOW) tcp.ack_due = 1;
    memcpy(data,tcp.rx+tcp.head,length);
    tcp.head = (tcp.head+length)%STREAM_RX_SIZE;
    tcp.used -= length;
    if(tcp.ack_due && !send_segment(tcp.next,TCP_ACK,0,0)) return stream_result(HTTP_ERR_NETWORK);
    return stream_result((int)length);
}

static int valid_field(char* text,int host)
{
    unsigned int i;
    if(!text) return 0;
    for(i=0;i<HTTP_REQUEST_MAX;i++)
    {
        unsigned char c = text[i];
        if(!c) return i!=0;
        if(c<33 || c>126) return 0;
        if(host && !(c>='a' && c<='z') && !(c>='A' && c<='Z') &&
           !(c>='0' && c<='9') && c!='.' && c!='-') return 0;
    }
    return 0;
}

static unsigned int build_request(unsigned char* request,unsigned short port,char* host,char* path)
{
    char service[7];
    char* p = service+6;
    unsigned int i,length = 0;
    if(!valid_field(host,1) || !valid_field(path,0) || *path!='/') return 0;
    *p = 0;
    if(port!=80)
    {
        do
        {
            *--p = '0'+port%10;
            port /= 10;
        } while(port);
        *--p = ':';
    }
    char* parts[] = {"GET ",path," HTTP/1.0\r\nHost: ",host,p,"\r\nConnection: close\r\n\r\n"};
    for(i=0;i<sizeof(parts)/sizeof(parts[0]);i++)
    {
        unsigned int size = strlen(parts[i]);
        if(size>HTTP_REQUEST_MAX-length) return 0;
        memcpy(request+length,parts[i],size);
        length += size;
    }
    return length;
}

int http_get(IPV4_ADDR target,unsigned short port,char* host,char* path,
             char* out,unsigned int capacity)
{
    unsigned char request[HTTP_REQUEST_MAX];
    unsigned int length;
    int result;
    if(out && capacity) out[0] = 0;
    if(tcp.state!=CLOSED) return HTTP_ERR_INVALID;
    memset(&tcp,0,sizeof(tcp));
    if(!port || !out || !capacity || capacity>0x80000000U) return HTTP_ERR_INVALID;
    length = build_request(request,port,host,path);
    if(!length) return HTTP_ERR_INVALID;
    if(!prepare(target,port)) return HTTP_ERR_NETWORK;
    tcp.out = out;
    tcp.capacity = capacity;
    result = exchange(PLAIN_HTTP,request,length);
    tcp.state = CLOSED;
    tcp.out = 0;
    if(result<0)
    {
        out[0] = 0;
        tcp.truncated = 0;
    }
    return result;
}

int http_was_truncated(void)
{
    return tcp.truncated;
}
