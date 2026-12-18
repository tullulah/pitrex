/* net.c — see net.h. Everything that goes out goes out of net_poll: net_rx only records
 * what arrived and queues the answers, because it runs inside the driver's reader. */
#include <string.h>
#include "net.h"

struct net_state net;

enum { ETH = 14, IPH = 20, UDPH = 8, BOOTP = 300,          /* BOOTP's least size, padded */
       DHCP_FRAME = ETH + IPH + UDPH + BOOTP, FRAME_MAX = 1514,
       ETH_IP = 0x0800, ETH_ARP = 0x0806, PROTO_ICMP = 1, PROTO_TCP = NET_PROTO_TCP, PROTO_UDP = 17, TCPH = 20,
       ARP_SLOTS = 8, ARP_AGAIN_MS = 500,
       PORT_SERVER = 67, PORT_CLIENT = 68,
       OPT_MASK = 1, OPT_ROUTER = 3, OPT_DNS = 6, OPT_NAME = 12, OPT_ASK_IP = 50, OPT_LEASE = 51,
       OPT_TYPE = 53, OPT_SERVER = 54, OPT_WANTED = 55, OPT_CLIENT_ID = 61, OPT_END = 255,
       DHCP_DISCOVER = 1, DHCP_OFFER = 2, DHCP_REQUEST = 3, DHCP_ACK = 5, DHCP_NAK = 6,
       BOOTP_OPTIONS = 240,                                 /* after the magic cookie */
       RETRY_MS = 2000, REQUEST_TRIES = 4, REPLIES = 16 };

static uint8_t  s_mac[6];
static void   (*s_send)(const uint8_t *, int);
static uint32_t s_xid, s_next_ms;
static int      s_tries;
static volatile int s_offer, s_ack, s_nak;
static uint8_t  s_new_ip[4], s_new_server[4], s_new_mask[4], s_new_gw[4], s_new_dns[4];
static uint32_t s_new_lease;
/* answers waiting for net_poll */
static struct { uint16_t len; uint8_t d[FRAME_MAX]; } s_reply[REPLIES];
static volatile unsigned s_reply_w, s_reply_r;
static net_udp_handler *s_udp[NET_UDP_HANDLERS];
static net_tcp_handler *s_tcp;
static uint16_t s_ip_id;
static uint32_t s_now_ms;                                   /* net_poll's, for what is asked again */
/* the hardware addresses asked for (net_next_hop); `known` once one has answered */
static struct { uint8_t ip[4], mac[6], used, known; uint32_t asked_ms; } s_arp[ARP_SLOTS];
static unsigned s_arp_next;

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

/* the internet checksum of n bytes */
static uint16_t checksum(const uint8_t *p, int n)
{
    uint32_t s = 0;
    for (; n > 1; p += 2, n -= 2) s += (uint32_t)(p[0] << 8 | p[1]);
    if (n) s += (uint32_t)p[0] << 8;
    while (s >> 16) s = (s & 0xFFFFu) + (s >> 16);
    return (uint16_t)~s;
}

void net_init(const uint8_t mac[6], void (*send)(const uint8_t *, int))
{
    memset(&net, 0, sizeof net);
    memcpy(s_mac, mac, 6);
    s_send = send;
}

void net_start(uint32_t now_ms)
{
    s_xid = now_ms * 2654435761u ^ ((uint32_t)s_mac[2] << 24 | (uint32_t)s_mac[3] << 16 | (uint32_t)s_mac[4] << 8 | s_mac[5]);
    s_offer = s_ack = s_nak = 0;
    s_next_ms = now_ms;
    memset(s_arp, 0, sizeof s_arp);                         /* (a new address may be on another network) */
    net.state = NET_DISCOVER;
}

static void out(const uint8_t *f, int len)
{
    net.tx_frames++;
    s_send(f, len);
}

