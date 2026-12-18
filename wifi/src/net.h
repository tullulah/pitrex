/* net.h — the least of a network stack: an address by DHCP, answers to ARP and to ping, UDP,
 * and what a TCP client on top needs (the next hop's address by ARP, an IP packet out, the
 * TCP segments that come in): the connection itself is the monitor's (netmon/sock.c). The
 * program gives it the received frames and a way to send one. */
#ifndef WIFI_NET_H
#define WIFI_NET_H
#include <stdint.h>

enum { NET_IDLE, NET_DISCOVER, NET_REQUEST, NET_BOUND };

struct net_state {
    int      state;
    uint8_t  ip[4], mask[4], gw[4], server[4], dns[4];     /* dns: the DHCP server's first, or 0 */
    uint32_t lease_s;
    uint32_t tx_discover, rx_offer, tx_request, rx_ack, rx_nak;   /* DHCP, counted */
    uint32_t rx_frames, rx_arp, rx_ping, tx_frames, tx_dropped;
};
extern struct net_state net;

void net_init(const uint8_t mac[6], void (*send)(const uint8_t *frame, int len));
void net_start(uint32_t now_ms);                 /* begin asking for an address */
void net_rx(const uint8_t *frame, long len);     /* a received frame: from ANY process, sends nothing */
void net_poll(uint32_t now_ms);

/* UDP for the program, once there is an address. A handler gets every datagram sent to our
 * address (any port but DHCP's) and keeps those for its own port: there may be NET_UDP_HANDLERS
 * of them (the same one twice is kept once). It runs inside net_rx, so it answers with
 * net_udp_send, which only queues (0 if the queue is full: the datagram is dropped and counted). */
#define NET_UDP_HANDLERS 4
struct net_peer { uint8_t mac[6], ip[4]; uint16_t port; };
typedef void net_udp_handler(const struct net_peer *from, unsigned to_port, const uint8_t *data, int len);
void net_udp_listen(net_udp_handler *h);
int  net_udp_send(const struct net_peer *to, unsigned from_port, const uint8_t *data, int len);
/* ANYBODY, NOT ONLY WHO SPOKE FIRST. The hardware address of the next hop toward `ip` (the
 * address itself on our own network, the router otherwise): 1 and `mac` written when it is
 * known; 0 when it is not yet, and then it has been asked for (by ARP, again every so often
 * while it is still asked here). The answers are kept until the next address is taken. */
int  net_next_hop(const uint8_t ip[4], uint8_t mac[6]);
/* An IP packet of `proto` to `dst` through `mac` (the next hop's): queued like the rest, 0 if
 * it could not be. At most NET_IP_MAX bytes of payload, which must carry its own checksum. */
#define NET_IP_MAX 1480
#define NET_PROTO_TCP 6
int  net_ip_send(const uint8_t mac[6], const uint8_t dst[4], int proto, const uint8_t *payload, int len);
/* TCP's checksum of a segment from `src` to `dst` (the field itself read as zero). */
uint16_t net_tcp_checksum(const uint8_t src[4], const uint8_t dst[4], const uint8_t *seg, int len);
/* Every TCP segment to our address whose checksum is right, header and data, from `src`.
 * Inside net_rx like the UDP handlers: it records, it does not send. */
typedef void net_tcp_handler(const uint8_t src[4], const uint8_t *seg, int len);
void net_tcp_listen(net_tcp_handler *h);
#define NET_UDP_MAX 1472            /* the most one datagram carries without being split */                  /* the one process that sends calls this often */
#endif
