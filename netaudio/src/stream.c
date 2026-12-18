/* stream.c — see stream.h. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "stream.h"
#include "http.h"
#include "uvm2_jack.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD             /* (the plain C path: nothing here needs to be faster) */
#include "minimp3.h"

uint32_t uvm2_now_us(void);
void netlog(const char *fmt, ...);

enum {
    OUT_RATE      = UVM2_JACK_RATE,
    MP3_BUF       = 16384,          /* compressed, between the connection and the decoder */
    FIFO          = 16384,          /* decoded and brought to OUT_RATE, stereo frames; a power of two */
    FIFO_TARGET   = OUT_RATE / 4,   /* kept this full while playing */
    HIST          = 8192,           /* what went to the jack, for stream_scope: more than the jack holds ahead; a power of two */
    DECODE_MAX    = 12,             /* MP3 frames decoded in one call at most: a frame of the picture stays short */
    PREBUFFER_S   = 2,              /* seconds of the stream received before playing */
    PREBUFFER_MIN = 16384,          /* bytes, when the rate is not known yet */
    RETRY_US      = 4000000,
    STALL_US      = 20000000,       /* receiving, and not a byte in this long */
    TAPS          = 64,             /* the resampler's filter, in input samples... */
    PHASES        = 256,            /* ...for each of these places between two of them */
    ID3_HEAD      = 10,
    MP3_MARGIN    = 2 * 1441 + 4,   /* bytes: two of the longest MP3 frames (320 kbps at 32 kHz, padded) */
};

static struct {
    int      state;
    char     url[HTTP_URL_MAX];
    char     direct[HTTP_URL_MAX];  /* (a file) where its redirects led, once: asked again directly */
    int      via_direct;            /* this request went there */
    int      live;
    int      active;                /* a request is under way (http_*) */
    uint32_t retry_at_us;
    char     message[64], title[128], name[64];
    /* the answer */
    uint32_t metaint, audio_left, meta_left, meta_len;
    char     meta[16 * 255 + 1];
    /* (a file) where we are in it */
    uint32_t pos;                   /* the file's byte the next one read from the body is */
    uint32_t start_byte, start_ms;  /* where this request started: a byte, and the time it is at */
    uint32_t audio_from;            /* the first byte after an ID3 tag (0 when there is none, or not seen) */
    uint32_t skip;                  /* body bytes still to throw away (the rest of an ID3 tag) */
    int      head_checked;
    uint32_t total;                 /* the file's size, or 0 */
    uint32_t hist_base;             /* hist_w when this request started */
    int      seen_frames;
    /* the decoder */
    mp3dec_t dec;
    uint8_t  mp3[MP3_BUF];
    int      mp3_len;
    int      kbps, hz;
    /* to OUT_RATE */
    uint64_t step_q32, phase_q32;   /* input samples per output sample; where the next output falls, past the window's middle */
    float    hl[2 * TAPS], hr[2 * TAPS];        /* the last TAPS input samples, twice (no shifting) */
    int      hpos;
    float    coef[PHASES + 1][TAPS];
    int16_t  fifo_l[FIFO], fifo_r[FIFO];
    uint32_t fifo_w, fifo_r_;
    int16_t  hist_l[HIST], hist_r[HIST];
    uint32_t hist_w;
    uint32_t underruns;
    int      jack;
} s;

static void say(const char *m) { snprintf(s.message, sizeof s.message, "%s", m); }

static void reset_audio(void)
{
    mp3dec_init(&s.dec);
    s.mp3_len = 0;
    s.hz = 0;                       /* (kbps is kept: a file's places are counted at it) */
    s.step_q32 = 0; s.phase_q32 = 0;
    memset(s.hl, 0, sizeof s.hl); memset(s.hr, 0, sizeof s.hr);
    s.hpos = 0;
    s.fifo_w = s.fifo_r_ = 0;
}

/* ── decoded, to OUT_RATE ── */
static uint32_t fifo_fill(void) { return s.fifo_w - s.fifo_r_; }

static void push(int16_t l, int16_t r)
{
    s.fifo_l[s.fifo_w & (FIFO - 1u)] = l;
    s.fifo_r[s.fifo_w & (FIFO - 1u)] = r;
    s.fifo_w++;
}

