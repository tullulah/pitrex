/* http.h — one GET at a time, over conn.h (http:// or https://): the request, the answer's
 * headers, the redirects followed (up to HTTP_REDIRECTS, relative ones too, from http to
 * https and back), and then the body, read as it comes. HTTP/1.0 and no compression asked
 * for, so the body is the bytes themselves: never chunked, never gzipped.
 *
 * Nothing waits: http_poll() moves it on. */
#ifndef NETAUDIO_HTTP_H
#define NETAUDIO_HTTP_H
#include <stdint.h>

enum { HTTP_IDLE = 0,
       HTTP_CONNECTING,         /* the name, the connection, TLS, the request */
       HTTP_HEADERS,            /* waiting for the answer's headers */
       HTTP_BODY,               /* http_read gives the body */
       HTTP_DONE,               /* the body is over (the server closed): what is left may still be read */
       HTTP_FAILED };           /* http_message says why */

/* (a CDN's address carries its signature: 607 characters from libsyn, 2166 from the BBC's;
 * cut at 512, the signature failed and the answer was 403) */
enum { HTTP_URL_MAX = 3072, HTTP_REDIRECTS = 8 };

struct http_request {
    const char *url;
    uint32_t    from;           /* the body from this byte (a Range: asked when not 0) */
    int         icy;            /* ask a radio station for its titles (Icy-MetaData) */
};

int  http_get(const struct http_request *r);    /* 0: not even started (http_message says why) */
void http_close(void);
int  http_poll(void);                           /* returns http_state() */
int  http_state(void);
const char *http_message(void);
int  http_status(void);                         /* of the last answer, once its headers are in */
/* a header of the last answer: its value up to the end of its line, or 0 */
const char *http_header(const char *name);
int  http_header_copy(const char *name, char *dst, int max);   /* the same, copied; its length */
const char *http_url(void);                     /* where the body comes from (after the redirects) */
/* the body's first byte in the whole resource (what Range gave, or 0), and the resource's
 * whole size when the answer says it (Content-Range's total, or Content-Length), else 0 */
uint32_t http_body_from(void);
uint32_t http_total(void);
int  http_available(void);
int  http_buffered(void);                       /* (with what TLS has not deciphered yet) */
int  http_read(void *dst, int max);
uint32_t http_last_byte_us(void);               /* when a byte of the body was last read */
#endif
