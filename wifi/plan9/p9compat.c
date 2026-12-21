/* p9compat.c — the kernel ether4330.c expects, for a program with no kernel (p9compat.h).
 *
 * PROCESSES. The driver starts two kernel processes (a reader and a timer) and blocks in
 * sleep/tsleep/qlock. Here a process is a coroutine: its own stack, and a switch that
 * happens ONLY where the driver would have blocked — sleep, tsleep, a qlock somebody else
 * holds, and the wait for the chip's interrupt (p9emmc.c, sdiocardintr). Nothing preempts,
 * so anything between two such points runs whole: an SDIO transaction (command + data) is
 * never interleaved with another, which is what the driver's sdiolock was for. One CPU
 * core, no interrupts, no timer tick: a process that waits for time compares the clock
 * each time it is given a turn.
 *
 * ERRORS. waserror() is setjmp on the running process's own stack of labels; error()
 * longjmps to the innermost one. A process that raises an error with no label left (the
 * reader has none of its own) is stopped and p9_fatal says why; from then on every wait
 * in the other processes fails with that text, so the program reaches its error screen
 * instead of waiting for a reader that is gone.
 *
 * NOTHING WAITS FOR EVER. sleep() and qlock() give up after P9_WAIT_MAX_MS; the driver's
 * unbounded register-polling loops are cut by the watchdog (p9_kick / p9_stuck).
 */
#include <stdarg.h>
#include <stdio.h>
#include "p9compat.h"

uint32_t uvm2_now_us(void);

#define NPROC           6               /* process 0, the WiFi worker and the driver's two, Bluetooth's, one spare */
#define STACK_BYTES     (256u * 1024u)
#define STACK_CANARY    0x57494649u         /* "WIFI", at the low end of each stack */
#define P9_WAIT_MAX_MS  10000u
#define LOG_LINE        160

enum { FREE = 0, LIVE, DEAD };

typedef struct Proc {
    struct p9_proc_pub pub;     /* first: `up` points here */
    const char *name;
    uint32_t   *sp;             /* saved stack pointer while not running */
    uint32_t   *stack;          /* its lowest word (null for process 0: the boot stack) */
    void      (*func)(void *);
    void       *arg;
    int         state;
    int         nerr;
    jmp_buf     err[P9_NERR];
} Proc;

static Proc  s_proc[NPROC];
static Proc *s_cur;
struct p9_proc_pub *up;
const char *p9_fatal;
static char s_fatal_text[96];
struct p9_hooks p9_hooks;

/* ── time ───────────────────────────────────────────────────────────────────────────── */
uint32_t p9_ms(void)
{
    /* uvm2_now_us wraps every 71 minutes; the differences are accumulated in 64 bits */
    static uint64_t acc;
    static uint32_t last;
    static int started;
    const uint32_t now = uvm2_now_us();
    if (!started) { started = 1; last = now; }
    acc += (uint32_t)(now - last);
    last = now;
    return (uint32_t)(acc / 1000u);
}
void microdelay(unsigned usecs)
{
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < usecs) { }
}
void delay(unsigned msecs) { microdelay(msecs * 1000u); }
void coherence(void) { }

static uint32_t s_kick_ms;
void p9_kick(void) { s_kick_ms = p9_ms(); }
int  p9_stuck(void) { return (uint32_t)(p9_ms() - s_kick_ms) > P9_STUCK_MS; }

/* ── printing ───────────────────────────────────────────────────────────────────────── */
static void log_line(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0;
    if (n && p9_hooks.log) p9_hooks.log(s);
}
int print(const char *fmt, ...)
{
    static char line[LOG_LINE];     /* (static: no process switch happens inside) */
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    log_line(line);
    return n;
}
int sprint(char *str, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vsprintf(str, fmt, ap);
    va_end(ap);
    return n;
}
int snprint(char *str, size_t len, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(str, len, fmt, ap);
    va_end(ap);
    if (len && n >= (int)len) n = (int)len - 1;     /* Plan 9 returns what was written */
    return n;
}
char *seprint(char *str, char *end, const char *fmt, ...)
{
    va_list ap;
    if (str >= end) return str;
    va_start(ap, fmt);
    int n = vsnprintf(str, (size_t)(end - str), fmt, ap);
    va_end(ap);
    if (n >= end - str) n = (int)(end - str) - 1;
    return str + n;
}
long readstr(ulong offset, void *buf, size_t len, const void *p)
{
    const size_t n = strlen(p);
    if (offset >= n) return 0;
    if (len > n - offset) len = n - offset;
    memcpy(buf, (const char *)p + offset, len);
    return (long)len;
}
void hexdump(const void *p, size_t len, const char *from)
{
    /* the first bytes only: a line of the log is what a photo of the screen can carry */
    const uchar *b = p;
    char hex[3 * 12 + 1] = "";
    for (size_t i = 0; i < len && i < 12; i++) snprintf(hex + 3 * i, 4, " %02x", b[i]);
    print("%s %u:%s", from, (unsigned)len, hex);
}

