/* vmm_uvm2.c — VMMenu's host layer, on the uvmc2-sdk: a PiTrex's bare-metal menu.
 *
 * VMMenu (third_party/VMMenu, Chad Gray, GPL v3) is written against a short list of functions
 * its host provides — draw a line, send the frame, read a key, start a game — and it has one
 * such layer per host it runs on (DOS with a ZVG card, Linux and Windows with SDL, and in the
 * PiTrex project's copy Linux on the PiTrex). This is the one for a PiTrex WITHOUT Linux: the
 * menu is the card's resident program (PITREX_LOADER in the Makefile), it is drawn with the
 * SDK, and a game is another image read off the card and started.
 *
 * THE MENU'S SOURCES ARE NOT TOUCHED. What they ask of the host is declared by their own
 * headers (Linux/LinuxVMM.h, VMMSDL/VMM-SDL.h) and defined here.
 *
 * THE SCREEN. The menu draws on a field of X_MIN..X_MAX by Y_MIN..Y_MAX (1024 x 768, a
 * landscape monitor) and has a "rotation" setting for a monitor on its side, in which it lays
 * the screen out 768 x 1024 and turns every line as it goes out. A Vectrex's tube IS the
 * monitor on its side, without having been turned: so the menu is run with that setting, laid
 * out upright, and its lines go out as it laid them out. The SDK fits that field to the tube
 * (uvm2_view_field) with the console's own calibration.
 *
 * THE GAMES. vmmenu.ini's lines are  manufacturer|title|parent|clone ; on a host with MAME
 * the last field is what MAME is told to run. Here it is  image[,parameter] : the program in
 * piZero2/ and, for a program that runs something else (the Vectrex emulator, a cartridge),
 * what it is given; a second parameter may follow a second comma.
 * hardware/pitrex/make_vmmenu_ini.py writes the file.
 */
#include <stdint.h>
#include "vmmstddef.h"
#include "LinuxVMM.h"
#include "VMM-SDL.h"
#include "iniparser.h"
#include "gamelist.h"
#include "uvm2_draw.h"
#include "uvm2_config.h"
#include "uvm2_pitrex_loader.h"
#include "uvm2_uvp.h"
#include "uvm2_text.h"
#include "baremetal/ff.h"
#include "vmm_music.h"
#include "vmm_logo.h"
#include "uvm2_sd.h"
#include "../gen/vmm_version.h"         /* VMM_VERSION: what an update is compared with */
#include "netmon_client.h"
#include "uvm2_pitrex_pad.h"
static int bt_pad_in(void) { return UVM2_PITREX_PAD->magic == UVM2_PITREX_PAD_MAGIC && UVM2_PITREX_PAD->on == 1; }

/* ── the SDK's v_* calls (rp2350-sdk/sdk_rp2350.c), as the ports use them ── */
extern void    v_WaitRecal(void);
extern uint8_t v_readButtons(void);
extern void    v_readJoystick1Analog(void);
extern void    v_setAnalog(int on);
extern void    v_directDraw32(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t brightness);
extern unsigned char currentButtonState;         /* bit k set = button k+1 held */
extern signed char   currentJoy1X, currentJoy1Y; /* -127..127, right and up positive */
void uvm2_loader_again(void);                    /* the SDK's resident entry: this image, from the top */
int  uvm2_pitrex_park_core1(void);               /* core 1 off the bus and parked (uvm2_pitrex_main.c) */

/* THE MENU FROM THE TOP AGAIN. Its start-up hands the bus to core 1 — which it finds parked
 * when a game came back, because the game parked it. Restarting from inside the menu it is not:
 * it is still drawing, the start-up launches it a second time, and the screen stayed black
 * (2026-11-24, leaving "Uninstall game"). So it is parked first, as a game does. */
/* ── THE NETWORK is a resident program on core 2 (hardware/pitrex/netmon): the menu starts
 * it once per power-on and tells it to join or to leave. Whether it joins when the console
 * starts is the "autoconnect" line of config/wifi.cfg, which Settings > WiFi also changes.
 * It stays up while the menu starts again, and through the start of a program that carries
 * the monitor's client (netmon_image_aware). Any other program expects the board as it
 * always was: before one starts, the radio goes off and the card back to the controller
 * the programs' own driver uses (netmon_stop). ── */
static void net_start_held(void);
void uvm2_pitrex_before_launch(const void *image, unsigned bytes)
{
    net_start_held();
#ifdef NETMON_LOCAL
    /* the first Zero: the same, but Bluetooth goes off too (nobody would call the monitor), and
     * before a program that does carry the client the monitor steps aside for its start */
    if (netmon_image_aware(image, bytes)) netmon_park(); else netmon_quit();
#else
    if (!netmon_image_aware(image, bytes)) netmon_stop();
#endif
}

/* THE WIFI MARK, top right of the menu, in every frame while the console has an address: a
 * dot and three arcs over it, from 135 to 45 degrees, each arc one bezier (a quarter of a
 * circle: KAPPA is where its controls go). */
#define WIFI_MARK_BRIGHT 31               /* full: setcolour's scale (BRIGHT_STEPS, further down) */
#define WIFI_MARK_X    330                /* the dot */
#define WIFI_MARK_Y    440
#define WIFI_MARK_STEP 20                 /* from one arc to the next */
static void wifi_mark(void)
{
    static const float KAPPA = 0.55228f, D = 0.70711f;
    if (NETMON->magic != NETMON_MAGIC || NETMON->state != NETMON_UP) return;
    setcolour(0, WIFI_MARK_BRIGHT);
    drawvector((point){ WIFI_MARK_X - 3, WIFI_MARK_Y }, (point){ WIFI_MARK_X + 3, WIFI_MARK_Y }, 0, 0);
    for (int arc = 1; arc <= 3; arc++) {
        const float e = D * (float)(arc * WIFI_MARK_STEP), k = e * KAPPA;     /* (the tangents at 45 degrees) */
        const point c[4] = { { -e, e }, { -e + k, e + k }, { e - k, e + k }, { e, e } };
        vmm_draw_curve(c, 4, WIFI_MARK_X, WIFI_MARK_Y);
    }
}

static void restart_menu(void)
{
    uvm2_pitrex_park_core1();
    uvm2_loader_again();
}

/* ── What the menu keeps in its host (VMM-SDL.c's own globals). ── */
int optz[16];                     /* the user's settings, by `enum options` */
int keyz[11];                     /* the key code of each action, by k_* */
int MouseX, MouseY, mdx, mdy;     /* a spinner or trackball: none here */

/* Where the programs are (prune_card.py). On a card for both Pis the Zero 2's are the ones the
 * user sees, in games/; the first Zero's builds of the same programs are in piZero1/, hidden,
 * where the baremetal tree keeps that board's programs. */
#if defined(__ARM_ARCH) && __ARM_ARCH < 7
#define IMAGE_FOLDER      "piZero1/"
#else
#define IMAGE_FOLDER      "games/"
#endif
#define BRIGHT_STEPS      31      /* setcolour's brightness goes 0..31 */
#define SDK_BRIGHT_MAX    127

static uint8_t s_bright = SDK_BRIGHT_MAX;

/* The field the menu lays out in, for the SDK to fit: upright or as a landscape monitor,
 * whichever the setting says. Asked each frame because the menu's own settings screen can
 * change it. */
