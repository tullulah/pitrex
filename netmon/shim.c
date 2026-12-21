/* shim.c — the little the network code asks of a program around it, for the monitor, which
 * has none: the clock, the controller's base clock, a heap. */
#include <stdint.h>
#include <stddef.h>
#include "netmon.h"
#include "netmon_sock.h"

#include "uvm2_pitrex.h"     /* UVM2_PITREX_PERI_BASE */
uint32_t uvm2_now_us(void) { return *(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x003004u); }      /* the system timer's low word, as the SDK's */
int32_t lib_bcm2835_vc_get_clock_rate(uint32_t id) { (void)id; return (int32_t)NETMON->emmc_hz; }

extern char __heap_start[];
static char *s_break;
/* the heap stops where the connection's rings begin (netmon_sock.h); core 2's own stack is above them */
char *netmon_heap_end(void) { return s_break ? s_break : __heap_start; }
void *_sbrk(ptrdiff_t incr)
{
    if (!s_break) s_break = __heap_start;
    if ((uintptr_t)s_break + (uintptr_t)incr > NETMON_SOCK_BASE) return (void *)-1;
    char *was = s_break;
    s_break += incr;
    return was;
}
/* the C library's other calls into a system that is not there */
int _write(int f, const char *p, int n) { (void)f; (void)p; return n; }
int _read(int f, char *p, int n) { (void)f; (void)p; (void)n; return 0; }
int _close(int f) { (void)f; return -1; }
int _lseek(int f, int o, int w) { (void)f; (void)o; (void)w; return 0; }
int _fstat(int f, void *s) { (void)f; (void)s; return -1; }
int _isatty(int f) { (void)f; return 1; }
int _getpid(void) { return 1; }
int _kill(int p, int s) { (void)p; (void)s; return -1; }
void _exit(int c) { (void)c; for (;;) { } }

/* times the monitor restarted the WiFi side because the chip stopped sending (netsvc.c):
 * here, not among the side's own variables, so that the restart keeps the count */
uint32_t netmon_stall_restarts;

/* THE PASSWORD, KEPT for the stall recovery (netsvc.c, wifi_again): the WiFi side wipes its
 * own copy once the join is asked for, and the table's is wiped when read; a restart of the
 * side by itself has nobody to give it again. Wiped here whenever the WiFi side goes off. */
uint8_t netmon_keep_pass[64];
int netmon_keep_pass_len = -1;

/* the WiFi side's log ring (netsvc.c, netlog): here so that a restart of the side does not
 * wipe what it said just before (16384: netsvc.c's LOG_RING) */
char     netmon_ring[16384];
uint32_t netmon_ring_w, netmon_ring_r;
/* where it is, in the table: the menu copies it into the card's radio.log (netmon.h) */
void netmon_publish_ring(void)
{
    NETMON->mon_ring = netmon_ring;
    NETMON->mon_ring_w = &netmon_ring_w;
    NETMON->mon_ring_size = sizeof netmon_ring;
    NETMON->mon_ring_magic = NETMON_MON_RING_MAGIC;
}
