/* sdhost.h — the SD card on the Pi's second controller (SDHOST), the first left to WiFi. */
#ifndef WIFI_SDHOST_H
#define WIFI_SDHOST_H
#include <stdint.h>

struct sdhost_state {
    int      ready;                 /* sdhost_init went through */
    uint32_t core_hz, hz;           /* the controller's base clock, the bus clock it was given */
    uint32_t ocr;                   /* the card's answer to ACMD41 (bit 30: addressed in blocks) */
    uint32_t reads, writes, blocks_read, blocks_written;
    uint32_t forced, unsettled;     /* transfers after which the state machine had to be freed / was not */
    uint32_t failures, failed_status;
    const char *failed_at;          /* the last failure, in words */
    uint32_t end_errors;            /* reads whose data all came and whose status then showed an error */
};
extern struct sdhost_state sdhost;

/* The card's pins to this controller and the card initialised from nothing. 1 if it went. */
int sdhost_init(void);
/* n blocks of 512 bytes from block lba. 1 if they all went. */
int sdhost_read(uint32_t lba, uint8_t *buf, uint32_t n);
int sdhost_write(uint32_t lba, const uint8_t *buf, uint32_t n);
#endif