/* A WINDOWED SINC, NOT A STRAIGHT LINE. Linear interpolation from 44.1 kHz to 32 dulled the
 * top and folded what is above 16 kHz down into what is heard: 18 dB from ffmpeg's own
 * resampling of the same decoding, against 73 for the decoder itself (test/, 2026-12-08). The
 * filter cuts at 45% of the lower of the two rates; a Blackman-Harris window over TAPS input
 * samples, at PHASES places between two of them and straight between those (the nearest
 * alone left 1/512 of a sample of error: 53 dB clean at 13 kHz, test/host.c tones). Each row
 * sums to one. */
static void make_filter(int in_hz)
{
    const double cut = 0.45 * (double)(in_hz < OUT_RATE ? in_hz : OUT_RATE) / (double)in_hz;     /* of the input's rate */
    for (int p = 0; p <= PHASES; p++) {
        const double frac = (double)p / PHASES;
        double sum = 0, h[TAPS];
        for (int k = 0; k < TAPS; k++) {
            const double t = (double)k - (TAPS / 2 - 1) - frac;          /* from the output's place, in input samples */
            const double x = 2.0 * M_PI * cut * t;
            const double sinc = fabs(t) < 1e-9 ? 1.0 : sin(x) / x;
            const double w = (double)k + 1.0 - frac, n = TAPS;             /* the window, centred on the output */
            const double win = 0.35875 - 0.48829 * cos(2 * M_PI * w / n) + 0.14128 * cos(4 * M_PI * w / n) - 0.01168 * cos(6 * M_PI * w / n);
            h[k] = sinc * win; sum += h[k];
        }
        for (int k = 0; k < TAPS; k++) s.coef[p][k] = (float)(h[k] / sum);
    }
}

static int16_t clip(float v) { return v > 32767.f ? 32767 : v < -32768.f ? -32768 : (int16_t)lrintf(v); }

static void resample(const int16_t *pcm, int frames, int channels)
{
    for (int i = 0; i < frames; i++) {
        const float l = pcm[i * channels], r = channels > 1 ? pcm[i * channels + 1] : l;
        s.hl[s.hpos] = s.hl[s.hpos + TAPS] = l;
        s.hr[s.hpos] = s.hr[s.hpos + TAPS] = r;
        s.hpos = (s.hpos + 1) % TAPS;
        const float *wl = s.hl + s.hpos, *wr = s.hr + s.hpos;       /* the window, oldest first */
        while (s.phase_q32 < (1ull << 32)) {
            const uint64_t at = s.phase_q32 * PHASES;                  /* Q32 */
            const float *c0 = s.coef[at >> 32], *c1 = s.coef[(at >> 32) + 1u];
            const float t = (float)(uint32_t)at * (1.0f / 4294967296.0f);
            float yl0 = 0, yr0 = 0, yl1 = 0, yr1 = 0;
            for (int k = 0; k < TAPS; k++) { yl0 += wl[k] * c0[k]; yr0 += wr[k] * c0[k]; yl1 += wl[k] * c1[k]; yr1 += wr[k] * c1[k]; }
            const float yl = yl0 + (yl1 - yl0) * t, yr = yr0 + (yr1 - yr0) * t;
            push(clip(yl), clip(yr));
            s.phase_q32 += s.step_q32;
        }
        s.phase_q32 -= 1ull << 32;
    }
}

static void decode(void)
{
    static int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    for (int k = 0; k < DECODE_MAX && fifo_fill() < FIFO_TARGET; k++) {
        mp3dec_frame_info_t info;
        if (s.mp3_len <= 0) return;
        /* NEVER A PIECE OF A FRAME: given less than the frame, minimp3 can look past it for the
         * next one and the frame is lost (one in the first seconds of a station, -1 frame
         * against ffmpeg, test/; 2026-12-08). Two of the longest frames, or the end. */
        if (s.mp3_len < MP3_MARGIN && http_state() != HTTP_DONE) return;
        const int frames = mp3dec_decode_frame(&s.dec, s.mp3, s.mp3_len, pcm, &info);
        if (info.frame_bytes <= 0) {                    /* not a whole frame yet */
            if (s.mp3_len >= MP3_BUF) s.mp3_len = 0;    /* (and none in the whole buffer: it was not MP3) */
            return;
        }
        memmove(s.mp3, s.mp3 + info.frame_bytes, (size_t)(s.mp3_len - info.frame_bytes));
        s.mp3_len -= info.frame_bytes;
        if (frames <= 0 || info.hz <= 0) continue;
        if (info.hz != s.hz) { s.hz = info.hz; s.step_q32 = ((uint64_t)info.hz << 32) / OUT_RATE; s.phase_q32 = 0; make_filter(info.hz); }
        s.kbps = info.bitrate_kbps;
        if ((uint32_t)FIFO - fifo_fill() < (uint32_t)frames * 2u) return;       /* (cannot happen with FIFO_TARGET where it is) */
        resample(pcm, frames, info.channels);
    }
}