static void dhcp_send(int type)
{
    static uint8_t f[DHCP_FRAME];
    uint8_t *ip = f + ETH, *udp = ip + IPH, *b = udp + UDPH, *o = b + BOOTP_OPTIONS;
    memset(f, 0, sizeof f);
    memset(f, 0xFF, 6);                         /* to everyone: we have no address yet */
    memcpy(f + 6, s_mac, 6);
    put16(f + 12, ETH_IP);
    ip[0] = 0x45; put16(ip + 2, IPH + UDPH + BOOTP); ip[8] = 64; ip[9] = PROTO_UDP;
    memset(ip + 16, 0xFF, 4);
    put16(ip + 10, checksum(ip, IPH));
    put16(udp, PORT_CLIENT); put16(udp + 2, PORT_SERVER); put16(udp + 4, UDPH + BOOTP);
    b[0] = 1; b[1] = 1; b[2] = 6;               /* a request, ethernet, 6-byte addresses */
    b[4] = (uint8_t)(s_xid >> 24); b[5] = (uint8_t)(s_xid >> 16); b[6] = (uint8_t)(s_xid >> 8); b[7] = (uint8_t)s_xid;
    b[10] = 0x80;                               /* answer by broadcast */
    memcpy(b + 28, s_mac, 6);
    b[236] = 0x63; b[237] = 0x82; b[238] = 0x53; b[239] = 0x63;
    *o++ = OPT_TYPE; *o++ = 1; *o++ = (uint8_t)type;
    *o++ = OPT_CLIENT_ID; *o++ = 7; *o++ = 1; memcpy(o, s_mac, 6); o += 6;
    *o++ = OPT_NAME; *o++ = 6; memcpy(o, "pitrex", 6); o += 6;
    if (type == DHCP_REQUEST) {
        *o++ = OPT_ASK_IP; *o++ = 4; memcpy(o, s_new_ip, 4); o += 4;
        *o++ = OPT_SERVER; *o++ = 4; memcpy(o, s_new_server, 4); o += 4;
    }
    *o++ = OPT_WANTED; *o++ = 3; *o++ = OPT_MASK; *o++ = OPT_ROUTER; *o++ = OPT_DNS;
    *o++ = OPT_END;
    out(f, sizeof f);
}