/* ── processes ──────────────────────────────────────────────────────────────────────── */

/* void p9_swtch(uint32_t **save_sp, uint32_t *new_sp)
 * Saves what the procedure call standard says a call preserves (r4-r11, lr, d8-d15) on the
 * running stack, stores that stack pointer, takes the other one and restores from it. A
 * new process's stack is built to look like one that called this (p9_spawn). */
void p9_swtch(uint32_t **save_sp, uint32_t *new_sp);
__asm__(
    "    .text\n"
    "    .arm\n"
    "    .align 2\n"
    "    .global p9_swtch\n"
    "    .type p9_swtch, %function\n"
    "p9_swtch:\n"
    "    push  {r4-r11, lr}\n"
    "    vpush {d8-d15}\n"
    "    str   sp, [r0]\n"
    "    mov   sp, r1\n"
    "    vpop  {d8-d15}\n"
    "    pop   {r4-r11, pc}\n"
    "    .size p9_swtch, .-p9_swtch\n");
#define SWTCH_FRAME_WORDS (16 + 9)      /* d8-d15 (two words each), r4-r11, pc */

static void proc_stop(const char *why) __attribute__((noreturn));
static void proc_stop(const char *why)
{
    if (why && !p9_fatal) {
        snprintf(s_fatal_text, sizeof s_fatal_text, "%s DIED: %s", s_cur->name, why);
        p9_fatal = s_fatal_text;
    }
    s_cur->state = DEAD;
    for (;;) p9_yield();        /* (never comes back: nothing switches to a dead process) */
}

static void proc_entry(void)
{
    s_cur->func(s_cur->arg);
    proc_stop(nil);
}

void p9_proc_init(void)
{
    memset(s_proc, 0, sizeof s_proc);
    s_cur = &s_proc[0];
    s_cur->name = "main";
    s_cur->state = LIVE;
    up = &s_cur->pub;
    p9_fatal = nil;
    p9_kick();
}

void p9_spawn(const char *name, void (*func)(void *), void *arg)
{
    Proc *p = nil;
    for (int i = 1; i < NPROC; i++)
        if (s_proc[i].state == FREE) { p = &s_proc[i]; break; }
    if (p == nil) error("no free process");
    p->stack = malloc(STACK_BYTES);
    if (p->stack == nil) error(Enomem);
    p->stack[0] = STACK_CANARY;
    uint32_t *top = (uint32_t *)(((uintptr_t)p->stack + STACK_BYTES) & ~(uintptr_t)7);
    p->sp = top - SWTCH_FRAME_WORDS;
    memset(p->sp, 0, SWTCH_FRAME_WORDS * sizeof(uint32_t));
    p->sp[SWTCH_FRAME_WORDS - 1] = (uint32_t)(uintptr_t)proc_entry;
    p->name = name;
    p->func = func;
    p->arg = arg;
    p->nerr = 0;
    p->state = LIVE;
}

void kproc(const char *name, void (*func)(void *), void *arg)
{
    if (p9_hooks.stage) p9_hooks.stage("PROC", name);
    p9_spawn(name, func, arg);
}

const char *p9_proc_name(void) { return s_cur->name; }

/* Every process but the first and `keep` stopped for good, where it stands: they all yield
 * of their own accord (nothing is cut off in the middle of a step), and none is switched to
 * again. Their stacks are given back and their places are free for new ones. */
void p9_stop_all_but(const char *keep)
{
    for (int i = 1; i < NPROC; i++)
        if ((s_proc[i].state == LIVE || s_proc[i].state == DEAD) && &s_proc[i] != s_cur && strcmp(s_proc[i].name, keep) != 0) {
            free(s_proc[i].stack);              /* (nobody runs on it: only the running process does, and it is not one of these) */
            memset(&s_proc[i], 0, sizeof s_proc[i]);
            s_proc[i].state = FREE;
        }
}