static void to_jack(void)
{
    enum { CHUNK = 128 };
    int16_t l[CHUNK], r[CHUNK];
    int want = uvm2_jack_space();
    while (want > 0 && fifo_fill() > 0) {
        int n = want < CHUNK ? want : CHUNK;
        if ((uint32_t)n > fifo_fill()) n = (int)fifo_fill();
        for (int i = 0; i < n; i++, s.fifo_r_++) {
            l[i] = s.fifo_l[s.fifo_r_ & (FIFO - 1u)];
            r[i] = s.fifo_r[s.fifo_r_ & (FIFO - 1u)];
            s.hist_l[s.hist_w & (HIST - 1u)] = l[i];
            s.hist_r[s.hist_w & (HIST - 1u)] = r[i];
            s.hist_w++;
        }
        uvm2_jack_write_lr(l, r, n);
        want -= n;
    }
}


static uint32_t prebuffer_bytes(void)
{
    return s.kbps ? (uint32_t)s.kbps * 1000u / 8u * PREBUFFER_S : PREBUFFER_MIN;
}

/* ── the request ── */
static void open_at(uint32_t byte, uint32_t ms)
{
    s.metaint = s.audio_left = s.meta_left = 0;
    s.start_byte = s.pos = byte;
    s.start_ms = ms;
    s.skip = 0;
    s.head_checked = 0;
    s.seen_frames = 0;
    s.hist_base = s.hist_w;
    reset_audio();
    /* A FILE'S PLACES ARE ASKED WHERE ITS REDIRECTS LED: a podcast's episode goes through four
     * or five of them (trackers, each a TLS handshake: 2.5 s a jump); the address they end at
     * is asked directly, and if that fails, the first one again */
    s.via_direct = !s.live && s.direct[0];
    const struct http_request r = { s.via_direct ? s.direct : s.url, s.live ? 0 : byte, s.live };
    s.active = 1;
    s.state = STREAM_CONNECTING;
    if (!http_get(&r)) { s.active = 0; say(http_message()); s.state = STREAM_WAITING; s.retry_at_us = uvm2_now_us() + RETRY_US; return; }
    say(http_message());
}

/* (a file) the time heard, and the byte to start again from for it */
static uint32_t heard_samples(void)
{
    const int queued = uvm2_jack_queued();
    const uint32_t out = s.hist_w - s.hist_base;
    return out > (uint32_t)(queued > 0 ? queued : 0) ? out - (uint32_t)(queued > 0 ? queued : 0) : 0;
}
uint32_t stream_position_ms(void)
{
    if (s.state == STREAM_PAUSED || s.state == STREAM_WAITING || s.state == STREAM_ENDED || s.state == STREAM_IDLE || s.state == STREAM_CONNECTING) return s.start_ms;
    return s.start_ms + (uint32_t)((uint64_t)heard_samples() * 1000u / OUT_RATE);
}
uint32_t stream_byte(void)
{
    /* the time heard, at the file's rate from where the sound starts: the same rule as a jump
     * (stream_seek), so a pause, a reconnection or a place kept for later land where a jump to
     * that time would */
    if (!s.kbps) return s.start_byte;
    const uint64_t b = (uint64_t)s.audio_from + (uint64_t)stream_position_ms() * (uint32_t)s.kbps / 8u;
    return s.total && b >= s.total ? s.total - 1u : (uint32_t)b;
}
uint32_t stream_audio_from(void) { return s.audio_from; }
uint32_t stream_duration_ms(void)
{
    if (!s.total || !s.kbps || s.total <= s.audio_from) return 0;
    return (uint32_t)((uint64_t)(s.total - s.audio_from) * 8u / (uint32_t)s.kbps);
}

static void failed(const char *why)
{
    netlog("stream: %s: %s", s.url, why);
    if (!s.live && s.state != STREAM_CONNECTING) {             /* (a file: again from where it was) */
        const uint32_t ms = stream_position_ms(), byte = stream_byte();
        s.start_ms = ms; s.start_byte = byte;
    }
    if (s.via_direct) s.direct[0] = 0;                         /* (it may have expired: the first address again) */
    http_close();
    s.active = 0;
    say(why);
    s.state = STREAM_WAITING;
    s.retry_at_us = uvm2_now_us() + RETRY_US;
}

