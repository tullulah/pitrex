/* netmon_sock.h — one TCP connection, made by the resident network monitor (sock.c) for the
 * program on core 0, which only reads and writes rings at a fixed address.
 *
 * The IP stack is the monitor's (netmon.h): no program has one of its own, so a program that
 * wants a server on the internet (the radio, hardware/pitrex/radio) names it here, host and
 * port, and the monitor looks the name up (DNS), connects, and from then on puts what arrives
 * in `rx` and sends what the program put in `tx`. What goes through it (HTTP, say) is the
 * program's business.
 *
 *   core 0      `order_n` moved: a new connection to `host`:`port` (the one before is dropped),
 *               or none if `port` is 0. Then it writes `tx` and moves `tx_w`, and reads `rx`
 *               and moves `rx_r` -- ONLY once `taken_n` equals its `order_n`.
 *   monitor     takes an order (`taken_n`), starting both rings empty (rx_w = rx_r, tx_r =
 *               tx_w); says how it goes in `state`, `error`; fills `rx`, moves `rx_w`; moves
 *               `tx_r` as the server acknowledges what was sent.
 *
 * One writer per field. Each ring is written, then a barrier, then its index moved; read the
 * other way round (netmon_sock.c). The window the server is given is the room left in `rx`,
 * so a program that reads slowly slows the server down rather than losing anything.
 *
 * THE MEMORY is the monitor's own, under its stack (netmon.ld, shim.c's heap stops here), and
 * like the rest of it no program is loaded over it. */
#ifndef NETMON_SOCK_H
#define NETMON_SOCK_H
#include <stdint.h>

#define NETMON_SOCK_BASE  0x07D00000u
#define NETMON_SOCK_END   0x07E00000u     /* the monitor's stack is above (NETMON_LIMIT) */
#define NETMON_SOCK_MAGIC 0x534F4B31u     /* "SOK1": the layout is part of it */
#define NETMON_SOCK_RX    0x80000u        /* 512 KB: half a minute of a 128 kbit/s stream; a power of two */
#define NETMON_SOCK_TX    0x1000u         /* a request; a power of two */
#define NETMON_SOCK_HOST  128

enum { NETMON_SOCK_IDLE = 0,        /* no connection asked for */
       NETMON_SOCK_RESOLVING,       /* the name being looked up (also: the order not taken yet, netmon_sock.c) */
       NETMON_SOCK_CONNECTING,      /* the address known: the router's and the server's answers awaited */
       NETMON_SOCK_OPEN,
       NETMON_SOCK_EOF,             /* the server has finished sending; what it sent is still in `rx` */
       NETMON_SOCK_FAILED };        /* `error` says why; what had arrived is still in `rx` */

struct netmon_sock {
    volatile uint32_t magic;                /* the monitor writes it when it starts serving */
    /* ── written by core 0 ── */
    volatile uint32_t order_n;
    char     host[NETMON_SOCK_HOST];        /* a name, or an address written a.b.c.d */
    volatile uint32_t port;
    volatile uint32_t tx_w;
    volatile uint32_t rx_r;
    /* ── written by the monitor ── */
    volatile uint32_t taken_n;
    volatile uint32_t state;                /* NETMON_SOCK_* */
    volatile uint32_t tx_r;
    volatile uint32_t rx_w;
    volatile uint8_t  ip[4];                /* the server's, once it is known */
    char     error[48];
    volatile uint32_t rx_segments, rx_out_of_order, tx_again;     /* counted, for whoever is looking */
    uint32_t spare[8];
    uint8_t  tx[NETMON_SOCK_TX];
    uint8_t  rx[NETMON_SOCK_RX];
};
#define NETMON_SOCK ((struct netmon_sock *)NETMON_SOCK_BASE)
_Static_assert(NETMON_SOCK_BASE + sizeof(struct netmon_sock) <= NETMON_SOCK_END, "netmon_sock does not fit its room");

/* ── core 0's side (netmon_sock.c) ── */
/* 0 if the monitor serves no connections (not running, or a monitor older than this). */
int  nsock_open(const char *host, unsigned port);
void nsock_close(void);
int  nsock_state(void);                     /* NETMON_SOCK_*, of the last nsock_open */
const char *nsock_error(void);
int  nsock_available(void);                 /* bytes in `rx` to read */
int  nsock_read(void *dst, int max);        /* what there is, up to max */
int  nsock_peek(void *dst, int max);        /* the same, left there */
int  nsock_write(const void *src, int n);   /* what fits (all of it, for a request), once OPEN */
#endif
