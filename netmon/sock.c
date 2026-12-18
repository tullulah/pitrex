/* sock.c — the monitor's side of netmon_sock.h: a name looked up by DNS, and one TCP
 * connection to it, as a client.
 *
 * A CLIENT THAT RECEIVES, MOSTLY. What it is for is a stream (a radio station: a request of a
 * few hundred bytes out, then megabytes in), so it is built the simple way round:
 *   - what arrives is kept, in order or not: a segment after a hole is written straight to
 *     its place in the program's ring, past what the program may read, and its range noted
 *     (HOLES of them); the hole is asked for by acknowledging where it starts, and when it is
 *     filled the ring's index jumps over everything that had come after it. Dropping those
 *     instead made one lost packet cost the whole window: a server sends the missing one
 *     again, and then everything after it a round trip at a time (test/host.c: 7 KB/s for a
 *     stream of 24);
 *   - the window is the room left in the program's ring, up to 64 KB (no window scaling);
 *   - what it sends is sent again from the first byte not acknowledged, after a time that
 *     doubles each time, and the connection is given up after TX_TRIES of those;
 *   - the end: the server's FIN is acknowledged and said (NETMON_SOCK_EOF); the program's
 *     close is a reset, with nothing of ours left to send by then.
 *
 * net_rx calls on_tcp and on_udp inside the driver's reader, where nothing is sent: they
 * record, and sock_poll (in the network's process, every few milliseconds) sends. */
#include <stdint.h>
#include <string.h>
#include "net.h"
#include "netmon.h"
#include "netmon_sock.h"

void netlog(const char *fmt, ...);
uint32_t uvm2_now_us(void);      /* the system timer (shim.c) */

enum { F_FIN = 1, F_SYN = 2, F_RST = 4, F_PSH = 8, F_ACK = 16,
       MSS = 1460, DEFAULT_PEER_MSS = 536, WINDOW_MAX = 65535,
       DNS_PORT = 53, DNS_TRIES = 4, DNS_AGAIN_MS = 1500,
       CONNECT_MS = 15000,                  /* the name, the router's address and the server's answer, all of it */
       RTO_FIRST_MS = 1000, RTO_MAX_MS = 16000, TX_TRIES = 8,
       HOLES = 16,
       P_IDLE = 0, P_RESOLVE, P_HOP, P_SYN, P_OPEN, P_EOF, P_DEAD };