void stream_play(const char *url, const struct stream_start *at)
{
    stream_stop();
    snprintf(s.url, sizeof s.url, "%s", url);
    s.direct[0] = 0;
    s.title[0] = s.name[0] = 0;
    s.underruns = 0;
    s.kbps = 0;
    s.total = 0;
    s.audio_from = 0;
    s.live = !at || at->live;
    if (!s.jack) s.jack = uvm2_jack_init();
    netlog("stream: %s%s", s.url, s.live ? " (live)" : "");
    if (at && !at->live) s.audio_from = at->audio_from;
    open_at(at && !at->live ? at->byte : 0, at && !at->live ? at->ms : 0);
}

void stream_stop(void)
{
    if (s.active) http_close();
    s.active = 0;
    s.state = STREAM_IDLE;
    s.url[0] = 0;
    s.title[0] = 0;
    reset_audio();
    say("");
}

void stream_pause(void)
{
    if (s.live || s.state == STREAM_IDLE || s.state == STREAM_PAUSED || s.state == STREAM_ENDED) return;
    const uint32_t ms = stream_position_ms(), byte = stream_byte();
    if (s.active) http_close();
    s.active = 0;
    s.start_ms = ms; s.start_byte = byte;
    reset_audio();
    s.state = STREAM_PAUSED;
    say("PAUSED");
}

void stream_resume(void)
{
    if (s.state != STREAM_PAUSED && s.state != STREAM_ENDED) return;
    if (s.state == STREAM_ENDED) { s.start_byte = 0; s.start_ms = 0; }
    open_at(s.start_byte, s.start_ms);
}

void stream_seek(int32_t ms)
{
    if (s.live || !s.kbps || s.state == STREAM_IDLE) return;
    const int was_paused = s.state == STREAM_PAUSED;
    const uint32_t now_ms = stream_position_ms(), now_byte = stream_byte();
    int64_t to = (int64_t)now_ms + ms;
    if (to < 0) to = 0;
    const uint32_t dur = stream_duration_ms();
    if (dur && to > (int64_t)dur - 1000) to = dur > 1000 ? dur - 1000 : 0;
    /* THE BYTE FROM THE TIME ITSELF, at the file's rate from where the sound starts (past an
     * ID3 tag): from where we are, each jump added its own error to the last one's (+72, +125,
     * +177 ms after three, test/realnet). VBR is only near either way. */
    (void)now_byte;
    int64_t byte = (int64_t)s.audio_from + (int64_t)to * s.kbps / 8;
    if (byte < (int64_t)s.audio_from) byte = s.audio_from;
    if (s.total && byte >= (int64_t)s.total) byte = s.total - 1;
    if (s.active) http_close();
    s.active = 0;
    if (was_paused) { s.start_byte = (uint32_t)byte; s.start_ms = (uint32_t)to; return; }
    open_at((uint32_t)byte, (uint32_t)to);
}

/* ── the answer ── */
static int answer_ok(void)
{
    char type[64];
    http_header_copy("content-type", type, sizeof type);
    for (char *c = type; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c - 'A' + 'a');
    if (s.live) {
        if (type[0] && !strstr(type, "mpeg") && !strstr(type, "mp3") && !strstr(type, "octet-stream")) {
            char m[64]; snprintf(m, sizeof m, "NOT MP3: %s", type); failed(m); return 0;
        }
    } else {
        /* a file's server often says little (octet-stream, binary/...): only what is surely
         * not MP3 is refused, the decoder tells the rest */
        static const char *const not_mp3[] = { "aac", "mp4", "m4a", "ogg", "opus", "flac", "html", "xml", "json", "text/" };
        for (unsigned i = 0; i < sizeof not_mp3 / sizeof *not_mp3; i++)
            if (strstr(type, not_mp3[i])) { char m[64]; snprintf(m, sizeof m, "NOT MP3: %s", type); failed(m); return 0; }
        if (http_status() == 200 && s.start_byte) {             /* the server gave all of it, not from our byte */
            netlog("stream: the server ignores places; from the start");
            s.start_byte = s.pos = 0; s.start_ms = 0;
        }
        s.pos = http_body_from() ? http_body_from() : s.pos;
        if (http_total()) s.total = http_total();
        if (!s.direct[0] && strcmp(http_url(), s.url)) snprintf(s.direct, sizeof s.direct, "%s", http_url());
    }
    char mi[16];
    s.metaint = s.live && http_header_copy("icy-metaint", mi, sizeof mi) ? (uint32_t)strtoul(mi, 0, 10) : 0;
    s.audio_left = s.metaint;
    if (s.live) http_header_copy("icy-name", s.name, sizeof s.name);
    netlog("stream: %d, %s, %lu bytes, metaint %lu, \"%s\"", http_status(), type[0] ? type : "no type",
           (unsigned long)s.total, (unsigned long)s.metaint, s.name);
    return 1;
}