static void dhcp_rx(const uint8_t *b, long len)
{
    int type = 0;
    uint8_t server[4] = {0}, mask[4] = {0}, gw[4] = {0}, dns[4] = {0};
    uint32_t lease = 0;
    if (len < BOOTP_OPTIONS || b[0] != 2) return;
    if (((uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 8 | b[7]) != s_xid) return;
    if (memcmp(b + 28, s_mac, 6)) return;
    for (long i = BOOTP_OPTIONS; i < len && b[i] != OPT_END; ) {
        if (b[i] == 0) { i++; continue; }
        if (i + 1 >= len) break;
        const int n = b[i + 1];
        const uint8_t *v = b + i + 2;
        if (i + 2 + n > len) break;
        if (b[i] == OPT_TYPE && n >= 1) type = v[0];
        else if (b[i] == OPT_SERVER && n >= 4) memcpy(server, v, 4);
        else if (b[i] == OPT_MASK && n >= 4) memcpy(mask, v, 4);
        else if (b[i] == OPT_ROUTER && n >= 4) memcpy(gw, v, 4);
        else if (b[i] == OPT_DNS && n >= 4) memcpy(dns, v, 4);
        else if (b[i] == OPT_LEASE && n >= 4) lease = (uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3];
        i += 2 + n;
    }
    if (type == DHCP_OFFER && net.state == NET_DISCOVER && !s_offer) {
        memcpy(s_new_ip, b + 16, 4);
        memcpy(s_new_server, server, 4);
        net.rx_offer++;
        s_offer = 1;
    } else if (type == DHCP_ACK && net.state == NET_REQUEST) {
        memcpy(s_new_ip, b + 16, 4);
        memcpy(s_new_mask, mask, 4);
        memcpy(s_new_gw, gw, 4);
        memcpy(s_new_dns, dns, 4);
        s_new_lease = lease;
        net.rx_ack++;
        s_ack = 1;
    } else if (type == DHCP_NAK && net.state == NET_REQUEST) {
        net.rx_nak++;
        s_nak = 1;
    }
}

/* room for one answer, or null (it is dropped and counted) */
static uint8_t *reply_slot(int len)
{
    const unsigned w = s_reply_w;
    if (w - s_reply_r >= REPLIES || len > FRAME_MAX) { net.tx_dropped++; return 0; }
    s_reply[w % REPLIES].len = (uint16_t)len;
    return s_reply[w % REPLIES].d;
}

void net_rx(const uint8_t *f, long len)
{
    if (len < ETH) return;
    net.rx_frames++;
    const unsigned type = be16(f + 12);
    if (type == ETH_ARP) {
        if (len < ETH + 28 || net.state != NET_BOUND || memcmp(f + 38, net.ip, 4)) return;
        /* to us, a question or an answer: the sender's address, if it is one we asked for */
        for (int i = 0; i < ARP_SLOTS; i++)
            if (s_arp[i].used && !memcmp(s_arp[i].ip, f + 28, 4)) { memcpy(s_arp[i].mac, f + 22, 6); s_arp[i].known = 1; }
        /* who has OUR address: say so */
        if (be16(f + 20) != 1) return;
        uint8_t *r = reply_slot(ETH + 28);
        if (!r) return;
        memcpy(r, f + 6, 6); memcpy(r + 6, s_mac, 6); put16(r + 12, ETH_ARP);
        put16(r + 14, 1); put16(r + 16, ETH_IP); r[18] = 6; r[19] = 4; put16(r + 20, 2);
        memcpy(r + 22, s_mac, 6); memcpy(r + 28, net.ip, 4);
        memcpy(r + 32, f + 22, 6); memcpy(r + 38, f + 28, 4);
        net.rx_arp++;
        s_reply_w++;
        return;
    }
    if (type != ETH_IP || len < ETH + IPH) return;
    const uint8_t *ip = f + ETH;
    const int ihl = (ip[0] & 15) * 4, total = be16(ip + 2);
    if ((ip[0] >> 4) != 4 || ihl < IPH || total < ihl || ETH + total > len) return;
    if (ip[9] == PROTO_UDP) {
        const uint8_t *udp = ip + ihl;
        if (total < ihl + UDPH) return;
        if (be16(udp + 2) == PORT_CLIENT) { dhcp_rx(udp + UDPH, total - ihl - UDPH); return; }
        if (net.state != NET_BOUND || memcmp(ip + 16, net.ip, 4)) return;
        if (be16(ip + 6) & 0x3FFF) return;              /* a fragment */
        const int n = be16(udp + 4) - UDPH;
        if (n < 0 || n > total - ihl - UDPH) return;
        struct net_peer from;
        memcpy(from.mac, f + 6, 6); memcpy(from.ip, ip + 12, 4); from.port = be16(udp);
        for (int i = 0; i < NET_UDP_HANDLERS; i++) if (s_udp[i]) s_udp[i](&from, be16(udp + 2), udp + UDPH, n);
    } else if (ip[9] == PROTO_TCP) {
        const int n = total - ihl;
        if (net.state != NET_BOUND || memcmp(ip + 16, net.ip, 4) || n < TCPH || !s_tcp) return;
        if (be16(ip + 6) & 0x3FFF) return;              /* a fragment */
        if (net_tcp_checksum(ip + 12, ip + 16, ip + ihl, n) != be16(ip + ihl + 16)) return;
        s_tcp(ip + 12, ip + ihl, n);
    } else if (ip[9] == PROTO_ICMP) {
        /* a ping to us: the same bytes back */
        const int n = total - ihl;
        if (net.state != NET_BOUND || memcmp(ip + 16, net.ip, 4) || n < 8 || ip[ihl] != 8) return;
        if (be16(ip + 6) & 0x3FFF) return;              /* a fragment: not put together here */
        uint8_t *r = reply_slot(ETH + total);
        if (!r) return;
        memcpy(r, f, (size_t)(ETH + total));
        memcpy(r, f + 6, 6); memcpy(r + 6, s_mac, 6);
        uint8_t *rip = r + ETH, *icmp = rip + ihl;
        memcpy(rip + 12, ip + 16, 4); memcpy(rip + 16, ip + 12, 4);
        rip[8] = 64; put16(rip + 10, 0); put16(rip + 10, checksum(rip, ihl));
        icmp[0] = 0; put16(icmp + 2, 0); put16(icmp + 2, checksum(icmp, n));
        net.rx_ping++;
        s_reply_w++;
    }
}

void net_udp_listen(net_udp_handler *h)
{
    for (int i = 0; i < NET_UDP_HANDLERS; i++) if (s_udp[i] == h) return;
    for (int i = 0; i < NET_UDP_HANDLERS; i++) if (!s_udp[i]) { s_udp[i] = h; return; }
}

void net_tcp_listen(net_tcp_handler *h) { s_tcp = h; }

/* the sum of n bytes as 16-bit words, added to s; folded by the caller */
static uint32_t sum16(const uint8_t *p, int n, uint32_t s)
{
    for (; n > 1; p += 2, n -= 2) s += (uint32_t)(p[0] << 8 | p[1]);
    if (n) s += (uint32_t)p[0] << 8;
    return s;
}

uint16_t net_tcp_checksum(const uint8_t src[4], const uint8_t dst[4], const uint8_t *seg, int len)
{
    uint32_t s = sum16(src, 4, 0);
    s = sum16(dst, 4, s);
    s += PROTO_TCP + (uint32_t)len;
    s = sum16(seg, 16, s);                              /* (the checksum's own field, at 16, left out) */
    s = sum16(seg + 18, len - 18, s);
    while (s >> 16) s = (s & 0xFFFFu) + (s >> 16);
    return (uint16_t)~s;
}

static int same_network(const uint8_t ip[4])
{
    for (int k = 0; k < 4; k++) if ((ip[k] ^ net.ip[k]) & net.mask[k]) return 0;
    return 1;
}

int net_next_hop(const uint8_t ip[4], uint8_t mac[6])
{
    static const uint8_t zero[4];
    if (net.state != NET_BOUND) return 0;
    if (!memcmp(ip, "\xFF\xFF\xFF\xFF", 4)) { memset(mac, 0xFF, 6); return 1; }
    const uint8_t *hop = same_network(ip) || !memcmp(net.gw, zero, 4) ? ip : net.gw;
    int slot = -1;
    for (int i = 0; i < ARP_SLOTS; i++) if (s_arp[i].used && !memcmp(s_arp[i].ip, hop, 4)) { slot = i; break; }
    if (slot >= 0 && s_arp[slot].known) { memcpy(mac, s_arp[slot].mac, 6); return 1; }
    if (slot < 0) {
        slot = (int)(s_arp_next++ % ARP_SLOTS);
        memset(&s_arp[slot], 0, sizeof s_arp[slot]);
        memcpy(s_arp[slot].ip, hop, 4);
        s_arp[slot].used = 1;
        s_arp[slot].asked_ms = s_now_ms - ARP_AGAIN_MS;
    }
    if ((uint32_t)(s_now_ms - s_arp[slot].asked_ms) >= ARP_AGAIN_MS) {
        uint8_t *r = reply_slot(ETH + 28);
        if (r) {                                        /* who has `hop`, to everyone */
            memset(r, 0xFF, 6); memcpy(r + 6, s_mac, 6); put16(r + 12, ETH_ARP);
            put16(r + 14, 1); put16(r + 16, ETH_IP); r[18] = 6; r[19] = 4; put16(r + 20, 1);
            memcpy(r + 22, s_mac, 6); memcpy(r + 28, net.ip, 4);
            memset(r + 32, 0, 6); memcpy(r + 38, hop, 4);
            s_reply_w++;
            s_arp[slot].asked_ms = s_now_ms;
        }
    }
    return 0;
}

int net_ip_send(const uint8_t mac[6], const uint8_t dst[4], int proto, const uint8_t *payload, int len)
{
    if (len < 0 || len > NET_IP_MAX || net.state != NET_BOUND) return 0;
    uint8_t *r = reply_slot(ETH + IPH + len);
    if (!r) return 0;
    uint8_t *ip = r + ETH;
    memcpy(r, mac, 6); memcpy(r + 6, s_mac, 6); put16(r + 12, ETH_IP);
    memset(ip, 0, IPH);
    ip[0] = 0x45; put16(ip + 2, IPH + len); put16(ip + 4, ++s_ip_id);
    put16(ip + 6, 0x4000);                              /* don't fragment */
    ip[8] = 64; ip[9] = (uint8_t)proto;
    memcpy(ip + 12, net.ip, 4); memcpy(ip + 16, dst, 4);
    put16(ip + 10, checksum(ip, IPH));
    memcpy(ip + IPH, payload, (size_t)len);
    s_reply_w++;
    return 1;
}

int net_udp_send(const struct net_peer *to, unsigned from_port, const uint8_t *data, int len)
{
    if (len < 0 || len > NET_UDP_MAX || net.state != NET_BOUND) return 0;
    uint8_t *r = reply_slot(ETH + IPH + UDPH + len);
    if (!r) return 0;
    uint8_t *ip = r + ETH, *udp = ip + IPH;
    memcpy(r, to->mac, 6); memcpy(r + 6, s_mac, 6); put16(r + 12, ETH_IP);
    memset(ip, 0, IPH + UDPH);
    ip[0] = 0x45; put16(ip + 2, IPH + UDPH + len); put16(ip + 4, ++s_ip_id); ip[8] = 64; ip[9] = PROTO_UDP;
    memcpy(ip + 12, net.ip, 4); memcpy(ip + 16, to->ip, 4);
    put16(ip + 10, checksum(ip, IPH));
    put16(udp, from_port); put16(udp + 2, to->port); put16(udp + 4, UDPH + len);    /* (no UDP checksum) */
    memcpy(udp + UDPH, data, (size_t)len);
    s_reply_w++;
    return 1;
}

void net_poll(uint32_t now_ms)
{
    s_now_ms = now_ms;
    while (s_reply_r != s_reply_w) {
        out(s_reply[s_reply_r % REPLIES].d, s_reply[s_reply_r % REPLIES].len);
        s_reply_r++;
    }
    const int due = (int32_t)(now_ms - s_next_ms) >= 0;
    switch (net.state) {
    case NET_DISCOVER:
        if (s_offer) {
            s_offer = 0; s_ack = s_nak = 0; s_tries = 0;
            net.state = NET_REQUEST;
            s_next_ms = now_ms;
        } else if (due) {
            dhcp_send(DHCP_DISCOVER);
            net.tx_discover++;
            s_next_ms = now_ms + RETRY_MS;
        }
        break;
    case NET_REQUEST:
        if (s_ack) {
            memcpy(net.ip, s_new_ip, 4); memcpy(net.mask, s_new_mask, 4);
            memcpy(net.gw, s_new_gw, 4); memcpy(net.server, s_new_server, 4); memcpy(net.dns, s_new_dns, 4);
            net.lease_s = s_new_lease;          /* (the lease is not renewed yet) */
            net.state = NET_BOUND;
        } else if (s_nak || (due && s_tries >= REQUEST_TRIES)) {
            net_start(now_ms);
        } else if (due) {
            dhcp_send(DHCP_REQUEST);
            net.tx_request++;
            s_tries++;
            s_next_ms = now_ms + RETRY_MS;
        }
        break;
    default:
        break;
    }
}