#define S NETMON_SOCK
static struct {
    uint32_t order;                         /* the order being served */
    int      phase;
    uint8_t  ip[4], mac[6], dns_mac[6];
    uint16_t lport, rport, dns_lport, dns_id;
    int      dns_tries;
    uint32_t dns_at, deadline;
    uint32_t iss, snd_una, snd_nxt, snd_wnd, peer_mss, rcv_nxt;
    uint32_t tx_sent;                       /* the ring's index of the next byte to send */
    uint32_t rto_at, rto_ms;
    int      tries;
    int      ack_due;
    uint32_t adv_edge;                      /* rcv_nxt + the window last told */
    struct { uint32_t from, to; } ahead[HOLES];     /* sequence ranges in the ring past rcv_nxt; to == from: unused */
    int      fin_ahead;                     /* the server's FIN came after a hole... */
    uint32_t fin_seq;                       /* ...and is here */
} c;
static uint32_t s_now, s_seed;

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void barrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }      /* (a dmb on the Pi) */
static uint32_t rnd(void) { s_seed = s_seed * 1664525u + 1013904223u + uvm2_now_us(); return s_seed; }
static int after(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

static uint32_t rx_room(void) { return NETMON_SOCK_RX - (S->rx_w - S->rx_r); }
static uint32_t window(void) { const uint32_t r = rx_room(); return r > WINDOW_MAX ? WINDOW_MAX : r; }

static void seg_out(int flags, uint32_t seq, uint32_t from, int n)
{
    static uint8_t b[24 + MSS];
    const int hl = (flags & F_SYN) ? 24 : 20;
    const uint32_t win = window();
    put16(b, c.lport); put16(b + 2, c.rport);
    put32(b + 4, seq); put32(b + 8, (flags & F_ACK) ? c.rcv_nxt : 0);
    b[12] = (uint8_t)((hl / 4) << 4); b[13] = (uint8_t)flags;
    put16(b + 14, win); put16(b + 16, 0); put16(b + 18, 0);
    if (flags & F_SYN) { b[20] = 2; b[21] = 4; put16(b + 22, MSS); }
    for (int i = 0; i < n; i++) b[hl + i] = S->tx[(from + (uint32_t)i) & (NETMON_SOCK_TX - 1u)];
    put16(b + 16, net_tcp_checksum(net.ip, c.ip, b, hl + n));
    if (!net_ip_send(c.mac, c.ip, NET_PROTO_TCP, b, hl + n)) return;   /* (the queue is full: as if lost, sent again) */
    if (flags & F_ACK) { c.ack_due = 0; c.adv_edge = c.rcv_nxt + win; }
}

static void set_state(uint32_t st) { S->state = st; }
static void fail(const char *why)
{
    if (c.phase == P_OPEN || c.phase == P_EOF) seg_out(F_RST | F_ACK, c.snd_nxt, 0, 0);
    netlog("sock: %s:%u: %s", S->host, (unsigned)c.rport, why);
    memset(S->error, 0, sizeof S->error);
    strncpy(S->error, why, sizeof S->error - 1);
    c.phase = P_DEAD;
    set_state(NETMON_SOCK_FAILED);
}

/* ── the name ── */
static int dotted(const char *h, uint8_t ip[4])
{
    unsigned v[4], k = 0, n = 0, digits = 0;
    for (const char *p = h; ; p++) {
        if (*p >= '0' && *p <= '9') { n = n * 10u + (unsigned)(*p - '0'); if (++digits > 3 || n > 255) return 0; }
        else if ((*p == '.' || !*p) && digits && k < 4) { v[k++] = n; n = 0; digits = 0; if (!*p) break; }
        else return 0;
    }
    if (k != 4) return 0;
    for (int i = 0; i < 4; i++) ip[i] = (uint8_t)v[i];
    return 1;
}

static void dns_ask(void)
{
    uint8_t q[12 + NETMON_SOCK_HOST + 6];
    int o = 12;
    memset(q, 0, 12);
    put16(q, c.dns_id); q[2] = 1;               /* a standard query, recursion wanted */
    put16(q + 4, 1);                            /* one question */
    for (const char *p = S->host; *p; ) {
        const char *e = p;
        while (*e && *e != '.') e++;
        const int n = (int)(e - p);
        if (n < 1 || n > 63 || o + 1 + n + 5 > (int)sizeof q) { fail("bad host name"); return; }
        q[o++] = (uint8_t)n; memcpy(q + o, p, (size_t)n); o += n;
        p = *e ? e + 1 : e;
    }
    q[o++] = 0;
    put16(q + o, 1); put16(q + o + 2, 1); o += 4;   /* A, IN */
    struct net_peer to;
    memcpy(to.mac, c.dns_mac, 6); memcpy(to.ip, net.dns, 4); to.port = DNS_PORT;
    net_udp_send(&to, c.dns_lport, q, o);
    c.dns_tries++;
    c.dns_at = s_now + DNS_AGAIN_MS;
}

/* past one name in a message: its labels, or the pointer that ends it */
static int skip_name(const uint8_t *m, int len, int o)
{
    while (o < len) {
        const int n = m[o];
        if ((n & 0xC0) == 0xC0) return o + 2 <= len ? o + 2 : -1;
        if (n == 0) return o + 1;
        o += 1 + n;
    }
    return -1;
}

static void on_udp(const struct net_peer *from, unsigned to_port, const uint8_t *m, int len)
{
    if (c.phase != P_RESOLVE || to_port != c.dns_lport || from->port != DNS_PORT || len < 12 || be16(m) != c.dns_id || !(m[2] & 0x80)) return;
    if ((m[3] & 15) != 0) { fail((m[3] & 15) == 3 ? "no such host" : "the name server refused"); return; }
    int o = 12;
    for (int q = be16(m + 4); q > 0 && o >= 0; q--) { o = skip_name(m, len, o); if (o >= 0) o += 4; }
    for (int a = be16(m + 6); a > 0 && o >= 0 && o < len; a--) {
        o = skip_name(m, len, o);
        if (o < 0 || o + 10 > len) break;
        const int type = be16(m + o), cls = be16(m + o + 2), n = be16(m + o + 8);
        o += 10;
        if (o + n > len) break;
        if (type == 1 && cls == 1 && n == 4) {
            memcpy(c.ip, m + o, 4);
            for (int k = 0; k < 4; k++) S->ip[k] = c.ip[k];
            c.phase = P_HOP;
            set_state(NETMON_SOCK_CONNECTING);
            return;
        }
        o += n;                                 /* (a CNAME: its A comes after it) */
    }
    fail("the host has no address");
}

/* ── the connection ── */
static void send_syn(void)
{
    seg_out(F_SYN, c.iss, 0, 0);
    c.rto_at = s_now + c.rto_ms;
}

static void on_tcp(const uint8_t src[4], const uint8_t *seg, int len)
{
    if (c.phase < P_SYN || c.phase > P_EOF || memcmp(src, c.ip, 4) || be16(seg) != c.rport || be16(seg + 2) != c.lport) return;
    const int hl = (seg[12] >> 4) * 4, flags = seg[13];
    if (hl < 20 || hl > len) return;
    const uint32_t seq = be32(seg + 4), ack = be32(seg + 8);
    if (flags & F_RST) {
        if (c.phase == P_SYN ? ((flags & F_ACK) && ack == c.iss + 1u) : (seq == c.rcv_nxt || (c.phase == P_OPEN && !after(c.rcv_nxt, seq)))) {
            const char *why = c.phase == P_SYN ? "connection refused" : "reset by the server";
            c.phase = P_DEAD;                       /* (a reset is not answered with another) */
            fail(why);
        }
        return;
    }
    if (c.phase == P_SYN) {
        if ((flags & (F_SYN | F_ACK)) != (F_SYN | F_ACK) || ack != c.iss + 1u) return;
        c.rcv_nxt = seq + 1u;
        c.snd_una = c.snd_nxt = ack;
        c.snd_wnd = be16(seg + 14);
        c.peer_mss = DEFAULT_PEER_MSS;
        for (int o = 20; o + 1 < hl; ) {            /* the server's largest segment */
            const int kind = seg[o];
            if (kind == 0) break;
            if (kind == 1) { o++; continue; }
            const int n = seg[o + 1];
            if (n < 2 || o + n > hl) break;
            if (kind == 2 && n == 4) c.peer_mss = be16(seg + o + 2);
            o += n;
        }
        if (c.peer_mss > MSS) c.peer_mss = MSS;
        c.tries = 0; c.rto_ms = RTO_FIRST_MS;
        c.phase = P_OPEN;
        c.ack_due = 1;
        set_state(NETMON_SOCK_OPEN);
        return;
    }
    if (flags & F_ACK) {
        const uint32_t acked = ack - c.snd_una;
        if (acked && acked <= c.snd_nxt - c.snd_una) {
            c.snd_una = ack;
            S->tx_r += acked;
            c.tries = 0; c.rto_ms = RTO_FIRST_MS;
            c.rto_at = s_now + c.rto_ms;
        }
        c.snd_wnd = be16(seg + 14);
    }
    const uint8_t *data = seg + hl;
    uint32_t n = (uint32_t)(len - hl);
    const int fin = flags & F_FIN;
    if (!n && !fin) return;
    S->rx_segments++;
    c.ack_due = 1;
    if (c.phase == P_EOF) return;                                   /* all of it had come */
    const int32_t off = (int32_t)(seq - c.rcv_nxt);
    if (off > 0) {                                                  /* after a hole: to its place */
        S->rx_out_of_order++;
        if ((uint32_t)off + n > rx_room()) return;                  /* (beyond the window: not ours to keep) */
        if (n) {
            /* ONE RANGE FOR WHAT TOUCHES: a server that goes back sends again what is here
             * already, and a range for each copy filled the table and dropped the rest */
            uint32_t from = seq, to = seq + n;
            int slot = -1;
            for (int i = 0; i < HOLES; i++) {
                if (c.ahead[i].to == c.ahead[i].from) { if (slot < 0) slot = i; continue; }
                if (after(c.ahead[i].from, to) || after(from, c.ahead[i].to)) continue;      /* apart */
                if (after(from, c.ahead[i].from)) from = c.ahead[i].from;
                if (after(c.ahead[i].to, to)) to = c.ahead[i].to;
                c.ahead[i].to = c.ahead[i].from;                    /* folded into the new one */
                if (slot < 0) slot = i;
            }
            if (slot < 0) return;                                   /* too many holes: it comes again */
            const uint32_t w = S->rx_w + (uint32_t)off;
            for (uint32_t i = 0; i < n; i++) S->rx[(w + i) & (NETMON_SOCK_RX - 1u)] = data[i];
            c.ahead[slot].from = from; c.ahead[slot].to = to;
        }
        if (fin) { c.fin_ahead = 1; c.fin_seq = seq + n; }
        return;
    }
    const uint32_t skip = (uint32_t)-off;
    if (skip > n) return;
    data += skip; n -= skip;
    uint32_t take = rx_room();
    if (take > n) take = n;
    const uint32_t w = S->rx_w;
    for (uint32_t i = 0; i < take; i++) S->rx[(w + i) & (NETMON_SOCK_RX - 1u)] = data[i];
    uint32_t got = take;
    c.rcv_nxt += take;
    /* what had come after the hole, now joined on */
    for (int again = 1; again; ) {
        again = 0;
        for (int i = 0; i < HOLES; i++) {
            if (c.ahead[i].to == c.ahead[i].from) continue;
            if (after(c.ahead[i].from, c.rcv_nxt)) continue;        /* still after a hole */
            if (after(c.ahead[i].to, c.rcv_nxt)) { got += c.ahead[i].to - c.rcv_nxt; c.rcv_nxt = c.ahead[i].to; again = 1; }
            c.ahead[i].to = c.ahead[i].from;                        /* used up, or behind */
        }
    }
    barrier();                                      /* the data, then the index */
    S->rx_w = w + got;
    if ((fin && take == n) || (c.fin_ahead && c.rcv_nxt == c.fin_seq)) {
        c.rcv_nxt++;
        c.phase = P_EOF;
        set_state(NETMON_SOCK_EOF);
    }
}

static void take_order(void)
{
    if (c.phase >= P_SYN && c.phase <= P_EOF) seg_out(F_RST | F_ACK, c.snd_nxt, 0, 0);     /* the one before, dropped */
    memset(&c, 0, sizeof c);
    c.order = S->order_n;
    memset(S->error, 0, sizeof S->error);
    memset((void *)S->ip, 0, sizeof S->ip);
    S->rx_w = S->rx_r;                              /* both rings empty */
    S->tx_r = S->tx_w;
    c.tx_sent = S->tx_w;
    const uint32_t port = S->port;
    if (!port) { set_state(NETMON_SOCK_IDLE); barrier(); S->taken_n = c.order; return; }
    c.rport = (uint16_t)port;
    c.lport = (uint16_t)(49152u + rnd() % 16000u);
    c.dns_lport = (uint16_t)(c.lport + 1u);
    c.dns_id = (uint16_t)rnd();
    c.iss = rnd();
    c.rto_ms = RTO_FIRST_MS;
    c.deadline = s_now + CONNECT_MS;
    S->host[NETMON_SOCK_HOST - 1] = 0;
    set_state(NETMON_SOCK_RESOLVING);
    barrier();
    S->taken_n = c.order;                           /* (state first: the program reads it once this moves) */
    if (dotted(S->host, c.ip)) {
        for (int k = 0; k < 4; k++) S->ip[k] = c.ip[k];
        c.phase = P_HOP;
        set_state(NETMON_SOCK_CONNECTING);
    } else {
        static const uint8_t zero[4];
        if (!memcmp(net.dns, zero, 4)) { fail("no name server (DHCP gave none)"); return; }
        c.phase = P_RESOLVE;
        c.dns_at = s_now;
    }
    netlog("sock: %s:%u", S->host, (unsigned)port);
}

void sock_init(void)
{
    struct netmon_sock *s = S;
    if (s->magic != NETMON_SOCK_MAGIC) {            /* the first time since power-on: nothing in it means anything */
        memset(s, 0, (size_t)((uint8_t *)s->tx - (uint8_t *)s));
    } else if (s->taken_n != 0 && s->state != NETMON_SOCK_IDLE) {
        /* a new life of the monitor: the connection of the last one is gone with it */
        strcpy(s->error, "the network was restarted");
        s->state = NETMON_SOCK_FAILED;
    }
    memset(&c, 0, sizeof c);
    c.order = s->order_n;                           /* (an order given before this life: it is dead with the last one) */
    s->taken_n = c.order;
    s_seed ^= uvm2_now_us();
    net_udp_listen(on_udp);
    net_tcp_listen(on_tcp);
    barrier();
    s->magic = NETMON_SOCK_MAGIC;
}

void sock_poll(uint32_t now_ms)
{
    s_now = now_ms;
    if (S->magic != NETMON_SOCK_MAGIC) return;
    if (S->order_n != c.order) take_order();
    if (c.phase == P_IDLE || c.phase == P_DEAD) return;
    if (net.state != NET_BOUND) { fail("the network is down"); return; }
    if (c.phase <= P_SYN && after(s_now, c.deadline)) {
        fail(c.phase == P_RESOLVE ? "the name server did not answer" : c.phase == P_HOP ? "the router did not answer" : "the server did not answer");
        return;
    }
    switch (c.phase) {
    case P_RESOLVE:
        if (!net_next_hop(net.dns, c.dns_mac)) return;
        if (after(s_now, c.dns_at) || s_now == c.dns_at) {
            if (c.dns_tries >= DNS_TRIES) { fail("the name server did not answer"); return; }
            dns_ask();
        }
        return;
    case P_HOP:
        if (!net_next_hop(c.ip, c.mac)) return;
        c.phase = P_SYN;
        send_syn();
        return;
    case P_SYN:
        if (after(s_now, c.rto_at)) {
            c.rto_ms = c.rto_ms * 2u > RTO_MAX_MS ? RTO_MAX_MS : c.rto_ms * 2u;
            S->tx_again++;
            send_syn();
        }
        return;
    default:
        break;
    }
    /* open, or the server done: what the program wrote goes out, and what is not acknowledged in time again */
    if (c.snd_nxt != c.snd_una && after(s_now, c.rto_at)) {
        if (++c.tries > TX_TRIES) { fail("the server stopped answering"); return; }
        c.rto_ms = c.rto_ms * 2u > RTO_MAX_MS ? RTO_MAX_MS : c.rto_ms * 2u;
        c.tx_sent = S->tx_r;
        c.snd_nxt = c.snd_una;
        S->tx_again++;
    }
    if (c.phase == P_OPEN) {
        barrier();
        for (int k = 0; k < 4; k++) {               /* (a few segments a turn: the send queue is shared) */
            const uint32_t pending = S->tx_w - c.tx_sent, in_flight = c.snd_nxt - c.snd_una;
            const uint32_t wnd = c.snd_wnd ? c.snd_wnd : 1u;
            if (!pending || pending > NETMON_SOCK_TX || in_flight >= wnd) break;
            uint32_t n = pending;
            if (n > c.peer_mss) n = c.peer_mss;
            if (n > wnd - in_flight) n = wnd - in_flight;
            if (c.snd_nxt == c.snd_una) c.rto_at = s_now + c.rto_ms;
            seg_out(F_ACK | F_PSH, c.snd_nxt, c.tx_sent, (int)n);
            c.tx_sent += n;
            c.snd_nxt += n;
        }
    }
    /* the window opened again as the program read: say so, or the server waits for its probe */
    if (!c.ack_due && (int32_t)(c.rcv_nxt + window() - c.adv_edge) >= 2 * MSS) c.ack_due = 1;
    if (c.ack_due) seg_out(F_ACK, c.snd_nxt, 0, 0);
}