/* ── ICY's titles, between pieces of the stream ── */
static void meta_done(void)
{
    s.meta[s.meta_len] = 0;
    const char *t = strstr(s.meta, "StreamTitle='");
    if (!t) return;
    t += 13;
    const char *e = strstr(t, "';");
    if (!e) e = t + strlen(t);
    size_t n = (size_t)(e - t);
    if (n >= sizeof s.title) n = sizeof s.title - 1;
    memcpy(s.title, t, n); s.title[n] = 0;
    netlog("stream: now \"%s\"", s.title);
}

static void read_body(void)
{
    /* AN ID3 TAG FIRST (a file from its start): its size is in its head, and it may carry a
     * picture of hundreds of kilobytes, that is thrown away unread rather than searched for
     * MP3 frames (which a picture's bytes can look like) */
    if (!s.live && !s.head_checked && s.pos == 0) {
        uint8_t h[ID3_HEAD];
        if (http_available() < ID3_HEAD && http_state() == HTTP_BODY) return;
        s.head_checked = 1;
        const int n = http_available() >= ID3_HEAD ? ID3_HEAD : 0;
        if (n) {
            /* (peeked by reading into the MP3 buffer: it is where the bytes go anyway) */
            http_read(h, ID3_HEAD);
            s.pos += ID3_HEAD;
            if (!memcmp(h, "ID3", 3) && !((h[6] | h[7] | h[8] | h[9]) & 0x80)) {
                const uint32_t size = (uint32_t)h[6] << 21 | (uint32_t)h[7] << 14 | (uint32_t)h[8] << 7 | h[9];
                s.skip = size + ((h[5] & 0x10) ? 10u : 0u);
                s.audio_from = ID3_HEAD + s.skip;
                netlog("stream: an ID3 tag of %lu bytes, skipped", (unsigned long)s.skip);
            } else {
                memcpy(s.mp3, h, ID3_HEAD);
                s.mp3_len = ID3_HEAD;
            }
        }
    } else if (!s.live && !s.head_checked) s.head_checked = 1;
    while (s.skip) {
        uint8_t junk[1024];
        const int n = http_read(junk, s.skip < sizeof junk ? (int)s.skip : (int)sizeof junk);
        if (n <= 0) return;
        s.skip -= (uint32_t)n; s.pos += (uint32_t)n;
    }
    for (;;) {
        if (s.metaint && !s.audio_left && !s.meta_left) {          /* the length byte, in sixteens */
            uint8_t b;
            if (http_read(&b, 1) != 1) return;
            s.meta_left = (uint32_t)b * 16u;
            s.meta_len = 0;
            if (!s.meta_left) { s.audio_left = s.metaint; continue; }
        }
        if (s.meta_left) {
            const int n = http_read(s.meta + s.meta_len, (int)s.meta_left);
            if (n <= 0) return;
            s.meta_len += (uint32_t)n; s.meta_left -= (uint32_t)n;
            if (!s.meta_left) { meta_done(); s.audio_left = s.metaint; }
            continue;
        }
        int room = MP3_BUF - s.mp3_len;
        if (room <= 0) return;
        if (s.metaint && (uint32_t)room > s.audio_left) room = (int)s.audio_left;
        const int n = http_read(s.mp3 + s.mp3_len, room);
        if (n <= 0) return;
#ifdef NETAUDIO_HOST_TEST
        {   /* (the bytes the decoder is given, for test/: STREAM_DUMP=file) */
            static FILE *dump; static int tried;
            if (!tried) { tried = 1; const char *d = getenv("STREAM_DUMP"); if (d) dump = fopen(d, "wb"); }
            if (dump) { fwrite(s.mp3 + s.mp3_len, 1, (size_t)n, dump); fflush(dump); }
        }
#endif
        s.mp3_len += n;
        s.pos += (uint32_t)n;
        if (s.metaint) s.audio_left -= (uint32_t)n;
    }
}