void p9_yield(void)
{
    Proc *from = s_cur;
    p9_kick();
    if (from->stack && from->stack[0] != STACK_CANARY && !p9_fatal) {
        snprintf(s_fatal_text, sizeof s_fatal_text, "%s STACK OVERFLOW", from->name);
        p9_fatal = s_fatal_text;
    }
    const int n = (int)(from - s_proc);
    for (int i = 1; i < NPROC; i++) {
        Proc *to = &s_proc[(n + i) % NPROC];
        if (to->state != LIVE) continue;
        s_cur = to;
        up = &to->pub;
        p9_swtch(&from->sp, to->sp);
        return;                 /* (back here when somebody switches to `from` again) */
    }
}

/* ── errors ─────────────────────────────────────────────────────────────────────────── */
jmp_buf *p9_pusherror(void)
{
    if (s_cur->nerr >= P9_NERR) proc_stop("error stack full");
    return &s_cur->err[s_cur->nerr++];
}
void nexterror(void)
{
    if (s_cur->nerr <= 0) proc_stop(up->errstr ? up->errstr : "error");
    longjmp(s_cur->err[--s_cur->nerr], 1);
}
void error(const char *str)
{
    up->errstr = str;
    nexterror();
}
void poperror(void)
{
    if (s_cur->nerr > 0) s_cur->nerr--;
}
void okay(int status) { USED(status); }
void p9_assert_failed(int line)
{
    static char text[32];
    snprintf(text, sizeof text, "assert line %d", line);
    error(text);
}

/* ── locks and sleep ────────────────────────────────────────────────────────────────── */
void lock(Lock *l)   { USED(l); }       /* spin locks guard against interrupts and other */
void unlock(Lock *l) { USED(l); }       /* cores: there are none here */

void qlock(QLock *q)
{
    const uint32_t t0 = p9_ms();
    while (q->locked) {
        if (p9_fatal) error(p9_fatal);
        if ((uint32_t)(p9_ms() - t0) > P9_WAIT_MAX_MS) error("qlock: held too long");
        p9_yield();
    }
    q->locked = 1;
}
void qunlock(QLock *q) { q->locked = 0; }
int canqlock(QLock *q)
{
    if (q->locked) return 0;
    q->locked = 1;
    return 1;
}

int return0(void *arg) { USED(arg); return 0; }

void sleep(Rendez *r, int (*cond)(void *), void *arg)
{
    USED(r);
    const uint32_t t0 = p9_ms();
    while (!cond(arg)) {
        if (p9_fatal) error(p9_fatal);
        if ((uint32_t)(p9_ms() - t0) > P9_WAIT_MAX_MS) error("sleep: no wakeup in 10 s");
        p9_yield();
    }
}
void tsleep(Rendez *r, int (*cond)(void *), void *arg, unsigned msecs)
{
    USED(r);
    const uint32_t t0 = p9_ms();
    do {
        p9_yield();
    } while (!cond(arg) && (uint32_t)(p9_ms() - t0) < msecs);
}
void wakeup(Rendez *r) { USED(r); }     /* (a sleeper tests its condition at its next turn) */

/* ── files ──────────────────────────────────────────────────────────────────────────── */
#define NFILES 8                /* both chips' three files (netsvc.c, s_fw), with room: at 4 the 43430's .txt and .clm_blob were dropped in silence */
static struct { const char *name; const uchar *data; ulong len; } s_file[NFILES];
static int s_files;

void p9_file_add(const char *name, const uchar *data, ulong len)
{
    for (int i = 0; i < s_files; i++)                   /* (given again: the WiFi side started a second time in a life) */
        if (!strcmp(s_file[i].name, name)) { s_file[i].data = data; s_file[i].len = len; return; }
    if (s_files >= NFILES) return;
    s_file[s_files].name = name;
    s_file[s_files].data = data;
    s_file[s_files].len = len;
    s_files++;
}

Chan *namec(const char *name, unsigned func, unsigned flags, unsigned opt)
{
    USED(func); USED(flags); USED(opt);
    if (p9_hooks.stage) p9_hooks.stage("FILE", name);
    for (int i = 0; i < s_files; i++) {
        if (strcmp(s_file[i].name, name) != 0) continue;
        if (s_file[i].data == nil || s_file[i].len == 0) break;
        Chan *c = malloc(sizeof *c);
        if (c == nil) error(Enomem);
        c->type = 0;
        c->data = s_file[i].data;
        c->len = s_file[i].len;
        c->name = s_file[i].name;
        c->passes = 0;
        return c;
    }
    error(Enonexist);
}
void cclose(Chan *c) { free(c); }

static int ramread(Chan *c, void *buf, size_t len, ulong off)
{
    p9_kick();
    if (off == 0) c->passes++;
    if (p9_hooks.progress) p9_hooks.progress(c->name, c->passes, off, c->len);
    if (off >= c->len) return 0;
    if (len > c->len - off) len = c->len - off;
    memcpy(buf, c->data + off, len);
    return (int)len;
}
static struct p9_device s_ramdev = { ramread };
struct p9_device *devtab[1] = { &s_ramdev };

