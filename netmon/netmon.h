/* netmon.h — the network as a resident program of its own, on core 2.
 *
 * The menu reads piZero2/netmon.bin to NETMON_BASE once per power-on and starts core 2 in
 * it. From then on the WiFi chip, its driver and the small IP stack belong to that core
 * and to that memory, which no program is loaded over: whatever runs on core 0 (the menu,
 * a game) talks to it through the table below, at a fixed address, and nothing else.
 *
 *   core 0 -> monitor   the configuration and the chip's firmware (once), log lines (a
 *                       ring with one writer), orders (go, stop), answers to its requests
 *   monitor -> core 0   its state (stage, address, error), requests it cannot serve from
 *                       its core: write this received file to the card, start this image
 *
 * One writer per field. The cores' caches are coherent (the SMP bit, set by the start-up
 * of each), so a plain volatile word is enough.
 */
#ifndef NETMON_H
#define NETMON_H
#include <stdint.h>

#define NETMON_BASE     0x06000000u     /* the table; the image is loaded here */
#define NETMON_ENTRY    0x06010000u     /* core 2 is started here */
/* Where core 2 waits while core 0 reads a NEW image over the old one (start.S, park): a
 * few instructions outside the image, in the table's 64 KB, and the word they watch. */
#define NETMON_PARK     0x0600F000u
#define NETMON_PARK_GO  0x0600FFF8u
#define NETMON_LIMIT    0x07F00000u     /* its memory ends here (its stack, downwards; the connection's rings, netmon_sock.h, under it) */
#define NETMON_RX_BASE  0x08000000u     /* a received image or file */
#define NETMON_RX_MAX   0x04000000u     /* 64 MB */
#define NETMON_MAGIC    0x4E4D4F34u     /* "NMO4": the table's layout is part of it */
#define NETMON_LOG_RING 32768u          /* a power of two */
#define NETMON_FILES    3
#define NETMON_PCM_HZ   44100u          /* what the Bluetooth audio device is sent */

enum { NETMON_IDLE = 0,     /* core 2 is in the monitor's start-up, waiting for `go` */
       NETMON_STARTING,     /* bringing the chip up, joining */
       NETMON_UP,           /* it has an address */
       NETMON_FAILED };     /* `error` says why; it stays there until stopped */
enum { NETMON_REQ_NONE = 0, NETMON_REQ_SAVE, NETMON_REQ_RUN,
       NETMON_REQ_RELOAD,    /* the monitor's own image again from the card, and the network up again */
       NETMON_REQ_LAUNCH };  /* the image at req_path on the card, started as the menu starts it (the menu only) */
/* `order` is what core 0 wants running: these bits, or NETMON_ORDER_PARK alone. Any change
 * ends the monitor's present life and starts another with the new bits (both radios come
 * up again: the WiFi driver has no way down but from nothing). */
enum { NETMON_ORDER_WIFI = 1, NETMON_ORDER_BT = 2, NETMON_ORDER_PARK = 0x80 };

/* ── Bluetooth ── */
#define NETMON_BT_DEVICES 32
enum { NETMON_BT_OFF = 0, NETMON_BT_STARTING, NETMON_BT_ON, NETMON_BT_FAILED };
enum { NETMON_BT_OTHER = 0, NETMON_BT_CONTROLLER, NETMON_BT_AUDIO };    /* what a device says it is */
struct netmon_bt_device {               /* one that answered the scan */
    uint8_t  addr[6];                   /* as HCI gives it: the last byte of the written form first */
    uint8_t  le;                        /* 0 classic, 1 low energy */
    int8_t   rssi;
    uint32_t code;                      /* classic: the class of device; LE: the appearance */
    uint8_t  looks;                     /* NETMON_BT_OTHER / CONTROLLER / AUDIO, from `code` */
    uint8_t  pad[3];
    char     name[32];                  /* empty until it is learned */
};
struct netmon_bt_choice {               /* the device the user picked for a role */
    uint8_t addr[6];
    uint8_t le;
    uint8_t set;                        /* 0: none picked */
    char    name[32];
    uint8_t key[16];                    /* the link key of an earlier pairing with it... */
    uint8_t has_key;                    /* ...if there was one */
    uint8_t pad[3];
};

