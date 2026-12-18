/* p9compat.h — what Plan 9's ether4330.c asks of its kernel, answered in plain C for a
 * program with no operating system under it (the PiTrex: one thread, no interrupts).
 *
 * The driver is compiled with -D__circle__, the branch Circle (R. Stange) added to it, so
 * the names and shapes here are the ones Circle's addon/wlan/p9*.h give it. The
 * implementation is not Circle's: see p9compat.c (processes, locks, errors, files) and
 * p9emmc.c (the SDIO host).
 */
#ifndef WIFI_P9COMPAT_H
#define WIFI_P9COMPAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <setjmp.h>

/* ── types and small macros ─────────────────────────────────────────────────────────── */
#define nil 0
#define USED(var) ((void)(var))
#define nelem(array) (sizeof(array) / sizeof((array)[0]))
#define ROUNDUP(val, num) (((val) + (num) - 1) / (num) * (num))
#define ROUND(val, num) ROUNDUP(val, num)
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#define Mhz 1000000U

typedef unsigned char      uchar;
typedef unsigned short     ushort;
typedef unsigned int       uint;
typedef unsigned long      ulong;
typedef unsigned long long uvlong;
typedef uint32_t           u32int;
typedef uintptr_t          uintptr;

#define sdmalloc malloc
#define sdfree   free

/* ── printing: every line goes to the program's log (p9_hooks.log), not to a console ── */
#define print   p9_print
#define sprint  p9_sprint
#define snprint p9_snprint
#define seprint p9_seprint
int   print(const char *fmt, ...);
int   sprint(char *str, const char *fmt, ...);
int   snprint(char *str, size_t len, const char *fmt, ...);
char *seprint(char *str, char *end, const char *fmt, ...);
#define READSTR 1000
#define readstr p9_readstr
long  readstr(ulong offset, void *buf, size_t len, const void *p);
#define cistrcmp  strcasecmp
#define cistrncmp strncasecmp
#define hexdump p9_hexdump
void  hexdump(const void *p, size_t len, const char *from);

#define assert(x) do { if (!(x)) p9_assert_failed(__LINE__); } while (0)
void p9_assert_failed(int line) __attribute__((noreturn));

/* ── errors: waserror / error / nexterror / poperror, on setjmp ─────────────────────── */
#define P9_NERR 32
#define error p9_error
void error(const char *str) __attribute__((noreturn));
void nexterror(void) __attribute__((noreturn));
void poperror(void);
jmp_buf *p9_pusherror(void);
#define waserror() setjmp(*p9_pusherror())
#define Eio       "I/O error"
#define Enomem    "Not enough memory"
#define Enonexist "File does not exist"
void okay(int status);

/* ── processes, locks, sleep ────────────────────────────────────────────────────────── */
typedef struct Lock { int unused; } Lock;
#define lock   p9_lock
#define unlock p9_unlock
void lock(Lock *l);
void unlock(Lock *l);

typedef struct QLock { volatile int locked; } QLock;
void qlock(QLock *q);
void qunlock(QLock *q);
int  canqlock(QLock *q);

typedef struct Rendez { int unused; } Rendez;
#define sleep  p9_sleep
#define wakeup p9_wakeup
void sleep(Rendez *r, int (*cond)(void *), void *arg);
void tsleep(Rendez *r, int (*cond)(void *), void *arg, unsigned msecs);
void wakeup(Rendez *r);
int  return0(void *arg);

#define kproc p9_kproc
void kproc(const char *name, void (*func)(void *), void *arg);

/* the running process, as the driver sees it */
#define up p9_up
struct p9_proc_pub {
    Rendez      sleep;
    const char *errstr;
    char        genbuf[256];
};
extern struct p9_proc_pub *up;

/* ── time ───────────────────────────────────────────────────────────────────────────── */
#define delay      p9_delay
#define microdelay p9_microdelay
void delay(unsigned msecs);
void microdelay(unsigned usecs);
void coherence(void);