/* ── control commands ───────────────────────────────────────────────────────────────── */
void cmderror(Cmdbuf *cb, const char *err)
{
    if (cb->argc > 0) print("ctl %s: %s", cb->f[0], err);
    error(err);
}
Cmdbuf *parsecmd(const void *str, long n)
{
    USED(n);                    /* (a NUL-terminated string, as Circle passes it) */
    Cmdbuf *cb = malloc(sizeof *cb);
    if (cb == nil) error(Enomem);
    strncpy(cb->buf, str, sizeof cb->buf - 1);
    cb->buf[sizeof cb->buf - 1] = 0;
    cb->argc = 0;
    char *save = nil;
    for (unsigned i = 0; i < nelem(cb->f); i++) {
        char *p = strtok_r(i == 0 ? cb->buf : nil, " \t\n", &save);
        cb->f[i] = p;
        if (p == nil) break;
        cb->argc++;
    }
    return cb;
}
Cmdtab *lookupcmd(Cmdbuf *cb, Cmdtab *ct, size_t n)
{
    if (cb->argc == 0) cmderror(cb, "command expected");
    for (size_t i = 0; i < n; i++, ct++)
        if (strcasecmp(cb->f[0], ct->cmd) == 0) return ct;
    cmderror(cb, "invalid command");
}

/* ── blocks, queues, the device ─────────────────────────────────────────────────────── */
#define BLOCK_HEADROOM 64u      /* room in front of the data for the headers padblock adds */

Block *allocb(size_t size)
{
    Block *b = malloc(sizeof(Block) + BLOCK_HEADROOM + size);
    if (b == nil) error(Enomem);
    b->next = nil;
    b->buf = b->data;
    b->lim = b->buf + BLOCK_HEADROOM + size;
    b->wp = b->buf + BLOCK_HEADROOM;
    b->rp = b->wp;
    return b;
}
void freeb(Block *b) { free(b); }
Block *padblock(Block *b, int size)
{
    if (size <= 0 || b->rp - b->buf < size) error("padblock: no room");
    b->rp -= size;
    return b;
}
unsigned qlen(Queue *q) { return q->nelem; }
Block *qget(Queue *q)
{
    Block *b = q->first;
    if (b == nil) return nil;
    q->first = b->next;
    if (q->first == nil) q->last = nil;
    q->nelem--;
    return b;
}
void qpass(Queue *q, Block *b)
{
    b->next = nil;
    if (q->first == nil) q->first = b; else q->last->next = b;
    q->last = b;
    q->nelem++;
}

ushort nhgets(const void *p)
{
    const uchar *b = p;
    return (ushort)((b[0] << 8) | b[1]);
}
uint nhgetl(const void *p)
{
    const uchar *b = p;
    return ((uint)b[0] << 24) | ((uint)b[1] << 16) | ((uint)b[2] << 8) | b[3];
}
int parseether(uchar *addr, const char *str)
{
    for (int i = 0; i < Eaddrlen; i++) {
        char buf[3], *end = nil;
        if (str[0] == 0 || str[1] == 0) return -1;
        buf[0] = str[0]; buf[1] = str[1]; buf[2] = 0;
        str += 2;
        if (i < Eaddrlen - 1 && *str == ':') str++;
        addr[i] = (uchar)strtoul(buf, &end, 16);
        if (end == nil || *end != 0) return -1;
    }
    return *str == 0 ? 0 : -1;
}

static ether_pnp_t *s_pnp;
static Ether s_ether;
static Queue s_oq;
void ether4330link(void);       /* the driver's one exported function */

void addethercard(const char *name, ether_pnp_t *pnp) { USED(name); s_pnp = pnp; }

Ether *p9_ether_probe(void)
{
    ether4330link();
    if (s_pnp == nil) return nil;
    memset(&s_ether, 0, sizeof s_ether);
    memset(&s_oq, 0, sizeof s_oq);
    s_ether.oq = &s_oq;
    s_pnp(&s_ether);
    return &s_ether;
}
void etheriq(Ether *ether, Block *block, unsigned flag)
{
    USED(ether); USED(flag);
    if (p9_hooks.frame) p9_hooks.frame(block->rp, BLEN(block));
    freeb(block);
}
void etherscanresult(Ether *ether, const void *buf, long len)
{
    USED(ether);
    if (p9_hooks.scan) p9_hooks.scan(buf, len);
}