static void fit_field(void)
{
    static int fitted = -1;
    const int upright = (optz[o_rot] & 1);
    if (upright == fitted) return;
    fitted = upright;
    if (upright) uvm2_view_field(Y_MIN, Y_MAX, X_MIN, X_MAX, 0, 0);
    else         uvm2_view_field(X_MIN, X_MAX, Y_MIN, Y_MAX, 0, 0);
}

/* THE TUBE IS UPRIGHT, WHATEVER THE SETTINGS FILE SAYS. The menu takes its layout from
 * `rotation` in vmmenu.cfg, and offers it as its first option — where one press of the start
 * button sets it back to 0, the landscape monitor, and the menu saves that. On a Vectrex that
 * is the whole menu drawn across the width of a tall tube, a third of its size (2026-11-24, a
 * photograph of exactly that). The setting describes how a monitor is mounted, and here that
 * is not a choice: when the menu reads it, it is given the upright one. (The link wraps the
 * settings reader for this: the Makefile.) */
#define ROTATION_KEY      "interface:rotation"
#define ROTATION_UPRIGHT  1       /* the menu's "monitor on its side" layout: 768 x 1024 */
int __real_iniparser_getint(const dictionary *d, const char *key, int notfound);
int __wrap_iniparser_getint(const dictionary *d, const char *key, int notfound)
{
    if (strcmp(key, ROTATION_KEY) == 0) return ROTATION_UPRIGHT;
    return __real_iniparser_getint(d, key, notfound);
}

/* ── WHERE THE USER WAS, ACROSS A GAME. A game is left by restarting this image from the top, so
 * the menu would open on its first entry every time. The selection is kept, as positions in the
 * menu's own lists, in the block the resident image keeps across a program
 * (uvm2_pitrex_loader_keep: zero on a fresh start, untouched by a game). ── */
#define KEPT_MAGIC   0x564D4D31u          /* "VMM1" */
#define KEPT_NAME    60                   /* g_node's name[60] */
typedef struct {
    uint32_t magic;
    uint32_t manuf, game, clone;          /* steps from the list's first group / game / clone */
    char     name[KEPT_NAME];             /* the game's, to tell a changed list from this one */
    uint32_t calibration_offered;         /* this power-on: see first_start below */
    uint32_t greeted;                     /* this power-on: the start-up voice has played */
    uint32_t wifi;                        /* this power-on: 0 as the configuration says, 1 joined by hand, 2 left by hand */
    uint32_t bt;                          /* the same for Bluetooth: 0, 1 switched on by hand, 2 switched off by hand */
    uint32_t net_started;                 /* the menu started the network by itself and no program has run since: back here
                                           * means it died, and it is not started again without being asked (startZVG) */
} kept_t;
static kept_t *kept(void) { return (kept_t *)uvm2_pitrex_loader_keep(); }
static void net_start_held(void) { kept()->net_started = 0; }

/* The start-up voice, once per power-on: not again each time a game comes back to the menu.
 * Called by the SDK's start-up while this core still has the bus to itself. */
void uvm2_pitrex_before_core1(void)
{
    extern void uvm2_pitrex_tidy_card(void);    /* uvm2_sd_pitrex.c: one settings folder, the games' files in theirs */
    extern int uvm2_pitrex_board_settings(void);
    kept_t *k = kept();
    uvm2_pitrex_tidy_card();
    if (uvm2_pitrex_board_settings()) uvm2_config_load();   /* the card was in the other Pi: this one's calibration */
    if (k->greeted) return;
    k->greeted = 1;
    vmm_greeting();
}

/* The menu's own state (vmmenu.c's globals) and the list it starts on. */
extern m_node *vectorgames;
extern g_node *sel_game, *sel_clone;
static m_node *s_first_manuf;

static uint32_t steps(const void *from, const void *to, int what)
{
    uint32_t n = 0;
    if (what == 0) { const m_node *m = from; while (m && m != to && n < 1000u) { m = m->nmanuf; n++; } }
    if (what == 1) { const g_node *g = from; while (g && g != to && n < 1000u) { g = g->next; n++; } }
    if (what == 2) { const g_node *g = from; while (g && g != to && n < 1000u) { g = g->nclone; n++; } }
    return n;
}

/* AND ACROSS A POWER-OFF: the same selection in a small file, written as a game starts and only
 * when it has changed, read when the kept block is empty (a console just switched on). The
 * steps and the name, as text: "group game clone name". */
#define PLACE_FILE "config/vmmenu.pos"
static char s_place_on_card[KEPT_NAME + 40];
static void place_read(void)
{
    kept_t *k = kept();
    uvm2_sd_file f = {0};
    char line[sizeof s_place_on_card] = {0};
    unsigned manuf, game, clone;
    int at = 0;
    if (k->magic == KEPT_MAGIC || !uvm2_sd_open(PLACE_FILE, &f)) return;
    uvm2_sd_next(&f, (unsigned char *)line, sizeof line - 1);
    uvm2_sd_close(&f);
    if (sscanf(line, "%u %u %u %n", &manuf, &game, &clone, &at) < 3 || at == 0) return;
    strncpy(s_place_on_card, line, sizeof s_place_on_card - 1);
    k->manuf = manuf; k->game = game; k->clone = clone;
    strncpy(k->name, line + at, KEPT_NAME - 1);
    k->name[KEPT_NAME - 1] = 0;
    k->magic = KEPT_MAGIC;
}
static void place_save(const kept_t *k)
{
    char line[sizeof s_place_on_card];
    const int n = snprintf(line, sizeof line, "%u %u %u %s", (unsigned)k->manuf, (unsigned)k->game, (unsigned)k->clone, k->name);
    if (n <= 0 || strcmp(line, s_place_on_card) == 0) return;
    if (uvm2_sd_write(PLACE_FILE, (const unsigned char *)line, (uint32_t)n)) strcpy(s_place_on_card, line);
}

static int s_starting;                    /* a program the menu starts by itself is not where the user was */
static void remember(void)
{
    kept_t *k = kept();
    if (!s_first_manuf || !sel_game || s_starting) return;
    k->manuf = steps(s_first_manuf, vectorgames, 0);
    k->game  = steps(vectorgames->firstgame, sel_game, 1);
    k->clone = steps(sel_game, sel_clone, 2);
    strncpy(k->name, sel_game->name, KEPT_NAME - 1);
    k->name[KEPT_NAME - 1] = 0;
    k->magic = KEPT_MAGIC;
    place_save(k);
}

/* THE WAY BACK, AS KEYS. The menu's position is more than three pointers (main's own counters
 * decide what the list shows), so it is not set: the keys that lead there are replayed, one per
 * frame, through the menu's own handling — right to the group, down into it, down to the game,
 * right to the clone. Only if the same steps, walked here, still land on the same game. */
static int  s_replay[2048];
static int  s_replay_n, s_replay_at;

