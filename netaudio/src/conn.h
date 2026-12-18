/* conn.h — one byte connection to a server, plain or over TLS, on top of the network
 * monitor's TCP connection (netmon_sock.h): the same calls either way, so HTTP above it does
 * not care which.
 *
 * TLS IS BEARSSL'S (bearssl/, MIT): TLS 1.2, the server's chain checked against the roots in
 * trust_anchors.c (Mozilla's, as the Mac carries them: make_trust_anchors.sh) and its name
 * against the host's. The console has no clock that knows the date, so a certificate is
 * refused only when it EXPIRED BEFORE THIS IMAGE WAS BUILT (see conn.c, check_time): one that
 * expired since is still taken. The randomness is the SoC's generator, with the timer mixed in.
 *
 * Nothing here waits: conn_poll() (once a frame, or more) moves what there is to move. One
 * connection at a time, as the monitor serves one. */
#ifndef NETAUDIO_CONN_H
#define NETAUDIO_CONN_H

enum { CONN_IDLE = 0,
       CONN_OPENING,            /* the name, the connection, and with TLS the handshake */
       CONN_OPEN,
       CONN_EOF,                /* the server closed it: what was received may still be read */
       CONN_FAILED };           /* conn_error says why */

/* 0 if no connection can be asked for (no network monitor, or one older than the sockets) */
int  conn_open(const char *host, unsigned port, int tls);
void conn_close(void);
int  conn_poll(void);                       /* returns conn_state() */
int  conn_state(void);
const char *conn_error(void);
int  conn_available(void);                  /* bytes that can be read now */
int  conn_buffered(void);                   /* those, and with TLS what is still waiting to be deciphered */
int  conn_read(void *dst, int max);
int  conn_peek(void *dst, int max);
int  conn_write(const void *src, int n);    /* what fits (all of a request), once OPEN */
int  conn_is_tls(void);

/* the build's own date, as days since 1 January of year 0 (BearSSL's count) */
unsigned conn_build_days(void);
#endif
