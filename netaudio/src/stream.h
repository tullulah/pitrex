/* stream.h — MP3 over HTTP or HTTPS (http.h), from its address to the jack: decoded
 * (minimp3), brought to the jack's rate, and written to it as fast as it is heard (uvm2_jack.h:
 * the console's speaker, or the Bluetooth device).
 *
 * TWO KINDS. A LIVE stream (a radio station) has no end and no places: its titles come
 * between the sound (ICY), and one that fails or ends is called again from the start after a
 * few seconds, until stream_stop(). A FILE (a podcast's episode) has a length and places in it:
 * it can be paused, moved in, started where it was left (a byte and the time it is at), and
 * one that fails is called again FROM WHERE IT WAS; its end is STREAM_ENDED.
 *
 * stream_poll() once a frame (or twice) does all of it. */
#ifndef NETAUDIO_STREAM_H
#define NETAUDIO_STREAM_H
#include <stdint.h>

enum { STREAM_IDLE = 0,
       STREAM_CONNECTING,       /* the name, the connection, the answer's headers */
       STREAM_BUFFERING,        /* receiving, not playing yet (or again, after running dry) */
       STREAM_PLAYING,
       STREAM_WAITING,          /* it failed (stream_message says why): called again soon */
       STREAM_PAUSED,           /* (a file) */
       STREAM_ENDED };          /* (a file) heard to its end */

struct stream_start {
    int      live;              /* a radio station */
    uint32_t byte, ms;          /* (a file) where to start: a byte of the file, and the time it is at */
    uint32_t audio_from;        /* (a file) where its sound starts, past an ID3 tag (stream_audio_from), if known */
};

void stream_play(const char *url, const struct stream_start *at);     /* at = 0: a live stream */
void stream_stop(void);
void stream_pause(void);
void stream_resume(void);
/* move by `ms` (a file, once its rate is known: places are bytes at that rate) */
void stream_seek(int32_t ms);
void stream_poll(void);

int  stream_state(void);
const char *stream_message(void);       /* why it is waiting, or what it is doing */
const char *stream_title(void);         /* a station's title now (ICY StreamTitle), or "" */
const char *stream_station_name(void);  /* icy-name, or "" */
int  stream_kbps(void);                 /* of the MP3, once a frame is decoded */
int  stream_hz(void);
int  stream_buffer_percent(void);       /* while buffering */
uint32_t stream_underruns(void);
/* (a file) the time heard, and the whole length when it can be told (0 if not): from the
 * file's size at its rate */
uint32_t stream_position_ms(void);
uint32_t stream_duration_ms(void);
/* (a file) the byte to start again from to hear what is being heard now, and where its sound
 * starts (past an ID3 tag, once the start has been read): the three are what to keep to come
 * back to it (struct stream_start) */
uint32_t stream_byte(void);
uint32_t stream_audio_from(void);
/* The last n stereo samples HEARD (not the last written): for a picture that follows the
 * sound. 0 when there is nothing yet. */
int  stream_scope(int16_t *l, int16_t *r, int n);
#endif