/* ── GPIO and clocks (p9emmc.c) ─────────────────────────────────────────────────────── */
enum gpio_mode_t { Alt0 = 4, Alt1 = 5, Alt2 = 6, Alt3 = 7, Alt4 = 3, Alt5 = 2 };
void gpiosel(unsigned pin, enum gpio_mode_t mode);
void gpiopulloff(unsigned pin);
void gpiopullup(unsigned pin);
unsigned getclkrate(unsigned clk);
#define ClkEmmc 1

/* ── the SDIO host (p9emmc.c) ───────────────────────────────────────────────────────── */
typedef struct SDio {
    const char *devname;
    int  (*init)(void);
    void (*enable)(void);
    int  (*inquiry)(char *buf, int len);
    int  (*cmd)(u32int cmd, u32int arg, u32int *resp);
    void (*iosetup)(int write, void *buf, int blksize, int blkcount);
    void (*io)(int write, uchar *buf, int len);
} SDio;
extern SDio sdio;

/* ── files: the firmware, read from copies in RAM ───────────────────────────────────── */
typedef struct Chan {
    unsigned     type;
    const uchar *data;
    ulong        len;
    const char  *name;
    unsigned     passes;        /* how many times a read started again at offset 0 */
} Chan;
Chan *namec(const char *name, unsigned func, unsigned flags, unsigned opt);
#define Aopen 0
#define OREAD 0
void cclose(Chan *c);
#define devtab p9_devtab
struct p9_device { int (*read)(Chan *c, void *buf, size_t len, ulong off); };
extern struct p9_device *devtab[];

/* ── control commands ───────────────────────────────────────────────────────────────── */
typedef struct Cmdtab { unsigned index; const char *cmd; unsigned maxargs; } Cmdtab;
typedef struct Cmdbuf { char buf[200]; unsigned argc; char *f[10]; } Cmdbuf;
void    cmderror(Cmdbuf *cb, const char *err) __attribute__((noreturn));
Cmdbuf *parsecmd(const void *str, long n);
Cmdtab *lookupcmd(Cmdbuf *cb, Cmdtab *ct, size_t n);

/* ── network blocks and the Ether device ────────────────────────────────────────────── */
#include "etherevent.h"
#define Eaddrlen     6
#define ETHERHDRSIZE (Eaddrlen + Eaddrlen + 2)

typedef struct Block {
    struct Block *next;
    uchar *buf;
    uchar *lim;
    uchar *wp;
    uchar *rp;
    uchar  data[];
} Block;
#define BLEN(b) ((b)->wp - (b)->rp)
Block *allocb(size_t size);
void   freeb(Block *b);
Block *padblock(Block *b, int size);

typedef struct Queue { Block *first; Block *last; unsigned nelem; } Queue;
unsigned qlen(Queue *q);
Block   *qget(Queue *q);
void     qpass(Queue *q, Block *b);

typedef struct Ether {
    void  *ctlr;
    void  *arg;
    uchar  ea[Eaddrlen];
    uchar  addr[Eaddrlen];
    Queue *oq;
    void (*attach)(struct Ether *edev);
    void (*transmit)(struct Ether *edev);
    long (*ifstat)(struct Ether *edev, void *buf, long size, ulong offset);
    long (*ctl)(struct Ether *edev, const void *buf, long n);
    void (*getbssid)(struct Ether *edev, void *bssid);
    void (*scanbs)(void *arg, uint secs);
    void (*setevhndlr)(struct Ether *edev, ether_event_handler_t *hndlr, void *context);
    void (*setmulticast)(struct Ether *edev, void *buf, long n);
    void (*shutdown)(struct Ether *edev);
} Ether;

#define nhgets p9_nhgets
#define nhgetl p9_nhgetl
ushort nhgets(const void *p);
uint   nhgetl(const void *p);
int    parseether(uchar *addr, const char *str);

typedef int ether_pnp_t(Ether *edev);
void addethercard(const char *name, ether_pnp_t *pnp);
/* a received frame, and one record of a scan: both are the PROGRAM's to take (p9_hooks) */
void etheriq(Ether *ether, Block *block, unsigned flag);
void etherscanresult(Ether *ether, const void *buf, long len);

/* ═══ what the program gives and gets (not part of what the driver sees) ═══════════════ */