static void plan_return(void)
{
    const kept_t *k = kept();
    const m_node *m = s_first_manuf;
    const g_node *g;
    if (k->magic != KEPT_MAGIC || !m) return;
    for (uint32_t i = 0; i < k->manuf && m; i++) m = m->nmanuf;
    if (!m || !m->firstgame) return;
    g = m->firstgame;
    for (uint32_t i = 0; i < k->game && g; i++) g = g->next;
    if (!g || strcmp(g->name, k->name) != 0) return;
    if (1u + k->manuf + k->game + k->clone > sizeof s_replay / sizeof s_replay[0]) return;
    for (uint32_t i = 0; i < k->manuf; i++) s_replay[s_replay_n++] = keyz[k_nman];
    s_replay[s_replay_n++] = keyz[k_ngame];                  /* into the group, on its first game */
    for (uint32_t i = 0; i < k->game; i++)  s_replay[s_replay_n++] = keyz[k_ngame];
    for (uint32_t i = 0; i < k->clone; i++) s_replay[s_replay_n++] = keyz[k_nclone];
}

/* ── A CONSOLE WITH NO CALIBRATION: the calibration screen before the menu, once per power-on —
 * its program comes back here after saving, and if the save did not work (no card, a card
 * that will not take the file) it must not be started again and again. ── */
#define CALIBRATION_IMAGE "calibra.img"
static void first_start(void)
{
    kept_t *k = kept();
    if (uvm2_have_calibration || k->calibration_offered) return;
    k->calibration_offered = 1;
    s_starting = 1;
    RunGame((char *)CALIBRATION_IMAGE, (char *)"");
    s_starting = 0;
}

/* ── WHAT A GAME LEFT RUNNING ──
 * The reset button brings the board back here without restarting the Pi: whatever a game
 * switched on is still on. CSS's PC sampler (source-pitrex pitrex/image/pitrex_start.c) is a
 * timer FIQ through a vector table in CSS's own memory, which the next program writes over:
 * left on, it went on firing into the menu (2026-12-09, seen in the log) and would take the
 * board down at the first program that used that memory. So the menu puts the board back
 * as it starts: FIQ masked, core 0's virtual timer off and not routed to FIQ, the vectors at
 * the loader's table (0, where every image's start puts its own), and the monitor no longer
 * watching a program that is gone. ── */
static void quiet_leftovers(void)
{
    __asm__ volatile("cpsid f" ::: "memory");
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7     /* (the first Zero has no generic timer, no local interrupt block, no VBAR) */
    __asm__ volatile("mcr p15, 0, %0, c14, c3, 1" :: "r"(0u) : "memory");     /* CNTV_CTL: off */
    *(volatile uint32_t *)0x40000040u &= ~0x80u;                              /* core 0: nCNTVIRQ not FIQ */
    __asm__ volatile("mcr p15, 0, %0, c12, c0, 0\n\tisb" :: "r"(0u) : "memory"); /* VBAR */
#endif
    NETMON->watch_magic = 0;                    /* a game's samples, if it left any, are not the menu's */
}

void startZVG(void)
{
    quiet_leftovers();
    v_setAnalog(1);
    fit_field();
    s_first_manuf = vectorgames;
    place_read();
    first_start();
    /* the network: as the configuration says when the console starts, and after that as the
     * user last left it in Settings (each return from a game starts the menu again) */
    const int died = kept()->net_started;
    kept()->net_started = 1;
    if (netmon_start() && !died) {
        struct netmon_bt_config c;
        netmon_bt_config_read(&c);
        const int wifi = kept()->wifi ? kept()->wifi == 1 : netmon_autoconnect();
        const int bt = kept()->bt ? kept()->bt == 1 : c.autostart;
        netmon_bt(bt, !wifi || NETMON->state != NETMON_IDLE);       /* (with the WiFi side's start, if that is coming) */
        if (wifi) netmon_go();
    }
    plan_return();
    vmm_music_start();
}

void setLEDs(int leds) { (void)leds; }             /* a keyboard's: none */
int  initmouse(void) { return 0; }                 /* no spinner, no trackball */
void processmouse(void) { }
void mousepos(int *mx, int *my) { *mx = 0; *my = 0; }
void playsound(int which) { (void)which; }         /* the menu's samples: not on this board yet */
void InitialiseSDL(int start) { (void)start; }
void CloseSDL(int done) { (void)done; }
void FrameSendSDL(void) { }
void SDLvector(float x1, float y1, float x2, float y2, int clr, int bright)
{
    (void)x1; (void)y1; (void)x2; (void)y2; (void)clr; (void)bright;
}

/* One tube, one colour: the brightness is what is left of setcolour. */
void setcolour(int clr, int bright)
{
    (void)clr;
    if (bright < 0) bright = 0;
    if (bright > BRIGHT_STEPS) bright = BRIGHT_STEPS;
    s_bright = (uint8_t)(bright * SDK_BRIGHT_MAX / BRIGHT_STEPS);
}

/* A line between two points of the menu's layout, moved by (x_trans, y_trans). On the hosts
 * with a monitor this is where the "rotation" setting turns the line; here the layout is
 * already the tube's way up (see the top of this file). */
void drawvector(point p1, point p2, float x_trans, float y_trans)
{
    fit_field();
    if (!s_bright) return;
    v_directDraw32((int32_t)(p1.x + x_trans), (int32_t)(p1.y + y_trans),
                   (int32_t)(p2.x + x_trans), (int32_t)(p2.y + y_trans), s_bright);
}

/* A path of beziers in the menu's layout (vmm_logo.h): onto the tube the way v_directDraw32
 * puts a line there -- the field fitted to the screen, then the game's units to the SDK's --
 * with the positions mapped in 64ths of a unit, so that a curve's points are not whole ones. */
#define CURVE_POINTS 769                  /* as many as the SDK's builder takes */
#define CURVE_FINE   64.0f
#define GAME_UNITS   127.0f               /* the game's units in one of the SDK's (VPY_SCALE) */
void vmm_draw_curve(const point *c, int n, float x_trans, float y_trans)
{
    static float x[CURVE_POINTS], y[CURVE_POINTS];
    fit_field();
    if (!s_bright || n < 4) return;
    if (n > CURVE_POINTS) n = CURVE_POINTS;
    for (int i = 0; i < n; i++) {
        int32_t px = (int32_t)((c[i].x + x_trans) * CURVE_FINE), py = (int32_t)((c[i].y + y_trans) * CURVE_FINE);
        uvm2_view_map(&px, &py);          /* (the field is centred: X_MIN = -X_MAX, Y_MIN = -Y_MAX) */
        x[i] = (float)px / (CURVE_FINE * GAME_UNITS);
        y[i] = (float)py / (CURVE_FINE * GAME_UNITS);
    }
    uvm2_draw_intensity(s_bright);
    uvm2_draw_bezier(x, y, n);
}

/* A launch asked over the network (netmon_client.c, NETMON_REQ_LAUNCH; wifipush.py --launch):
 * the card path as given, started the way a selection starts it. Back here only if it could
 * not be read: 0, and the menu goes on. */
int sendframe(void);
int netmon_launch(const char *path)
{
    vmm_music_stop();
    sendframe();
    uvm2_pitrex_launch(path, 0, 0, 1);
    vmm_music_start();
    return 0;
}

/* The frame is done: out it goes, and the controller is read for the next getkey. */
void vmm_text_picture(void);                 /* vmm_text.c */
int sendframe(void)
{
    wifi_mark();
    v_WaitRecal();
    vmm_text_picture();
    vmm_music_frame();
    netmon_poll();
    v_readButtons();
    v_readJoystick1Analog();
    return 0;
}

