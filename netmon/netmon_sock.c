/* netmon_sock.c — core 0's side of the monitor's one TCP connection (netmon_sock.h). */
#include <stdint.h>
#include <string.h>
#include "netmon.h"
#include "netmon_sock.h"

#define S NETMON_SOCK
static uint32_t s_mine;             /* the order this program gave; 0: none yet */

static int served(void) { return NETMON->magic == NETMON_MAGIC && S->magic == NETMON_SOCK_MAGIC; }
static int taken(void)  { return s_mine && served() && S->order_n == s_mine && S->taken_n == s_mine; }
static void barrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }      /* (a dmb on the Pi) */

int nsock_open(const char *host, unsigned port)
{
    if (!served() || !host || !host[0] || !port || port > 65535u) return 0;
    memset(S->host, 0, sizeof S->host);
    strncpy(S->host, host, sizeof S->host - 1);
    S->port = port;
    barrier();
    s_mine = S->order_n + 1u;
    if (!s_mine) s_mine = 1;
    S->order_n = s_mine;
    return 1;
}

void nsock_close(void)
{
    if (!served() || !s_mine) return;
    S->port = 0;
    barrier();
    s_mine = S->order_n + 1u;
    if (!s_mine) s_mine = 1;
    S->order_n = s_mine;
    s_mine = 0;
}

int nsock_state(void)
{
    if (!s_mine) return NETMON_SOCK_IDLE;
    if (!served() || S->order_n != s_mine) return NETMON_SOCK_FAILED;      /* the monitor went, or another program took it */
    if (S->taken_n != s_mine) return NETMON_SOCK_RESOLVING;
    return (int)S->state;
}

const char *nsock_error(void)
{
    if (!served()) return "the network monitor is not running";
    if (s_mine && S->order_n != s_mine) return "the connection was taken over";
    return S->error;
}

int nsock_available(void)
{
    if (!taken()) return 0;
    const uint32_t n = S->rx_w - S->rx_r;
    return n > NETMON_SOCK_RX ? 0 : (int)n;
}

static int copy_out(void *dst, int max, int consume)
{
    int n = nsock_available();
    if (n > max) n = max;
    if (n <= 0) return 0;
    barrier();                                          /* the index read, then the data */
    const uint32_t r = S->rx_r, at = r & (NETMON_SOCK_RX - 1u), first = NETMON_SOCK_RX - at;
    if ((uint32_t)n <= first) memcpy(dst, S->rx + at, (size_t)n);
    else { memcpy(dst, S->rx + at, first); memcpy((uint8_t *)dst + first, S->rx, (size_t)n - first); }
    if (consume) { barrier(); S->rx_r = r + (uint32_t)n; }
    return n;
}
int nsock_read(void *dst, int max) { return copy_out(dst, max, 1); }
int nsock_peek(void *dst, int max) { return copy_out(dst, max, 0); }

int nsock_write(const void *src, int n)
{
    if (!taken() || S->state != NETMON_SOCK_OPEN || n <= 0) return 0;
    const uint32_t room = NETMON_SOCK_TX - (S->tx_w - S->tx_r);
    if ((uint32_t)n > room) n = (int)room;
    const uint32_t w = S->tx_w;
    for (int i = 0; i < n; i++) S->tx[(w + (uint32_t)i) & (NETMON_SOCK_TX - 1u)] = ((const uint8_t *)src)[i];
    barrier();                                          /* the data, then the index */
    S->tx_w = w + (uint32_t)n;
    return n;
}