struct netmon_table {
    uint32_t magic;                     /* the monitor's start-up writes it */
    /* ── written by the monitor ── */
    volatile uint32_t beat;             /* counts while core 2 is alive */
    volatile uint32_t state;            /* NETMON_* */
    volatile uint32_t done;             /* the last order (`order_n`) it has taken */
    volatile uint8_t  ip[4];
    char     stage[48];
    char     error[64];
    volatile uint32_t log_r;            /* the ring's reader */
    volatile uint32_t req_n;            /* a new request each time it changes */
    volatile uint32_t req_kind, req_len, req_crc;
    char     req_path[64];
    /* ── written by core 0 ── */
    volatile uint32_t order_n;          /* a new order each time it changes */
    volatile uint32_t order;            /* NETMON_ORDER_* */
    volatile uint32_t ack_n;            /* the request `req_n` is done... */
    volatile uint32_t ack_ok, ack_crc;  /* ...and how it went (a saved file: the checksum read back) */
    volatile uint32_t log_w;            /* the ring's writer */
    uint32_t emmc_hz;                   /* the Arasan controller's base clock (the firmware's answer) */
    uint32_t uart_hz;                   /* ...and the PL011's (Bluetooth is behind it) */
    const uint8_t *bt_patch;            /* the Bluetooth side's patch file (.hcd), in core 0's memory until `go` is taken */
    uint32_t bt_patch_len;
    uint32_t core_hz;                   /* the VPU core clock: the mini UART's (Bluetooth is behind that one, bt.c) */
    volatile uint32_t wifi_lost;        /* counts the times a lost network could not be joined again in place (the monitor); core 0 then does it the whole way */
    uint32_t spare[11];                 /* the WiFi side's pulse when spare[0] is NETMON_PULSE_MAGIC (netsvc.c, pulse) */
    char     ssid[33];  uint32_t ssid_len;
    char     pass[64];  uint32_t pass_len;      /* wiped by the monitor once it has joined */
    char     country[4];
    struct { const uint8_t *data; uint32_t len; } file[NETMON_FILES];  /* the chip's firmware, nvram, clm: in core 0's memory until `go` is taken */
    char     log[NETMON_LOG_RING];
    /* ── Bluetooth: written by the monitor ── */
    volatile uint32_t bt_state;         /* NETMON_BT_* */
    char     bt_status[48];
    volatile uint32_t bt_devices;       /* how many of bt_device are filled */
    struct netmon_bt_device bt_device[NETMON_BT_DEVICES];
    volatile uint32_t bt_newkey_n;      /* a pairing ended with a new link key each time it changes: core 0 keeps it (config/bt.cfg) */
    uint8_t  bt_newkey_addr[6], bt_newkey_pad[2];
    uint8_t  bt_newkey[16];
    /* ── Bluetooth: written by core 0 ── */
    struct netmon_bt_choice bt_controller, bt_audio;
    volatile uint32_t bt_newkey_ack;    /* the new key `bt_newkey_n` is kept */
    /* THE RADIO IS HEARD IN THE VECTREX'S SPEAKER while it searches (an inquiry transmits all
     * the time; found on the console 2026-12-07), so it searches only while somebody is
     * looking at the result, and calls a device that does not answer only a few times. */
    volatile uint32_t bt_scan;          /* 1 while a list of found devices is on screen */
    volatile uint32_t bt_connect_n;     /* try the picked devices again each time it changes */
    /* A PROGRAM'S PC SAMPLES, SAID BY THE MONITOR: a program that samples where core 0 is
     * (CSS: pitrex_start.c, a timer FIQ) leaves the samples' address here with the magic,
     * and the monitor puts them in the log every few seconds. A hung program says
     * nothing itself, and nothing may be sent to one that has taken the receive buffer.
     * Layout at watch_addr (words): 0 count, 1 pc, 2 spsr, 3 lr_svc, 4 sp_svc, 5 lr_usr,
     * 6 sp_usr, 7 period, 8.. a ring of the last 64 PCs. */
    volatile uint32_t watch_magic;      /* NETMON_WATCH_MAGIC while watch_addr is good */
    volatile uint32_t watch_addr;
    /* THE OTHER CHIP'S FILES. One board model comes with more than one chip: a Zero 2 W whose
     * chip says it is a 43430 rev 1 asked for brcmfmac43430-sdio.bin, which only the Zero W's
     * menu handed over ("can't find", a user's board, 2026-12-21). The driver names the file
     * by what the chip says (ether4330.c, firmware[]), so both sets go, the board's own in
     * file[] and the other here, good while file_alt_magic is NETMON_FILE_ALT_MAGIC. */
    uint32_t file_alt_magic;
    struct { const uint8_t *data; uint32_t len; } file_alt[NETMON_FILES];
    /* ...and the Bluetooth half's patch for each: the chip's ROM says its name (BCM43430A1 on
     * the 43430 rev 1, BCM43430B0 on the 43436) and the patch named so is sent. Good under the
     * same magic; a program from before them gives bt_patch alone. */
    const uint8_t *bt_patch_alt;
    uint32_t bt_patch_alt_len;
    char     bt_patch_name[16], bt_patch_alt_name[16];
    /* THE MONITOR'S OWN LOG (shim.c's netmon_ring: the chip's id, the Bluetooth ROM's name, the
     * patch), which `log` above does not hold -- that one is core 0's. Published by the monitor
     * each time a side starts, for the menu's radio.log; good while mon_ring_magic says so. */
    uint32_t mon_ring_magic;
    const char *mon_ring;
    const volatile uint32_t *mon_ring_w;
    uint32_t mon_ring_size;             /* a power of two */
    /* (a game's sound for the Bluetooth audio device has its own port, in the same 64 KB:
     * the SDK's uvm2_pitrex_sound.h, which a game's jack driver knows without knowing this) */
};
#define NETMON ((struct netmon_table *)NETMON_BASE)
#define NETMON_WATCH_MAGIC 0x57415443u     /* "CTAW" */
_Static_assert(sizeof(struct netmon_table) <= 0xA000, "the table runs into the sound port (0x0600A000)");
#define NETMON_MON_RING_MAGIC 0x474E4952u  /* "RING" */
#define NETMON_FILE_ALT_MAGIC 0x32574946u  /* "FIW2" */
#define NETMON_PULSE_MAGIC 0x504C5345u     /* "ESLP": the spare words hold pulse() */
#endif