/* ── THE CONTROLLER AS THE MENU'S KEYS. The stick steps through the lists — a new key each
 * time it leaves the centre or changes side, not while it is held — and the four buttons are
 * four of the menu's actions, one key per press. This is the PiTrex project's own mapping
 * (VMM-SDL.c, its PITREX branch), with the key of each action taken from the settings instead
 * of written out. ── */
#define STICK_CENTRE 0x60         /* the stick counts as moved past this, of 127 */
#define BUTTON_1 0x01
#define BUTTON_2 0x02
#define BUTTON_3 0x04
#define BUTTON_4 0x08
#define BUTTONS  (BUTTON_1 | BUTTON_2 | BUTTON_3 | BUTTON_4)

static int side(int v) { return v > STICK_CENTRE ? 1 : v < -STICK_CENTRE ? -1 : 0; }

int getkey(void)
{
    if (s_replay_at < s_replay_n) return s_replay[s_replay_at++];
    /* `pressed` starts at 1: a game is left by holding the four buttons, and the menu is back
     * on the screen while they are still down. Until they have all been let go once, they are
     * the end of that gesture and not a key (button 1 would start a game, button 4 leave). */
    static int prev_x, prev_y, pressed = 1;
    const int x = side(currentJoy1X), y = side(currentJoy1Y);
    const int buttons = currentButtonState & BUTTONS;

    if (x != prev_x) {
        prev_x = x;
        if (x < 0) return keyz[k_pclone];
        if (x > 0) return keyz[k_nclone];
    } else if (y != prev_y) {
        prev_y = y;
        if (y > 0) return keyz[k_pgame];          /* up the list */
        if (y < 0) return keyz[k_ngame];
    } else if (pressed && !buttons) {
        pressed = 0;
    } else if (buttons && !pressed) {
        pressed = 1;
        if (buttons & BUTTON_1) return keyz[k_start];
        if (buttons & BUTTON_2) return keyz[k_options];
        if (buttons & BUTTON_3) return keyz[k_menu];
        if (buttons & BUTTON_4) return keyz[k_quit];
    }
    return 0;
}

/* ── THE MENU IS WHAT IS ON THE CARD. Before VMMenu reads its list (createlist, wrapped by the
 * link: the Makefile), every package at the card's top is installed (uvm2_uvp.c) and the
 * list is written again: the card's own list as it was staged (vmmenu.base, by make_card.sh),
 * then every installed package in the group its manifest names, then Settings — last, as the
 * user wants it — with an "Uninstall" line per package. ── */
#define LIST_FILE        "vmmenu.ini"
#define BASE_FILE        "vmmenu.base"
#define SETTINGS_GROUP   "Settings"
#define UNINSTALL_PREFIX "uninstall:"
#define WIFI_PREFIX      "wifi:"
#define BT_PREFIX        "bt:"
#define SOUND_PREFIX     "sound:"
/* A picture of the progress once a frame has gone by. Each picture waits for the frame's slot,
 * which is due by then, so it costs only its drawing. Every 250 ms the tube was dark between
 * pictures and the screen flickered (2026-11-29); every 40 ms, with a picture at every piece,
 * the wait for the slot was a third of the time spent installing. The pieces are sized to take
 * less than a frame (uvm2_uvp.c, UVM2_UVP_CHUNK). */
#define PROGRESS_US      20000u
#define BAR_HALF         90               /* the bar's half width, device units */
#define BAR_Y            (-20)
#define TEXT_SCALE       3

extern uint32_t uvm2_now_us(void);

static void progress_frame(const char *line1, const char *line2, uint32_t done, uint32_t total)
{
    uvm2_draw_intensity(SDK_BRIGHT_MAX);
    uvm2_print_text(-BAR_HALF, 50, line1, TEXT_SCALE, SDK_BRIGHT_MAX);
    if (line2) uvm2_print_text(-BAR_HALF, 25, line2, TEXT_SCALE, SDK_BRIGHT_MAX);
    if (total) {
        const int w = (int)((uint64_t)done * (2 * BAR_HALF) / total);
        uvm2_draw_move_abs(-BAR_HALF, BAR_Y);
        uvm2_draw_delta(2 * BAR_HALF, 0); uvm2_draw_delta(0, -10);
        uvm2_draw_delta(-2 * BAR_HALF, 0); uvm2_draw_delta(0, 10);
        if (w > 0) {                         /* the part done, filled with a few lines */
            for (int y = 2; y <= 8; y += 3) { uvm2_draw_move_abs(-BAR_HALF, BAR_Y - y); uvm2_draw_delta(w, 0); }
        }
    }
    v_WaitRecal();
    vmm_music_frame();
}

static void progress(const char *title, uint32_t done, uint32_t total)
{
    static uint32_t last;
    const uint32_t now = uvm2_now_us();
    if (done < total && (uint32_t)(now - last) < PROGRESS_US) return;
    last = now;
    progress_frame("INSTALLING", title, done, total);
}

static void message(const char *line1, const char *line2, int frames)
{
    for (int i = 0; i < frames; i++) progress_frame(line1, line2, 0, 0);
}

/* THE LIST, IN ORDER: every game's line — the card's own (vmmenu.base) and the installed
 * packages' — gathered, then sorted by group and title, ignoring case, so the groups come in
 * alphabetical order and so does each group's list (VMMenu keeps the order it reads them in);
 * Settings last, as it was. Each line is "group|title|key|image[,param]". */
