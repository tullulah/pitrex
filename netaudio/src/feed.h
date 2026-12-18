/* feed.h — a podcast's RSS feed, read AS IT ARRIVES: the feed is given in pieces of any size
 * (feed_put), and its channel's title and its episodes come out of it, the first FEED_ITEMS
 * (a feed lists the newest first). A feed of years of episodes weighs megabytes (NPR's Planet
 * Money: 2.2 MB); once feed_full() says so, the rest need not be read.
 *
 * Not a whole XML reader: the elements a podcast's feed is made of, as feeds write them —
 * CDATA, the five named entities and numbered ones, comments, an <image> with its own <title>.
 * Of each <item>: <title>, <pubDate>, <itunes:duration>, and the sound in <enclosure url=...>
 * (or, failing that, <media:content url=...> of an audio type). Text is kept as UTF-8. */
#ifndef NETAUDIO_FEED_H
#define NETAUDIO_FEED_H
#include <stdint.h>

enum { FEED_ITEMS = 60, FEED_TITLE = 112, FEED_URL = 1024, FEED_DATE = 20 };

struct feed_item {
    char     title[FEED_TITLE];
    char     url[FEED_URL];         /* the sound */
    char     type[24];              /* its MIME type, as the feed says it (or "") */
    char     date[FEED_DATE];       /* "8 DEC 2026", from pubDate (or "") */
    uint32_t seconds;               /* itunes:duration (0 when not said) */
    uint32_t bytes;                 /* the enclosure's length (0 when not said) */
};

struct feed {
    char title[FEED_TITLE];         /* the channel's */
    struct feed_item item[FEED_ITEMS];
    int items;                      /* those with a sound */
    uint32_t read;                  /* bytes given */
};

void feed_begin(struct feed *f);
void feed_put(struct feed *f, const char *data, int n);
int  feed_full(const struct feed *f);
#endif