void stream_poll(void)
{
    const uint32_t now = uvm2_now_us();
    if (!s.active) {
        if (s.state == STREAM_WAITING && s.url[0] && (int32_t)(now - s.retry_at_us) >= 0)
            open_at(s.live ? 0 : s.start_byte, s.live ? 0 : s.start_ms);
        return;
    }
    const int hs = http_poll();
    if (hs == HTTP_FAILED) { failed(http_message()); return; }
    if (s.state == STREAM_CONNECTING) {
        if (hs != HTTP_BODY && hs != HTTP_DONE) { say(http_message()); return; }
        if (!answer_ok()) return;
        s.state = STREAM_BUFFERING;
        say("BUFFERING");
    }
    read_body();
    const int ended = http_state() == HTTP_DONE;
    if (s.state == STREAM_BUFFERING) {
        if (!s.kbps) decode();                          /* (one frame, to know the rate the buffer is measured in) */
        const uint32_t have = (uint32_t)http_buffered() + (uint32_t)s.mp3_len, want = prebuffer_bytes();
        if (have >= want || (ended && have) || (s.kbps && fifo_fill() >= FIFO_TARGET && have >= want / 2)) {
            s.state = STREAM_PLAYING; say("PLAYING");
        }
    }
    if (s.state == STREAM_PLAYING) {
        decode();
        to_jack();
        if (fifo_fill() == 0 && !http_available() && s.mp3_len < 2048) {
            if (!ended) { s.underruns++; s.state = STREAM_BUFFERING; say("BUFFERING"); }
        }
    }
    if (ended && !http_available() && s.mp3_len < 2048 && fifo_fill() == 0) {
        if (s.live) { failed("THE STATION CLOSED"); return; }
        if (s.total && s.pos + 2048u < s.total) { failed("CUT SHORT"); return; }   /* (again, from where it was) */
        if (uvm2_jack_queued() > 0) return;             /* (the last of it is still being heard) */
        netlog("stream: the end, %lu ms", (unsigned long)stream_position_ms());
        s.start_ms = stream_position_ms(); s.start_byte = s.pos;
        http_close();
        s.active = 0;
        s.state = STREAM_ENDED;
        say("THE END");
        return;
    }
    /* SIGNED: the last byte may be later than `now` (read during this very call); unsigned,
     * that difference was four thousand seconds and every station "went quiet" on the console */
    if (!ended && (int32_t)(now - http_last_byte_us()) > (int32_t)STALL_US) failed("THE STATION WENT QUIET");
}

int stream_state(void) { return s.state; }
const char *stream_message(void) { return s.message; }
const char *stream_title(void) { return s.title; }
const char *stream_station_name(void) { return s.name; }
int stream_kbps(void) { return s.kbps; }
int stream_hz(void) { return s.hz; }
uint32_t stream_underruns(void) { return s.underruns; }

int stream_buffer_percent(void)
{
    if (s.state != STREAM_BUFFERING) return s.state == STREAM_PLAYING ? 100 : 0;
    const uint32_t have = (uint32_t)http_buffered() + (uint32_t)s.mp3_len, want = prebuffer_bytes();
    return have >= want ? 100 : (int)(have * 100u / want);
}

int stream_scope(int16_t *l, int16_t *r, int n)
{
    if (s.state != STREAM_PLAYING) return 0;
    const int queued = uvm2_jack_queued();
    const uint32_t heard = s.hist_w - (uint32_t)(queued > 0 ? queued : 0);
    if (n > HIST / 2) n = HIST / 2;
    if (s.hist_w < (uint32_t)n + (uint32_t)(queued > 0 ? queued : 0)) return 0;
    for (int i = 0; i < n; i++) {
        const uint32_t at = (heard - (uint32_t)n + (uint32_t)i) & (HIST - 1u);
        l[i] = s.hist_l[at]; r[i] = s.hist_r[at];
    }
    return n;
}

#ifdef NETAUDIO_HOST_TEST
/* test/host.c's way into the resampler alone: mono samples at `hz` in, what comes out at
 * OUT_RATE (left) written to `out`, at most `max`. */
int stream_test_resample(const int16_t *in, int frames, int hz, int16_t *out, int max)
{
    if (hz != s.hz) { reset_audio(); s.hz = hz; s.step_q32 = ((uint64_t)hz << 32) / OUT_RATE; make_filter(hz); }
    int n = 0;
    for (int done = 0; done < frames; ) {
        const int k = frames - done < 1024 ? frames - done : 1024;
        resample(in + done, k, 1);
        done += k;
        while (fifo_fill() && n < max) { out[n++] = s.fifo_l[s.fifo_r_ & (FIFO - 1u)]; s.fifo_r_++; }
    }
    return n;
}
#endif