typedef struct { char **line; int n, room, serial; } list_t;
static void add_line(list_t *l, const char *text, size_t len)
{
    if (l->n == l->room) {
        const int room = l->room ? l->room * 2 : 128;
        char **more = realloc(l->line, (size_t)room * sizeof *more);
        if (!more) return;
        l->line = more;
        l->room = room;
    }
    char *copy = malloc(len + 1u);
    if (!copy) return;
    memcpy(copy, text, len);
    copy[len] = 0;
    l->line[l->n++] = copy;
}
static int fold(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
/* group, then title: the line up to its second '|', compared without case */
static int by_group_title(const void *a, const void *b)
{
    const char *x = *(const char *const *)a, *y = *(const char *const *)b;
    int bars = 0;
    for (; *x && *y && bars < 2; x++, y++) {
        const int d = fold((unsigned char)*x) - fold((unsigned char)*y);
        if (*x == '|' && *y == '|') { bars++; continue; }
        if (*x == '|') return -1;                     /* the shorter name first */
        if (*y == '|') return 1;
        if (d) return d;
    }
    return 0;
}
static void put(FIL *f, const char *s) { UINT w; f_write(f, s, (UINT)strlen(s), &w); }

/* THE GROUP'S OLD NAME. Our games' group was "UVMC2" and is "Vectrex Studio SDK" now
 * (make_vmmenu_ini.py, OURS); a package installed before the change says the old name in its
 * record, and is shown under the new one rather than reinstalled. */
#define GROUP_WAS  "UVMC2"
#define GROUP_IS   "Vectrex Studio SDK"

static void installed_line(void *user, const char *menu, const char *title, const char *id,
                           const char *image, const char *param)
{
    list_t *l = user;
    if (strcmp(menu, GROUP_WAS) == 0) menu = GROUP_IS;
    char line[256];
    const int n = snprintf(line, sizeof line, "%s|%s|%s_%d|%s%s%s\n", menu, title, id, l->serial++,
                           image, param[0] ? "," : "", param);
    if (n > 0) add_line(l, line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1u);
}

static char *read_all(const char *path, UINT *n)
{
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return 0;
    const UINT size = (UINT)f_size(&f);
    char *buf = malloc(size + 1u);
    if (buf && f_read(&f, buf, size, n) == FR_OK) buf[*n] = 0; else { free(buf); buf = 0; }
    f_close(&f);
    return buf;
}

/* THE INSTALLED PACKAGES, once each (a package may have several menu lines): for the
 * "Uninstall game" screen, and to know whether there is anything to offer there. */
typedef struct { char id[48], title[48]; } installed_t;
static installed_t *s_installed;         /* grows as the records are read, up to UVM2_UVP_MAX */
static int s_installed_n, s_installed_room;

static void collect_installed(void *user, const char *menu, const char *title, const char *id,
                              const char *image, const char *param)
{
    (void)user; (void)menu; (void)image; (void)param;
    for (int i = 0; i < s_installed_n; i++) if (strcmp(s_installed[i].id, id) == 0) return;
    if (s_installed_n == s_installed_room) {
        const int room = s_installed_room ? s_installed_room * 2 : 64;
        if (s_installed_n >= UVM2_UVP_MAX) return;
        installed_t *more = realloc(s_installed, (size_t)room * sizeof *more);
        if (!more) return;
        s_installed = more;
        s_installed_room = room;
    }
    snprintf(s_installed[s_installed_n].id, sizeof s_installed[0].id, "%s", id);
    snprintf(s_installed[s_installed_n].title, sizeof s_installed[0].title, "%s", title);
    s_installed_n++;
}

static int by_title(const void *a, const void *b)
{
    const char *x = ((const installed_t *)a)->title, *y = ((const installed_t *)b)->title;
    for (; *x && fold((unsigned char)*x) == fold((unsigned char)*y); x++, y++) { }
    return fold((unsigned char)*x) - fold((unsigned char)*y);
}

static void read_installed(void)
{
    s_installed_n = 0;
    uvm2_uvp_list(collect_installed, 0);
    qsort(s_installed, (size_t)s_installed_n, sizeof *s_installed, by_title);   /* alphabetical */
}

/* NOT IN THE FIRST ZERO'S LIST: programs the card has for the Zero 2 that the first Zero is too
 * small for. Which ones is the card's maker to say: vmm_not_here.h, if there is one in src/,
 * defines VMM_NOT_HERE as their images, "|name.img", separated by commas. */
#if __has_include("vmm_not_here.h")
#include "vmm_not_here.h"
#endif
static int for_this_board(const char *line, size_t len)
{
#if RASPPI == 1 && defined(VMM_NOT_HERE)
    static const char *const not_here[] = { VMM_NOT_HERE };
    for (size_t i = 0; i < sizeof not_here / sizeof not_here[0]; i++)
        if (memmem(line, len, not_here[i], strlen(not_here[i]))) return 0;
#else
    (void)line; (void)len;
#endif
    return 1;
}

static void write_list(void)
{
    FIL f;
    UINT n = 0;
    FILINFO info;
    /* a card from before: its list is the base */
    if (f_stat(BASE_FILE, &info) != FR_OK) f_rename(LIST_FILE, BASE_FILE);
    char *base = read_all(BASE_FILE, &n);
    if (!base || f_open(&f, LIST_FILE, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) { free(base); return; }
    list_t games = { 0, 0, 0, 0 };
    uvm2_uvp_list(installed_line, &games);
    for (int pass = 0; pass < 2; pass++) {
        for (char *line = base; line && *line; ) {
            char *end = strchr(line, '\n');
            const size_t len = end ? (size_t)(end - line + 1) : strlen(line);
            const int settings = strncmp(line, SETTINGS_GROUP "|", sizeof SETTINGS_GROUP) == 0;
            const int comment = line[0] == '#';
            if (pass == 0 && !settings && !comment && len > 1 && for_this_board(line, len)) add_line(&games, line, len);
            if (pass == 1 && (settings || comment)) { UINT w; f_write(&f, line, (UINT)len, &w); if (!end) put(&f, "\n"); }
            line += len;
        }
        if (pass == 0) {
            qsort(games.line, (size_t)games.n, sizeof *games.line, by_group_title);
            for (int i = 0; i < games.n; i++) {
                put(&f, games.line[i]);
                if (!strchr(games.line[i], '\n')) put(&f, "\n");
                free(games.line[i]);
            }
            free(games.line);
        }
    }
    put(&f, SETTINGS_GROUP "|WiFi|wifi|" WIFI_PREFIX "\n");
    put(&f, SETTINGS_GROUP "|Bluetooth|bluetooth|" BT_PREFIX "\n");
    put(&f, SETTINGS_GROUP "|Sound|sound|" SOUND_PREFIX "\n");
    /* one line for all of them, which opens the list (uninstall_screen) */
    read_installed();
    if (s_installed_n) put(&f, SETTINGS_GROUP "|Uninstall game|uninstall|" UNINSTALL_PREFIX "\n");
    f_close(&f);
    free(base);
}

/* AN UPDATE WAITING FOR THE POWER (Settings > Update, update/src/update.c): it writes the
 * version it put on the card into UPDATE_MARK. This menu is resident, so coming back from the
 * update is still the OLD one: it says so and goes no further, until the console is switched off
 * and on. The new one, started from the card, finds its own version there and removes the mark. */
#define UPDATE_MARK "/update.pending"
static void screen(const char *head, const char *const *lines, int n, int cursor, const char *foot);
static void update_pending(void)
{
    char v[64];
    const uint32_t n = uvm2_sd_read(UPDATE_MARK, (unsigned char *)v, sizeof v - 1);
    if (!n) return;
    v[n] = 0;
    for (char *e = v + strlen(v); e > v && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); ) *--e = 0;
    if (strcmp(v, VMM_VERSION) == 0 || !v[0]) { uvm2_sd_remove(UPDATE_MARK); return; }
    char now[96];
    snprintf(now, sizeof now, "%s IS ON THE CARD", v);
    for (char *c = now; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
    const char *lines[3] = { now, "SWITCH THE CONSOLE", "OFF AND ON" };
    for (;;) screen("UPDATE INSTALLED", lines, 3, -1, "");
}

m_node *__real_createlist(void);
m_node *__wrap_createlist(void)
{
    char failed[64];
    update_pending();
    uvm2_redraw_keep(1);          /* the screen stays lit through the card's waits, on one core */
    uvm2_uvp_install_pending(progress, failed, sizeof failed);
    uvm2_redraw_keep(0);
    if (failed[0]) message("COULD NOT INSTALL", failed, 150);
    uvm2_redraw_keep(1);
    write_list();
    uvm2_redraw_keep(0);
    return __real_createlist();
}

/* ── "UNINSTALL GAME": the installed packages as a list. The stick moves, button 4 asks, button
 * 4 again removes, button 1 goes back. EVERYTHING ON THE SCREEN IS DRAWN IN EVERY FRAME — the
 * first version drew the question and the answer on alternate frames, and the tube showed both
 * at half brightness, flickering, one over the other (2026-11-24). ── */
#define LIST_TOP      80
#define LIST_STEP     22
#define LIST_SHOWN    6
#define LIST_LEFT     (-100)
#define STICK_STEP    0x40

/* how far left of LIST_LEFT a screen is drawn: the WiFi one has lines too long for it */
static int s_screen_shift;
static void screen(const char *head, const char *const *lines, int n, int cursor, const char *foot)
{
    const int left = LIST_LEFT - s_screen_shift;
    uvm2_draw_intensity(SDK_BRIGHT_MAX);
    uvm2_print_text(left, LIST_TOP + LIST_STEP, head, TEXT_SCALE, SDK_BRIGHT_MAX);
    const int first = cursor < LIST_SHOWN ? 0 : cursor - LIST_SHOWN + 1;
    for (int i = first; i < n && i < first + LIST_SHOWN; i++) {
        const int y = LIST_TOP - (i - first + 1) * LIST_STEP;
        if (i == cursor) uvm2_print_text(left - 20, y, ">", TEXT_SCALE, SDK_BRIGHT_MAX);
        uvm2_print_text(left, y, lines[i], TEXT_SCALE, i == cursor ? SDK_BRIGHT_MAX : SDK_BRIGHT_MAX * 3 / 4);
    }
    /* a long foot starts further left: "4 DISCONNECT 3 AUTO 1 BACK" ran off the right edge */
    const int foot_x = strlen(foot) > 20 && !s_screen_shift ? left - 25 : left;
    uvm2_print_text(foot_x, LIST_TOP - (LIST_SHOWN + 2) * LIST_STEP, foot, TEXT_SCALE, SDK_BRIGHT_MAX * 3 / 4);
    v_WaitRecal();
    vmm_music_frame();
    netmon_poll();
    v_readButtons();
    v_readJoystick1Analog();
}

/* a press: a button down that was up on the frame before */
static uint8_t pressed(void)
{
    static uint8_t before = BUTTONS;          /* as if held: the press that opened this is not one */
    const uint8_t now = (uint8_t)(currentButtonState & BUTTONS);
    const uint8_t down = (uint8_t)(now & ~before);
    before = now;
    return down;
}

static void uninstall_screen(void)
{
    const char **lines = 0;
    int cursor = 0, held = 0, asking = 0, lines_room = 0;
    read_installed();
    for (;;) {
        if (s_installed_n == 0) break;
        if (s_installed_n > lines_room) {
            const char **more = realloc(lines, (size_t)s_installed_n * sizeof *more);
            if (!more) break;
            lines = more;
            lines_room = s_installed_n;
        }
        for (int i = 0; i < s_installed_n; i++) lines[i] = s_installed[i].title;
        if (cursor >= s_installed_n) cursor = s_installed_n - 1;
        if (asking) {
            const char *q[1] = { s_installed[cursor].title };
            screen("REMOVE THIS GAME?", q, 1, 0, "4 YES   1 NO");
        } else {
            screen("UNINSTALL GAME", lines, s_installed_n, cursor, "4 REMOVE   1 BACK");
        }
        const int y = currentJoy1Y > STICK_STEP ? -1 : currentJoy1Y < -STICK_STEP ? 1 : 0;
        if (!asking && y && !held) cursor = (cursor + y + s_installed_n) % s_installed_n;
        held = y != 0;
        const uint8_t b = pressed();
        if (asking) {
            if (b & BUTTON_4) {
                uvm2_redraw_keep(1);
                uvm2_uvp_uninstall(s_installed[cursor].id);
                read_installed();
                uvm2_redraw_keep(0);
                asking = 0;
            } else if (b) asking = 0;
        } else {
            if (b & BUTTON_4) asking = 1;
            else if (b & BUTTON_1) break;
        }
    }
    free(lines);
    restart_menu();                       /* the menu again, with its list written again */
}

/* ── "WIFI": what the network is doing; button 4 joins or leaves it now, button 3 changes
 * whether the menu joins it by itself when the console starts (config/wifi.cfg, autoconnect).
 * What was last done by hand holds for the rest of the power-on (kept()->wifi): each return
 * from a game starts the menu again. ── */
static void wifi_screen(void)
{
    int autoconnect = netmon_autoconnect();
    s_screen_shift = 25;
    for (;;) {
        const struct netmon_table *t = NETMON;
        const int there = t->magic == NETMON_MAGIC;
        const uint32_t state = there ? t->state : NETMON_IDLE;
        char stage[sizeof t->stage], error[sizeof t->error];
        memcpy(stage, t->stage, sizeof stage); stage[sizeof stage - 1] = 0;
        memcpy(error, t->error, sizeof error); error[sizeof error - 1] = 0;
        const char *first = !there ? "NO MONITOR" : state == NETMON_FAILED ? error : state == NETMON_UP ? stage
                          : state == NETMON_STARTING ? "CONNECTING" : "OFF";
        /* the driver's pulse (netsvc.c): frames each way, seconds since the last of each,
         * the chip's send window and the receive process's place, SDIO errors. A state that
         * says "up" while nothing moves showed itself only here (2026-12-09). */
        char pulse1[40] = " ", pulse2[40] = " ", pulse3[40] = " ";
        if (there && state != NETMON_IDLE && t->spare[0] == NETMON_PULSE_MAGIC) {
            const uint32_t *p = t->spare;
            snprintf(pulse1, sizeof pulse1, "T%lu %luS R%lu %luS", (unsigned long)p[1], (unsigned long)(p[3] & 0xFFFFu),
                     (unsigned long)p[2], (unsigned long)(p[3] >> 16));
            snprintf(pulse2, sizeof pulse2, "W%02lX/%02lX F%02lX P%lu Q%lu E%lu", (unsigned long)(p[5] & 0xFFu), (unsigned long)(p[5] >> 8 & 0xFFu),
                     (unsigned long)(p[5] >> 16 & 0xFFu), (unsigned long)(p[5] >> 24), (unsigned long)p[7], (unsigned long)(p[8] & 0xFFFFu));
            snprintf(pulse3, sizeof pulse3, "I%lX M%lX C%lu/%lu/%lu G%lu S%lu", (unsigned long)p[4], (unsigned long)p[6],
                     (unsigned long)(p[9] & 0xFFFFu), (unsigned long)(p[9] >> 16), (unsigned long)(p[10] >> 24),
                     (unsigned long)(p[10] >> 16 & 0xFFu), (unsigned long)(p[8] >> 16));
        }
        const char *lines[6] = { first, state == NETMON_STARTING ? stage : netmon_client_error[0] ? netmon_client_error : " ",
                                 autoconnect ? "AUTO CONNECT ON" : "AUTO CONNECT OFF", pulse1, pulse2, pulse3 };
        const int on = state != NETMON_IDLE;
        screen("WIFI", lines, 6, -1, on ? "4 DISCONNECT 3 AUTO 1 BACK" : "4 CONNECT 3 AUTO 1 BACK");
        const uint8_t b = pressed();
        if (b & BUTTON_1) { s_screen_shift = 0; return; }
        if (b & BUTTON_3) {
            if (netmon_set_autoconnect(!autoconnect)) autoconnect = !autoconnect;
        } else if (b & BUTTON_4) {
            if (on) { netmon_stop(); kept()->wifi = 2; }
            else if (netmon_start() && netmon_go()) kept()->wifi = 1;
        }
    }
}

/* ── "BLUETOOTH": the radio's other half, on or off (button 4 on the first line), whether
 * it comes on by itself when the console starts (config/bt.cfg, autostart), and the device
 * picked for each of its two uses: CONTROLLERS and AUDIO. Each opens the list of what the
 * monitor's scan has found that says it is one (button 3: everything found, for a device
 * that says nothing of itself); button 4 picks the one under the cursor, button 2 none.
 * The picks are kept in config/bt.cfg and handed to the monitor. ── */
#define BT_LINE 30
/* the menu's letters: capitals, digits and a few signs */
static void bt_text(char *out, const char *in, int max)
{
    int i = 0;
    for (; in[i] && i < max - 1; i++) {
        char c = in[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        out[i] = c < 32 || c > 90 ? '?' : c;
    }
    out[i] = 0;
}
static void bt_device_label(char *out, const uint8_t *addr, const char *name, int le, int picked)
{
    char text[BT_LINE];
    if (name[0]) bt_text(text, name, 20);
    else snprintf(text, sizeof text, "%02X%02X%02X%02X%02X%02X", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
    snprintf(out, BT_LINE, "%s%s%s", picked ? "* " : "", text, le ? " LE" : "");
}

static void bt_devices_screen(int role, struct netmon_bt_config *cfg)
{
    static char text[NETMON_BT_DEVICES][BT_LINE];
    static const char *lines[NETMON_BT_DEVICES];
    static uint8_t which[NETMON_BT_DEVICES];
    struct netmon_bt_choice *pick = role == NETMON_BT_CONTROLLER ? &cfg->controller : &cfg->audio;
    int cursor = 0, held = 0, all = 0;
    if (NETMON->magic == NETMON_MAGIC) NETMON->bt_scan = 1;       /* the search runs while this list is up */
    for (;;) {
        const struct netmon_table *t = NETMON;
        const int on = t->magic == NETMON_MAGIC && t->bt_state == NETMON_BT_ON;
        int n = 0;
        const uint32_t found = on ? t->bt_devices : 0;
        for (uint32_t i = 0; i < found && i < NETMON_BT_DEVICES; i++) {
            const struct netmon_bt_device *d = &t->bt_device[i];
            const int picked = pick->set && pick->le == d->le && !memcmp(pick->addr, d->addr, 6);
            if (!all && d->looks != role && !picked) continue;
            bt_device_label(text[n], d->addr, d->name, d->le, picked);
            lines[n] = text[n];
            which[n++] = (uint8_t)i;
        }
        const char *head = role == NETMON_BT_CONTROLLER ? (bt_pad_in() ? "CONTROLLERS - ONE IS IN" : all ? "CONTROLLERS - ALL FOUND" : "CONTROLLERS")
                                                        : (all ? "AUDIO - ALL FOUND" : "AUDIO");
        if (n == 0) {
            const char *none[1] = { !on ? "BLUETOOTH IS OFF" : "SEARCHING" };
            screen(head, none, 1, -1, "3 ALL   1 BACK");
        } else {
            if (cursor >= n) cursor = n - 1;
            screen(head, lines, n, cursor, "4 USE 2 NONE 3 ALL 1 BACK");
        }
        const int y = currentJoy1Y > STICK_STEP ? -1 : currentJoy1Y < -STICK_STEP ? 1 : 0;
        if (n && y && !held) cursor = (cursor + y + n) % n;
        held = y != 0;
        const uint8_t b = pressed();
        if (b & BUTTON_1) { NETMON->bt_scan = 0; return; }
        if (b & BUTTON_3) { all = !all; cursor = 0; }
        else if (b & BUTTON_2) { memset(pick, 0, sizeof *pick); netmon_bt_config_write(cfg); }
        else if ((b & BUTTON_4) && n) {
            const struct netmon_bt_device *d = &t->bt_device[which[cursor]];
            memset(pick, 0, sizeof *pick);
            memcpy(pick->addr, d->addr, 6);
            pick->le = d->le;
            memcpy(pick->name, d->name, sizeof pick->name);       /* (a new pick: no key of an earlier pairing) */
            pick->name[sizeof pick->name - 1] = 0;
            pick->set = 1;
            netmon_bt_config_write(cfg);
            NETMON->bt_connect_n++;                     /* and call it now, even if it is the one already picked */
        }
    }
}

static void bt_screen(void)
{
    struct netmon_bt_config cfg;
    char l[4][BT_LINE + 16], name[BT_LINE];
    int cursor = 0, held = 0;
    netmon_bt_config_read(&cfg);
    for (;;) {
        const struct netmon_table *t = NETMON;
        const int there = t->magic == NETMON_MAGIC;
        const uint32_t state = there ? t->bt_state : NETMON_BT_OFF;
        const int wanted = there && (t->order & NETMON_ORDER_BT);
        char status[sizeof t->bt_status];
        memcpy(status, t->bt_status, sizeof status); status[sizeof status - 1] = 0;
        if (!there) snprintf(l[0], sizeof l[0], "NO MONITOR");
        else if (state == NETMON_BT_ON) { bt_text(name, status, 24); snprintf(l[0], sizeof l[0], "ON %s", name); }
        else if (state == NETMON_BT_FAILED) snprintf(l[0], sizeof l[0], "%.28s", status);
        else if (wanted) snprintf(l[0], sizeof l[0], "STARTING %.18s", status);
        else snprintf(l[0], sizeof l[0], "OFF");
        if (cfg.controller.set) bt_device_label(name, cfg.controller.addr, cfg.controller.name, 0, 0); else strcpy(name, "NONE");
        /* (the status line above is the audio device's; the controller says for itself whether it is in: the SDK's port) */
        snprintf(l[1], sizeof l[1], bt_pad_in() ? "CONTROLLER IN  %.14s" : "CONTROLLERS  %.16s", name);
        if (cfg.audio.set) bt_device_label(name, cfg.audio.addr, cfg.audio.name, 0, 0); else strcpy(name, "NONE");
        snprintf(l[2], sizeof l[2], "AUDIO  %.22s", name);
        snprintf(l[3], sizeof l[3], cfg.autostart ? "AUTO START ON" : "AUTO START OFF");
        const char *lines[4] = { l[0], l[1], l[2], l[3] };
        screen("BLUETOOTH", lines, 4, cursor, cursor == 0 ? (wanted ? "4 SWITCH OFF   1 BACK" : "4 SWITCH ON   1 BACK")
                                            : cursor == 3 ? "4 CHANGE   1 BACK" : "4 OPEN   1 BACK");
        const int y = currentJoy1Y > STICK_STEP ? -1 : currentJoy1Y < -STICK_STEP ? 1 : 0;
        if (y && !held) cursor = (cursor + y + 4) % 4;
        held = y != 0;
        const uint8_t b = pressed();
        if (b & BUTTON_1) return;
        if (!(b & BUTTON_4)) continue;
        if (cursor == 0) {
            if (wanted) { netmon_bt(0, 1); kept()->bt = 2; }
            else if (netmon_start() && netmon_bt(1, 1)) kept()->bt = 1;
        } else if (cursor == 3) {
            cfg.autostart = !cfg.autostart;
            netmon_bt_config_write(&cfg);
        } else
            bt_devices_screen(cursor == 1 ? NETMON_BT_CONTROLLER : NETMON_BT_AUDIO, &cfg);
    }
}

/* ── "SOUND": the menu's music — none, the chip's or the recording, of those the card has — and
 * the start-up voice. Button 4 on one takes it, and it is heard at once. ── */
static void sound_screen(void)
{
    static const char *const names[] = { "MUSIC OFF", "MUSIC: CHIP", "MUSIC: RECORDING" };
    int which[3], n = 0, cursor = 0, held = 0, failed = 0;
    for (int i = VMM_MUSIC_OFF; i <= VMM_MUSIC_RECORDING; i++)
        if (vmm_music_has(i)) { if (i == vmm_music_choice()) cursor = n; which[n++] = i; }
    for (;;) {
        char l[4][BT_LINE];
        const char *lines[4] = { l[0], l[1], l[2], l[3] };
        for (int i = 0; i < n; i++) snprintf(l[i], sizeof l[i], "%s%s", which[i] == vmm_music_choice() ? "* " : "", names[which[i]]);
        snprintf(l[n], sizeof l[n], vmm_voice() ? "START VOICE ON" : "START VOICE OFF");
        screen(failed ? "SOUND - NOT SAVED" : "SOUND", lines, n + 1, cursor, cursor == n ? "4 CHANGE   1 BACK" : "4 USE   1 BACK");
        const int y = currentJoy1Y > STICK_STEP ? -1 : currentJoy1Y < -STICK_STEP ? 1 : 0;
        if (y && !held) cursor = (cursor + y + n + 1) % (n + 1);
        held = y != 0;
        const uint8_t b = pressed();
        if (b & BUTTON_1) return;
        if (b & BUTTON_4) failed = !(cursor == n ? vmm_voice_set(!vmm_voice()) : vmm_music_choose(which[cursor]));
    }
}

/* ── THE CREDITS. One table, in pages of two lines, for both places they show: the screen
 * saver, small at the foot of the screen, one page each time it comes round (author, called
 * by vmmenu.c for the last five seconds of every thirty, its brightness rising and falling);
 * and every five minutes of screen saver, large, page after page (credits). VMMenu's own
 * author line (its name and e-mail, also under the intro) and its ten-line credits are
 * renamed away as it is compiled (gen_vmmenu.sh). ── */
extern void PrintString(char *text, int xpos, int ypos, int charangle, float xScale, float yScale, int lineangle);
static const char *const CREDITS[][2] = {
    { "PITREX PROJECT",               "Created by Kevin Koster" },
    { "Developers",                   "Malban, Graham Toal" },
    { "Menu based on VMMenu",         "by Chad Gray" },
    { "Vectrex Studio SDK",           "and modernization by Daniel Ferrer" },
};
#define CREDIT_PAGES   (int)(sizeof CREDITS / sizeof CREDITS[0])
/* the screen saver's, where VMMenu put its author line (vmmenu.c, author): the foot of the
 * screen, clear of "PRESS ANY CONTROL FOR MENU", which keeps above -(Y_MAX - 65) */
#define FOOT_FIRST_Y   (-(Y_MAX - 45))
#define FOOT_SECOND_Y  (-(Y_MAX - 20))
#define FOOT_SCALE     4
#define FOOT_BRIGHT    25                 /* vmmenu.c caps its author line here too */
#define FOOT_FRAMES    300                /* vmmenu.c calls author 300 frames in a row */
/* the large pages */
#define CREDIT_FRAMES  150                /* each page: three seconds */
#define CREDIT_TOP     60
#define CREDIT_STEP    90
#define CREDIT_SCALE   5
#define CREDIT_BRIGHT  18

void author(int bright)
{
    static unsigned calls;
    const int page = (int)((calls++ / FOOT_FRAMES) % CREDIT_PAGES);
    if (bright > FOOT_BRIGHT) bright = FOOT_BRIGHT;
    if (bright < 0) bright = 0;
    setcolour(vwhite, bright);
    PrintString((char *)CREDITS[page][0], 0, FOOT_FIRST_Y, 0, FOOT_SCALE, FOOT_SCALE, 0);
    if (CREDITS[page][1][0])
        PrintString((char *)CREDITS[page][1], 0, FOOT_SECOND_Y, 0, FOOT_SCALE, FOOT_SCALE, 0);
}

int credits(void)
{
    int key = 0;
    for (int page = 0; page < CREDIT_PAGES && !key; page++) {
        for (int t = 0; t < CREDIT_FRAMES && !key; t++) {
            setcolour(1, CREDIT_BRIGHT);
            for (int l = 0; l < 2; l++)
                if (CREDITS[page][l][0])
                    PrintString((char *)CREDITS[page][l], 0, CREDIT_TOP - l * CREDIT_STEP, 0,
                                CREDIT_SCALE, CREDIT_SCALE, 0);
            key = getkey();
            sendframe();
        }
    }
    return key;
}

/* THE QUIT KEY DOES NOTHING. VMMenu asks "Press quit again to exit" and, on a second press,
 * leaves for the operating system; on the PiTrex there is none, the menu is what runs. */
int reallyescape(void)
{
    return 0;
}

/* ── START A GAME: `gameargs` is the entry's last field, image[,parameter]. Does not come back
 * when it works; the game returns by restarting this image. If the image is not on the card
 * the menu simply goes on. ── */
#define PATH_MAX_HERE 128
void RunGame(char *gameargs, char *zvgargs)
{
    static char args[PATH_MAX_HERE];             /* the entry's field, cut at its commas */
    char path[PATH_MAX_HERE] = IMAGE_FOLDER;
    char *param1 = 0, *param2 = 0;
    (void)zvgargs;
    if (strncmp(gameargs, UNINSTALL_PREFIX, sizeof UNINSTALL_PREFIX - 1) == 0) {
        uninstall_screen();
        return;
    }
    if (strncmp(gameargs, WIFI_PREFIX, sizeof WIFI_PREFIX - 1) == 0) {
        wifi_screen();
        return;
    }
    if (strncmp(gameargs, BT_PREFIX, sizeof BT_PREFIX - 1) == 0) {
        bt_screen();
        return;
    }
    if (strncmp(gameargs, SOUND_PREFIX, sizeof SOUND_PREFIX - 1) == 0) {
        sound_screen();
        return;
    }
    remember();
    strncpy(args, gameargs, sizeof args - 1);
    args[sizeof args - 1] = 0;
    param1 = strchr(args, ',');
    if (param1) { *param1++ = 0; param2 = strchr(param1, ','); }
    if (param2) *param2++ = 0;
    strncat(path, args, sizeof path - sizeof IMAGE_FOLDER);
    /* the program finds the PSG silent: the silence goes out with one more frame */
    vmm_music_stop();
    sendframe();
    uvm2_pitrex_launch(path, param1, param2, 1);
    vmm_music_start();                           /* it was not on the card: the menu goes on */
}

/* Leaving the menu: there is nowhere to leave it for. It starts again. */
void ShutdownAll(void)
{
    restart_menu();
}