/* The program's callbacks. Any may be null. They run on whichever process got there. */
struct p9_hooks {
    void (*log)(const char *line);                       /* one line the driver printed */
    void (*stage)(const char *what, const char *detail); /* a step began (see p9compat.c) */
    void (*progress)(const char *file, unsigned pass, ulong off, ulong len); /* a file being read */
    void (*scan)(const uchar *rec, long len);            /* one escan event's payload */
    void (*frame)(const uchar *data, long len);          /* a received ethernet frame */
};
extern struct p9_hooks p9_hooks;

/* A file the driver may open by name: `data` stays the caller's and must stay valid. */
void p9_file_add(const char *name, const uchar *data, ulong len);
/* The driver's device: p9_ether_probe runs the driver's link + pnp functions and returns
 * it (null if the driver registered nothing). */
Ether *p9_ether_probe(void);

/* The processes. The caller of p9_proc_init becomes process 0. p9_spawn starts another on
 * its own stack; p9_yield runs every other live process once, in turn. */
void p9_proc_init(void);
void p9_spawn(const char *name, void (*func)(void *), void *arg);
void p9_stop_all_but(const char *keep);      /* (called by the first process) */
void p9_yield(void);
const char *p9_proc_name(void);
/* Set when a process died of an error nobody was waiting for; then every wait fails. */
extern const char *p9_fatal;
/* THE WATCHDOG. The driver has loops that poll a chip register with no bound. Every yield,
 * every piece of a file read and every stage is progress; an SDIO command issued when
 * there has been none for P9_STUCK_MS fails with an error instead of going out (p9emmc.c),
 * which unwinds the loop through the driver's own error handling. */
#define P9_STUCK_MS 8000u
void p9_kick(void);
int  p9_stuck(void);
uint32_t p9_ms(void);

/* The SDIO host's counters, for the screen (p9emmc.c). */
struct p9_sdio_stats {
    uint32_t cmds;          /* commands issued */
    uint32_t errors;        /* ...that failed (CMD5's expected no-answers included) */
    uint32_t last_cmd;      /* the last command's index and argument */
    uint32_t last_arg;
    uint32_t err_cmd;       /* the last FAILED command: index, argument, the controller's */
    uint32_t err_arg;       /*   INTERRUPT and STATUS registers at the failure */
    uint32_t err_intr;
    uint32_t err_stat;
    uint32_t data_errors;   /* data phases that failed */
    uint32_t cardintrs;     /* times the controller showed the card's interrupt */
    uint32_t polls;         /* times the wait for it gave up and let the driver ask the chip */
    uint32_t base_hz;       /* the controller's base clock */
    uint32_t hz;            /* the bus clock asked for */
    uint32_t width4;        /* 1 once the host follows the chip to four data lines */
};
extern struct p9_sdio_stats p9_sdio_stats;

/* The WiFi driver's counters (ether4330.c), for the screen. */
struct p9_wl_stats {
    uint32_t tx, rx;        /* frames sent to the chip, taken from it */
    uint32_t tx_ms, rx_ms;  /* p9_ms() of the last of each */
    uint32_t txfull;        /* a send stopped by the chip's window (txseq == txwindow)... */
    uint32_t txfc;          /* ...or by its flow control (fcmask bit 2) */
    uint32_t rxbad;         /* frames with a bad length check */
    uint8_t  txseq, txwindow, fcmask, where;   /* where: the receive process, 1 reading, 2 waiting, 3 handling */
    uint32_t ints_or;       /* every interrupt status bit the chip has raised */
    uint32_t mbox_or;       /* every mailbox bit it has sent (Linux brcmfmac: 0x10 = its firmware halted) */
    uint32_t ch[4];         /* frames taken, by channel: control, event, data, other */
    uint8_t  ev[4];         /* the last events' types (evn & 3 is the next to be written) */
    uint32_t evn;
    uint32_t glomdesc, glomsuper, glomsub, glomlost;   /* superframes: descriptors, superframes, frames taken from them, lost */
    volatile uint32_t hold; /* TEST: non-zero holds sending as a closed window would (written over WiFi: the stall recovery's test) */
};
extern struct p9_wl_stats p9_wl_stats;

#endif
